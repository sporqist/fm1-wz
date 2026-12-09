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


def onsets(env, hop_ms=1.0, min_gap_ms=80.0, min_peak=300):
    """onset times in ms: the envelope crossing a threshold a quarter of the way from the noise floor to the peak, after
    it fell below half of that threshold and stayed apart by min_gap_ms. [] when there is no signal worth the name."""
    if not env:
        return []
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
    """mean |x| of an int16 array: what identify_devices compares"""
    return sum(abs(x) for x in samples) / max(1, len(samples))


# ---- capture
class AudioUnavailable(RuntimeError):
    pass


def _sd():
    try:
        import sounddevice
        return sounddevice
    except Exception as e:
        raise AudioUnavailable(f"audio capture needs the `sounddevice` package (pip install sounddevice): {e}")


def find_devices(match="fm-1"):
    """[(index, name, hostapi, channels)] of input devices whose name contains match, one host API only (the first that has
    any) so a device is not listed once per API"""
    sd = _sd()
    apis = sd.query_hostapis()
    found = {}
    for i, d in enumerate(sd.query_devices()):
        if d["max_input_channels"] > 0 and match in d["name"].lower():
            found.setdefault(d["hostapi"], []).append((i, d["name"], apis[d["hostapi"]]["name"], d["max_input_channels"]))
    return next(iter(sorted(found.values(), key=lambda v: -len(v))), []) if found else []


class Capture:
    """several input devices recorded at once as int16, 2 channels (or fewer if that is all there is)"""

    def __init__(self, indices, sr=DEFAULT_SR):
        self.sd, self.sr = _sd(), sr
        self.indices = list(indices)
        self.buf = {i: array("h") for i in self.indices}
        self.t_first = {}
        self.streams = []
        self.ch = {i: min(2, self.sd.query_devices(i)["max_input_channels"]) for i in self.indices}

    def _cb(self, i):
        def cb(indata, frames, tinfo, status):
            self.t_first.setdefault(i, time.perf_counter())
            self.buf[i].frombytes(bytes(indata))
        return cb

    def start(self):
        for i in self.indices:
            s = self.sd.RawInputStream(device=i, samplerate=self.sr, channels=self.ch[i], dtype="int16",
                                       callback=self._cb(i))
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

    def onsets_abs(self, i, t0_ms=0.0, t1_ms=None, **kw):
        """device i's onsets between two times of the shared timeline, in that timeline (each device's first buffer is
        placed at the perf_counter time its callback first ran: good to about one buffer)"""
        shift = (self.t_first[i] - min(self.t_first.values())) * 1000
        ch = self.ch[i]
        a = max(0, int((t0_ms - shift) / 1000 * self.sr)) * ch
        b = None if t1_ms is None else max(0, int((t1_ms - shift) / 1000 * self.sr)) * ch
        base = shift + a / ch / self.sr * 1000
        return [base + o for o in onsets(envelope(self.buf[i][a:b], self.sr, ch), **kw)]


def identify_devices(capture, drive_a, quiet_s=0.6, drive_s=1.2):
    """which capture device is unit A's: unit A is driven (drive_a() sounds a note on A only, returns after releasing it)
    while all devices record; the device with the clearly largest energy is A's. {'A': index, 'B': index, 'energy': {...}}
    or raises ValueError when no device stands out (the two are then not told apart and the audio checks are skipped)."""
    time.sleep(quiet_s)
    m0 = capture.mark()
    drive_a()
    time.sleep(drive_s - 0.2)
    m1 = capture.mark()
    en = {i: energy(capture.segment(i, m0[i], m1[i])) for i in capture.indices}
    rank = sorted(en.items(), key=lambda kv: -kv[1])
    if len(rank) < 2 or rank[0][1] < 20 or rank[0][1] < 5 * max(rank[1][1], 1):
        raise ValueError(f"no capture device stands out when unit A sounds: energies {en}")
    other = [i for i in capture.indices if i != rank[0][0]]
    return {"A": rank[0][0], "B": other[0], "energy": en}
