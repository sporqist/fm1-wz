# SPDX-License-Identifier: GPL-3.0-only
"""USB audio capture and onset analysis, for the checks that need to hear the two units: the sync check and the arpeggiator.

Silent by design: the units are on DIGITAL ONLY (silence.py), so the sound exists only on their USB audio interfaces and
goes to this computer's capture buffers, not to the room.

Two parts:
  analysis (pure Python, array + statistics; tested offline with synthetic signals): envelope(), onsets(), pair_onsets(),
           offset_stats(), regularity()
  capture  (needs the optional `sounddevice` package, PortAudio; not exercised offline): Capture, find_devices(),
           identify_devices()

What it can and cannot say. Each unit is its own USB audio clock and its own capture stream, so the absolute offset between
the two recordings is only known to about one capture buffer (10 to 20 ms). What is measurable is the *jitter* of the
offset from onset to onset and its *drift* over the run; a median offset of a whole step or more (100 ms and up at normal
tempos) is also unmistakable. The limits in tests.py are set accordingly and recorded in the log with the values."""
import statistics
import time
from array import array

DEFAULT_SR = 48000


# ---- analysis
def envelope(samples, sr, channels=2, hop_ms=1.0):
    """peak |x| (0..32768) per hop over all channels. samples: array('h') of interleaved int16"""
    hop = max(1, int(sr * hop_ms / 1000)) * channels
    env = []
    for i in range(0, len(samples) - hop + 1, hop):
        seg = samples[i:i + hop]
        env.append(max(max(seg), -min(seg)))
    return env


# The floor under which a capture is "no signal". The FM-1's USB audio is quiet: the sync run of 2026-12-09 (hwtest-pairfix2)
# measured unit A's loudest 50 ms at 64 RMS (-54 dBFS) while a pattern played, so peaks of about 100 to 250 on a 16-bit scale;
# the old floor of 300 (-40.8 dBFS) discarded it and reported 0 onsets on both units. The silent capture floor of the same
# run was 0.48 RMS (peak about 2): 24 is twelve times that and still ten times below the quietest pattern seen.
MIN_PEAK = 24


def envelope_stats(env):
    """noise floor (20th percentile), peak, and the two onset thresholds of onsets(), for the log: why a capture found nothing"""
    if not env:
        return {"hops": 0}
    srt = sorted(env)
    noise, peak = srt[len(srt) // 5], srt[-1]
    return {"hops": len(env), "noise": noise, "peak": peak, "hi": round(noise + 0.25 * (peak - noise), 1),
            "lo": round(noise + 0.12 * (peak - noise), 1), "median": srt[len(srt) // 2]}


def hold(env, n):
    """trailing maximum over n hops: a low note's envelope dips to zero twice a period (a 70 Hz kick at a 1 ms hop), which
    would re-arm the detector inside one note. A rise passes through unchanged, so onset times do not move."""
    if n <= 1:
        return list(env)
    from collections import deque
    q, out = deque(), []
    for i, v in enumerate(env):
        while q and env[q[-1]] <= v:
            q.pop()
        q.append(i)
        if q[0] <= i - n:
            q.popleft()
        out.append(env[q[0]])
    return out


def onsets(env, hop_ms=1.0, min_gap_ms=80.0, min_peak=MIN_PEAK, hold_ms=25.0):
    """onset times in ms: the envelope crossing a threshold a quarter of the way from the noise floor to the peak, after
    it fell below half of that threshold and stayed apart by min_gap_ms. [] when there is no signal worth the name
    (peak under min_peak, or under four times the noise floor)."""
    if not env:
        return []
    env = hold(env, int(hold_ms / hop_ms))
    srt = sorted(env)
    noise, peak = srt[len(srt) // 5], srt[-1]
    if peak < min_peak or peak < 4 * max(noise, 1):
        return []
    hi = noise + 0.25 * (peak - noise)
    lo = noise + 0.12 * (peak - noise)
    out, armed, last = [], True, -1e9
    for i, v in enumerate(env):
        t = i * hop_ms
        if armed and v >= hi and t - last >= min_gap_ms:
            out.append(t)
            last, armed = t, False
        elif not armed and v < lo:
            armed = True
    return out


def pair_onsets(a, b, window_ms=50.0):
    """[(ta, tb - ta)]: each onset of a with the nearest onset of b within window_ms, each b used once. A constant
    difference between the two timelines up to window_ms still pairs; a larger one pairs nothing."""
    if not a or not b:
        return []
    out, used = [], set()
    for ta in a:
        j = min(range(len(b)), key=lambda k: abs(b[k] - ta))
        if j not in used and abs(b[j] - ta) <= window_ms:
            used.add(j)
            out.append((ta, b[j] - ta))
    return out


def offset_stats(pairs):
    """median offset, jitter (95th percentile of |offset - median|), worst, and drift in ppm (least-squares slope of the
    offset against time). pairs: pair_onsets()"""
    if len(pairs) < 3:
        return {"n": len(pairs), "error": "fewer than 3 matched onsets"}
    offs = [o for _, o in pairs]
    med = statistics.median(offs)
    dev = sorted(abs(o - med) for o in offs)
    ts = [t for t, _ in pairs]
    tm, om = statistics.fmean(ts), statistics.fmean(offs)
    den = sum((t - tm) ** 2 for t in ts)
    slope = sum((t - tm) * (o - om) for t, o in pairs) / den if den else 0.0     # ms per ms
    return {"n": len(pairs), "median_ms": round(med, 2), "jitter_p95_ms": round(dev[int(0.95 * (len(dev) - 1))], 2),
            "worst_ms": round(dev[-1], 2), "drift_ppm": round(slope * 1e6, 1)}


def regularity(times):
    """intervals between onsets: count, median ms and the coefficient of variation (a steady arpeggio has a small one)"""
    iv = [b - a for a, b in zip(times, times[1:])]
    if len(iv) < 3:
        return {"n": len(times), "error": "fewer than 4 onsets"}
    med = statistics.median(iv)
    return {"n": len(times), "median_interval_ms": round(med, 1),
            "cv": round(statistics.pstdev(iv) / statistics.fmean(iv), 3) if statistics.fmean(iv) else None}


def energy(samples):
    """mean |x| of an int16 array (DC included: a constant offset counts as energy; level() is what identify_devices uses)"""
    return sum(abs(x) for x in samples) / max(1, len(samples))


def level(samples, ch=2, sr=DEFAULT_SR, win_ms=50.0):
    """the signal in an interleaved int16 buffer with the DC offset taken out (per channel, over the buffer): the DC
    offset itself, the RMS, and the RMS of the loudest win_ms window (a note of a few tens of ms still shows, a long
    buffer does not dilute it). The largest over the channels. A capture device that is silent but carries a constant
    offset or a dither of one LSB has dc != 0 and rms near 0: it is not a signal."""
    best = {"dc": 0.0, "rms": 0.0, "peak_rms": 0.0, "n": 0}
    for c in range(max(1, ch)):
        x = samples[c::ch]
        n = len(x)
        if not n:
            continue
        dc = sum(x) / n
        w = max(1, int(sr * win_ms / 1000))
        rms = (sum((v - dc) ** 2 for v in x) / n) ** 0.5
        peak = 0.0
        for i in range(0, n, w):
            seg = x[i:i + w]
            if len(seg) < max(1, w // 2) and i:
                break
            peak = max(peak, (sum((v - dc) ** 2 for v in seg) / len(seg)) ** 0.5)
        if peak > best["peak_rms"] or not best["n"]:
            best = {"dc": round(dc, 3), "rms": round(rms, 3), "peak_rms": round(peak, 3), "n": n}
    return best


# ---- capture
class AudioUnavailable(RuntimeError):
    pass


def _sd():
    try:
        import sounddevice
        return sounddevice
    except Exception as e:
        raise AudioUnavailable(f"audio capture needs the `sounddevice` package (pip install sounddevice): {e}")


def find_devices(match="fm-1", api=None):
    """[(index, name, hostapi, channels)] of input devices whose name contains match, from one host API only so a device
    is not listed once per API. api: a (part of a) host API name to use (WASAPI, WDM-KS, MME); None takes the API with
    the most devices (the first listed on a tie: MME on Windows, where the devices are "Line (WZ FM-1)")."""
    sd = _sd()
    apis = sd.query_hostapis()
    found = {}
    for i, d in enumerate(sd.query_devices()):
        if d["max_input_channels"] > 0 and match in d["name"].lower():
            found.setdefault(d["hostapi"], []).append((i, d["name"], apis[d["hostapi"]]["name"], d["max_input_channels"]))
    if not found:
        return []
    if api:
        for v in found.values():
            if api.lower() in v[0][2].lower():
                return v
        return []
    return next(iter(sorted(found.values(), key=lambda v: -len(v))))


class Capture:
    """several input devices recorded at once as int16, 2 channels (or fewer if that is all there is)"""

    def __init__(self, indices, sr=DEFAULT_SR):
        self.sd, self.sr = _sd(), sr
        self.indices = list(indices)
        self.buf = {i: array("h") for i in self.indices}
        self.t_first = {}
        self.streams = []
        self.ch = {i: min(2, self.sd.query_devices(i)["max_input_channels"]) for i in self.indices}

    def _extra(self, i):
        """WASAPI shared mode only opens at the device's mix format: let PortAudio convert to ours"""
        try:
            api = self.sd.query_hostapis()[self.sd.query_devices(i)["hostapi"]]["name"]
            if "WASAPI" in api and hasattr(self.sd, "WasapiSettings"):
                return self.sd.WasapiSettings(auto_convert=True)
        except Exception:
            pass
        return None

    def _cb(self, i):
        def cb(indata, frames, tinfo, status):
            self.t_first.setdefault(i, time.perf_counter())
            self.buf[i].frombytes(bytes(indata))
        return cb

    def start(self):
        for i in self.indices:
            s = self.sd.RawInputStream(device=i, samplerate=self.sr, channels=self.ch[i], dtype="int16",
                                       callback=self._cb(i), extra_settings=self._extra(i))
            s.start()
            self.streams.append(s)

    def mark(self):
        return {i: len(b) for i, b in self.buf.items()}

    def stop(self):
        for s in self.streams:
            try:
                s.stop()
                s.close()
            except Exception:
                pass
        self.streams = []

    def clock_ms(self):
        """now on the shared timeline: 0 is the first callback of the first stream to deliver"""
        return (time.perf_counter() - min(self.t_first.values())) * 1000

    def segment(self, i, start=0, end=None):
        return self.buf[i][start:end]

    def window_stats(self, i, t0_ms=0.0, t1_ms=None):
        """envelope_stats() of the same window onsets_abs() uses: what the detector saw (noise, peak, thresholds)"""
        env = self._env(i, t0_ms, t1_ms)[1]
        return envelope_stats(env)

    def _env(self, i, t0_ms, t1_ms):
        shift = (self.t_first[i] - min(self.t_first.values())) * 1000
        ch = self.ch[i]
        a = max(0, int((t0_ms - shift) / 1000 * self.sr)) * ch
        b = None if t1_ms is None else max(0, int((t1_ms - shift) / 1000 * self.sr)) * ch
        return shift + a / ch / self.sr * 1000, envelope(self.buf[i][a:b], self.sr, ch)

    def onsets_abs(self, i, t0_ms=0.0, t1_ms=None, **kw):
        """device i's onsets between two times of the shared timeline, in that timeline (each device's first buffer is
        placed at the perf_counter time its callback first ran: good to about one buffer)"""
        base, env = self._env(i, t0_ms, t1_ms)
        return [base + o for o in onsets(env, **kw)]


def identify_devices(capture, drive_a, quiet_s=0.8, drive_s=1.2, min_level=20.0, min_ratio=5.0, min_gain=3.0):
    """which capture device is unit A's. All devices record quiet_s of silence (the baseline), then drive_a() sounds
    A alone (it returns after the sound; the window runs to drive_s after it was called). Each device is judged on the
    loudest 50 ms of the driven window with the DC offset removed (level()), minus its own silent baseline: a constant
    offset or noise floor that is the same on both devices cancels. The device that rose by at least min_level (int16
    units, RMS), at least min_gain times its baseline and min_ratio times more than the other is A's.
    Returns {'A': index, 'B': index, 'energy': {index: rise}, 'detail': {index: {...}}} or raises ValueError (the audio
    checks are then skipped) with the baseline and driven levels of every device in the message."""
    m_q0 = capture.mark()
    time.sleep(quiet_s)
    m0 = capture.mark()
    drive_a()
    time.sleep(max(0.0, drive_s - 0.2))
    m1 = capture.mark()
    chs = getattr(capture, "ch", {})
    sr = getattr(capture, "sr", DEFAULT_SR)
    detail, rise = {}, {}
    for i in capture.indices:
        c = chs.get(i, 2)
        q = level(capture.segment(i, m_q0[i], m0[i]), c, sr)
        d = level(capture.segment(i, m0[i], m1[i]), c, sr)
        floor = max(q["peak_rms"], 1.0)
        detail[i] = {"quiet": q, "driven": d, "gain": round(d["peak_rms"] / floor, 2)}
        rise[i] = round(d["peak_rms"] - q["peak_rms"], 3)
    rank = sorted(rise.items(), key=lambda kv: -kv[1])
    top = rank[0][0] if rank else None
    ok = (len(rank) >= 2 and rank[0][1] >= min_level and detail[top]["gain"] >= min_gain
          and rank[0][1] >= min_ratio * max(rank[1][1], 1.0))
    if not ok:
        both = len(rank) >= 2 and rank[1][1] >= min_level
        why = ("both devices rose by a similar amount: one mixed or duplicated stream? try --audio-api WASAPI" if both else
               "neither device carries a signal above its silent baseline: nothing sounded on USB audio "
               "(unit streaming? headset volume?), or the wrong devices")
        raise ValueError(f"no capture device stands out when unit A sounds ({why}); rise {rise}, detail {detail}")
    return {"A": top, "B": [i for i in capture.indices if i != top][0], "energy": rise, "detail": detail}
