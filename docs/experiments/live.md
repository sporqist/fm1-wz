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
