# Split handover and partner presence

This optional FM-Link extension runs in the main service loop. The Wi-Fi session edition enables it by default. Set `WZ_HANDOVER=1` for a direct-link development build, subject to target memory checks. A peer without the extension ignores its grid requests for reserved track 255. No new bytes are added to the project, recovery record, MIDI clock or audio renderer.

## Protocol

Each 20-byte message starts with `g ff`, a version, layout and sender byte, and an opcode. The remaining fields are the guest's current live epoch, the host assignment revision, a host-clock tick, an eight-bit host ownership mask, a track index and a serial. Integer fields are little-endian. Discovery echoes a guest challenge to distinguish assignment snapshots across layout changes. In Shared, both players retain access. New Wi-Fi settings start in Shared; the tests that exercise handover select SPLIT 1-4 first.

An offer and a request both propose flipping one track. The destination is unambiguous at a given revision. The host's proposal wins simultaneous starts. The recipient must accept. Decline and 12-second expiry leave ownership unchanged. A host acceptance publishes one new revision, effective 140 ms later on the host clock. Both main loops apply it on the first service pass at or after the target. A late guest adopts the confirmed assignment when it arrives. The host repeats the grant every 90 ms until acknowledged. The guest repeats its acknowledgement until it receives the current snapshot. A grant delayed beyond the proposal's lifetime triggers a fresh snapshot. A delayed approval cannot start another transfer.

The boundary invalidates old grid tokens, value grants and queued native turns for the transferred track. Another track's outstanding grant survives. It also drops the guest's unanswered [full-control edits](live.md#guest-edits-full-control) for that track: a step the guest wrote goes back to what it saw, and the replica checks the track again. The host refuses an edit that carries an older assignment revision. A layout change invalidates all grants. A lost connection cancels pending work. The host can resume the last applied allocation in RAM for the same radio identity and layout. An explicit Leave, reboot, layout change or different partner retires it. A guest recovering a capable session waits for an ownership snapshot before sending edits. Initial discovery allows a legacy host's original 4+4 editing after 1.2 s. Both players retain at least one selectable track.

Presence is best effort. Changes coalesce for up to one hint per 120 ms, behind regular session traffic. A hint uses byte 12 for the parameter ID, or 255 for track focus alone. Its serial rejects duplicate packets. A received mark disappears after 1.3 s or immediately on link loss. Presence never grants permission.

## Panel contract

- `ws_handover_ready()` gates proposals. `ws_handover_start(track)` takes a zero-based track. Label it Offer or Request according to the current owner, or Return for a borrowed track. `wh.mask` marks host ownership, `wh_group()` the initial layout and `wh.rev` the applied assignment revision.
- `WH_IN` identifies an incoming proposal for `wh.track`. Call `ws_handover_answer(1)` to accept or `ws_handover_answer(0)` to decline. Show pending while negotiating. Keep browsing independent.
- `ws_track_turn(from, delta)` skips other players' tracks. `ws_first_track()` repairs selection. Custom masks require eight explicit HOME rows. Use `ws_owned(track, 0)` for host labels, with separate Shared and Time Sync labels.
- Call `ws_presence_note(track, param)` from local gestures. The guest's full-control gestures already use it. `ws_partner_track()` returns −1 when absent. `ws_partner_param()` returns 255 when no specific parameter is active.

## Simulated checks

Run `python3 tools/build.py --gen-only` and `python3 tests/wz_handover_test.py`. Two complete host-compiled panel cores exchange actual session messages. Their radio and flash hardware are simulated. The same script exercises the direct-link and Wi-Fi session variants. It drops discovery, offer, acceptance, assignment and final acknowledgement messages, races simultaneous requests, delays grid and native preset edits through a transfer and return, exercises group swaps and Shared, and holds assignments back past the timeout. The initial handover and return during playback compare stereo PCM block by block. The tests also cover presence expiry, identity-bound rejoin and explicit Leave.

The legacy Split regression and all four legacy/Wi-Fi save pairings passed separately. These results do not verify physical radios, scheduler deadlines or headset performance.
