# Replicated state under packet loss

Stage 1 Wi-Fi candidate, using the WZ26-compatible FM-Link replica format.
The evidence here comes from Linux host simulations of the real session code
and 32-frame audio blocks. No radios or physical devices were involved.

## Failure cases and repairs

Run `python3 tools/build.py --gen-only` and then `python3 tests/wz_state_test.py`
from the repository root. The fixture uses two isolated instrument instances.
It injects the same accepted control events as the session dispatcher.

| Fault injected | Before | Regression requirement |
| --- | --- | --- |
| Apply B after both surveyed A. Drop every live publication of the return to A. | Guest stayed at 61 while host returned to 62 through three surveys. | Guest converges to 62 within three track queries even with live delivery disabled. |
| Replay the previous guest's first and steady-state queries after a successful rejoin. | The opening query changed the host epoch back and discarded the new queue. | Epoch and pending edit survive both replays. The two mixers apply the new value. |
| Drop the link before the presentation block of an accepted host turn. | Host stayed at 62 after its panel reported 71. | Fill all 16 scheduled and 64 waiting entries. The host retains the final level on every track in order. |

Live track, lock, global and cue edits invalidate the corresponding surveyed
parts. The guest keeps playing while it refreshes those parts. It withholds
the aggregate digest until every part is known again. On the host a new
epoch must open with the original sample query. The previous two epochs
are retired in RAM, including across a temporary disconnect. On retirement
the host drains accepted changes and releases in order, with audio interrupts
enabled between changes. It skips transient triggers, performance presses,
mirrors already applied while stopped and steps already in the host pattern.

In the independent `tests/wz_bulk.py` simulation, warm validation took
919.72 ms without faults and 983.55 ms with deterministic loss and duplication
in either device order. Both match the pre-change run. The bulk test also
exercises damaged transfers, missing samples and mixed firmware generations.
The `wz_live.py`, `wz_handover_test.py` and `wz_recovery_test.py` suites pass.

## Boundaries of the evidence

- The project identity in this path is a digest of surveyed section hashes
  plus the cue serial. The host rechecks it for a scheduled start or a
  running position snapshot. The guest stages samples, chain dependencies
  and locks and keeps a personal working copy for departure. Playback state
  includes step phase and RNG. An already ringing voice or an effect tail
  cannot be reconstructed exactly from the project.
- A live publication carries a guest epoch, a 16-bit serial, a host deadline
  and a bounded duplicate window. Panel grants, handover revisions, live
  serials and file transaction cookies are separate. They do not constitute
  a durable project revision, a distinct identity for every playback run or
  a replay log across reboots. A fresh authenticated session is still needed
  after restart. A two-entry retired list only covers recent delayed packets.
- Split ownership is checked at admission. A handover invalidates stale
  grants. An already accepted turn can still be in the FIFO at the boundary.
  Exercise saturation across simultaneous handover, tempo, stop and cue
  changes before claiming full conflict and scheduling coverage.
- The stopped save transfer checks dependencies and section hashes separately
  from live replication. These tests do not qualify interrupted flash writes,
  near-full physical storage, every MIDI/editor route or real radio timing.
