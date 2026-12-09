# Live edits during playback

Run `python3 -B tests/wz_live.py` with the same Linux prerequisites as
the [paired transfer test](bulk.md). The fixture compares the Classic
and negotiated Wi-Fi paths on two firmware instances with independent
local mixes and SBC sinks. It injects a panel event and measures time to
acceptance in the peer's event queue, then to application in both sound
engines. For steps the host's sequencer reads the scheduled step bank.
The panel's immediately updated drawing would give a misleading result.

## Simulated measurements

The table shows milliseconds in an isolated build with Split handover and
bulk transfer. Each direction has 32 consecutive steps and 32 consecutive
level turns during playback. The link adds 11 mixer blocks each way
(7.98 ms). The deadline column counts peer acceptance at or above 20 ms.
Engine times include the deliberate scheduling window.

| Origin and control | Classic median acceptance / both engines | Wi-Fi acceptance median / p95 / worst | Deadline misses | Wi-Fi both engines median / p95 / worst |
| --- | ---: | ---: | ---: | ---: |
| Host step | 11.61 / 52.22 | 10.88 / 11.61 / 11.61 | 0/32 | 31.91 / 32.64 / 32.64 |
| Guest step | 11.61 / 60.20 | 10.88 / 11.61 / 11.61 | 0/32 | 39.89 / 40.62 / 40.62 |
| Host level | 8.70 / 48.60 | 8.70 / 8.70 / 9.43 | 0/32 | 29.01 / 29.01 / 29.01 |
| Guest level | 26.11 / 74.71 | 8.70 / 26.11 / 26.84 | 10/32 | 37.72 / 55.13 / 55.85 |

The guest still needs a read round trip for the first turn and after
grid refreshes. A burst used ten reads for 32 turns. With the deterministic
loss and duplication pattern from the transfer fixture and either role
order, the four median results held and maximum engine skew was one
32-sample block (0.73 ms). The tests also deliberately lose a TURN
reply, reject a revoked grant and its replay, and drop the first note
publication. Both simulated SBC queues reported zero dropped frames.

These results exclude physical scanning, real radio contention, headset
latency and the time until an edited step next plays. The physical
input and listening gates remain open. Isolated turns, general menu
operations and preset loading need separate measurements.

## Guest edits (full control)

Since 9 December 2026 the guest uses the normal pages ([player guide](../../WANDERZIRKUS.md#edit-from-either-unit)). [`bt_edit.c`](../../firmware/src/bt_edit.c) turns each guest write into an EDIT (tag `0xb8`, 20 bytes: action and flags, track, id, value, live key, serial, assignment revision, order sequence, compare base). The host checks it like its own panel input (ownership in Split, the revision, sample assets, the live queue) and applies it under the interrupt guard through the same `session_control` path, so the guest hears it through the ordinary scheduled live event. The host answers with an ACK (`0xb9`, 12 bytes: serial, status, action, its value, live key); a repeated serial gets the first answer again.

- Knobs, globals, solo, fill, locks and steps are keyed: a newer turn of the same control replaces the unsent one, and the last edit the host receives wins (both players on one knob end equal). Steps and song rows carry a compare base; the later of two changes to the same step or row is refused (CHANGED ON HOST) and the guest takes the host's value back.
- Song operations, lock clears and PERFORM keys are ordered: one in flight, in order.
- The guest shows a knob's pending value at once. A step changes on its screen at once; during playback its sequencer keeps playing the old step until the host's scheduled echo, so both units change it in the same block.
- A handover or layout change takes the affected unanswered edits back (a step returns to what the guest last saw, and the replica checks the track again). A relink, new run or project load (another live key) forgets them; the replica fetches the new state anyway. 16 unanswered edits at most (TOO MANY EDITS beyond). An edit unanswered for 1.8 s is dropped (NO REPLY).
- The guest probes once a replica is ready (serial 0, every 250 ms until answered). A host without EDIT never answers; the guest then keeps the shared editor and the native grants above.

### Simulated measurements

`python3 -B tests/wz_fullctl_test.py`: two host-compiled units, actual EDIT and ACK frames, SHARED unless noted. From the guest's turn or tap to the host's project, then to the guest's sound engine:

| Case | Host | Guest engine |
| --- | ---: | ---: |
| FX, stopped | 0.7 ms | 1.5 ms |
| FX, playing | 29.0 ms | 29.7 ms |
| FX, stopped, 8 ms each way | 9.4 ms | 18.9 ms |
| FX, SPLIT own track, stopped | 0.7 ms | 1.5 ms |
| Step, stopped or playing (host's project) | 0.7 ms | |

The same test turns one knob on both units three times, loses an EDIT and an ACK, refuses a partner track and a stale revision in SPLIT, takes a track by handover, relinks and loads a project with edits unanswered, and compares project digests (tracks, globals, locks) after each case. `tests/wz_live.py` above now runs in SPLIT with full control, plus once against a simulated older host (the guest's EDIT dropped) that repeats the native grant checks:

| Guest, SPLIT, simulated | Acceptance median / p95 / worst | Misses ≥ 20 ms | Both engines median / p95 / worst | Skew |
| --- | ---: | ---: | ---: | ---: |
| Step, full control | 10.88 / 11.61 / 34.82 | 1/32 | 39.89 / 40.62 / 63.83 | 0.73 |
| Level, full control | 8.70 / 32.64 / 33.37 | 2/32 (3/32 with loss) | 37.72 / 61.65 / 62.38 | 0.73 |
| Step, older host (native grid) | 10.88 / 11.61 / 11.61 | 0/32 | 39.89 / 40.62 / 40.62 | 0.73 |
| Level, older host (native grant) | 8.70 / 26.11 / 26.84 | 10/32 | 37.72 / 55.13 / 55.85 | 0.73 |

With full control the guest's level turns need no grid reads (0 instead of 10 per 32 turns) and miss the 20 ms mark less often; their tail is longer, most likely (not measured separately) because a turn made while the previous one is unanswered waits for that answer before it leaves. Host-side rows are unchanged.

These are software peers: radio timing, real scan rates and listening are the [desk checklist](remote-panel.md#guest-full-control-on-the-desk).

## Scheduling and consistency

Wi-Fi peers negotiating the bulk format use a 28 ms lead and 7 ms repeat
interval. PLAY and busy queues keep the longer start lead. Classic uses
the existing 48 ms and 12 ms intervals. The guest retries pending grid
and native requests after 24 ms on the negotiated path. A successful
native turn returns a grant for the new value. Only the same track and
knob can reuse it within 150 ms of the previous request. A grid request
or refresh retires the cached address. The host still checks the grant,
current value, identity, ownership and request serial. A failed turn
reports a conflict and cannot silently retry against a fresh address.

A rapid step run exposed an older replica INFO arriving after a scheduled
edit. The guest now flags the outstanding query as well as any ongoing
transfer. Foreground service retires the cookie and requests a fresh
snapshot. Installation checks for intervening edits again inside its
interrupt guard after verifying the payload.

The isolated Wi-Fi and Classic builds passed the updater, loader,
Bluetooth boot and RAM gates. Wi-Fi used 538868 bytes of image, 89732 of
static RAM and 331568 of pool. Classic used 578508, 93212 and 335676
respectively. The bulk, handover and Wi-Fi pair regressions also passed.
No hardware was flashed.
