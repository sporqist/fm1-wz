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

## Negotiated run and project boundaries

Two Wi-Fi peers opt in per guest epoch. The opening bulk query places
`WSC1` in its unused manifest field. The host echoes INFO bit 5. An older
host ignores the marker and an older guest never sends it. Neither activates
the extension. An agreed epoch refuses legacy operations and INFO downgrades.
A new connection negotiates from scratch. Time Sync and BLE retain their
existing formats.

The host advances a 24-bit counter on starts, restarts, stops and actual
project or variation replacements. A project change advances the upper
16 bits even when reloading the same slot. A transport edge increments the
low byte with carry. The host announces the counter relative to the guest
epoch in the 29 available bits of a 20-byte STATE. The low three bits of
byte 16 still advertise song mode and layout. A guest checks modular order
before updating its clock. The original six-bit PLAY indicator remains
available to the timing engine. Sequence numbers of individual publications
are independent of these boundaries.

Live notes remain 19 bytes. Their epoch field now combines the epoch and
counter. The guest binds its manifest to the same identity for start and
position validation. PING commands and PONG receipts append the four-byte
identity, staying at 14 and 15 bytes. Expired commands cannot execute, but
their clock probes are still useful. Crossing a boundary retires old grid
and menu grants and queued guest retries. The host retains accepted patch
changes within a project, drops stale attacks across transport changes and
discards the old queue when replacing the project. Automatic recovery to a
slot alone does not replace the working project. Loading that slot does.

The paired fixture withholds a hit and tempo change until STOP, then replays
them while the hit deadline is still valid. It tries a delayed PLAY, strips
the extension, and replays an old STATE with a newer beacon sequence. It
also attempts to reuse valid grid and menu grants after identical slot
reloads. Finally it adjusts tempo and starts playback under the new identity.
A separate run paired the scoped build with the prior Wi-Fi build at
`28da093`. Validation with loss took 983.55 ms with the prior build in
either role. Session authentication remains the responsibility of the
underlying link. The counter only protects against stale traffic.

At revision `28da093` the isolated RC1 build grew from 576,132 to 577,508
application bytes. The pool grew by eight bytes. RAM outside the pool
remained 91,320 bytes. The 65 update reference functions matched.

## Boundaries of the evidence

- Project content is checked with a digest of surveyed section hashes
  plus the cue serial. The host rechecks it for a scheduled start or a
  running position snapshot. The guest stages samples, chain dependencies
  and locks and keeps a personal working copy for departure. Playback state
  includes step phase and RNG. An already ringing voice or an effect tail
  cannot be reconstructed exactly from the project.
- A live publication carries a guest epoch, a 16-bit serial, a host deadline
  and a bounded duplicate window. Panel grants, handover revisions, live
  serials and file transaction cookies are separate. They do not constitute
  a persistent revision or a replay log across reboots. A fresh authenticated
  session is still needed after restart. A two-entry retired list only covers
  recent delayed packets.
- Split ownership is checked at admission. A handover invalidates stale
  grants. An already accepted turn can still be in the FIFO at the boundary.
  Exercise saturation across simultaneous handover, tempo, stop and cue
  changes before claiming full conflict and scheduling coverage.
- The stopped save transfer checks dependencies and section hashes separately
  from live replication. These tests do not qualify interrupted flash writes,
  near-full physical storage, every MIDI/editor route or real radio timing.
