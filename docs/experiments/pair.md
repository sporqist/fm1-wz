# Eight-track paired baseline

**Prioritize project and preset transfer.** Added transit alone took the simulated initial join from 0.77 s to 7.97 s. A guest preset turn reached the host in 26 ms, then took more than two additional seconds to converge. Small live steps had a very different profile. These are host simulations with scripted delays, measured on 7 December 2026. No FM-1 or physical headset was used.

## Replay

Run from the repository root on Linux with GCC, Python 3 and Pillow. No vendor SDK or private project is needed. Use a fresh checkout to avoid changing generated headers for another build.

```sh
python3 tools/build.py --gen-only
python3 tests/wz_pair.py --json build/wz-pair.json
sha256sum build/wz-pair.json
```

The [fixture](../../tests/wz_pair.py) and its two C probes returned byte-identical JSON on the frozen WZ26 tree at `14d2468` and the fork at `2b334b8`, using GCC 14.2 and Python 3.13.5. SHA-256 was `e76ee2104e61d0d0750a45946b674414c56953afb6c5ff9ece8d52886bb39f4e`. To repeat on an older tree, copy just the three `tests/wz_pair*` files there. Treat the digest as a comparison point for this fixture and toolchain. Future improvements should change it.

Each of six cases uses two separate copies of the [firmware core](../../tests/wz_pair_device.c) joined at the 20-byte FM-Link boundary. The two [SBC endpoints](../../tests/wz_pair_audio.c) each receive their own core's stereo mix. The endpoint on unit one is set to 44.1 kHz and unit two to 48 kHz. Both fault cases run again with the roles reversed. The script checks that reversing roles preserves all session timings.

The initial pattern has nine enabled steps on each of eight tracks, conditional triggers, alternating pan and a user sample on track eight. Patch seeds are 47 and 22. The host sample has 5,555 data bytes generated with seed 32. The guest has a separate protected bank with seed 77. During transfer of a missing bank the host turns a knob and toggles a step. The fixture verifies both edits, sample identity, preservation of the personal bank and convergence of all eight track hashes.

Each virtual tick renders 32 stereo frames, advances the 24 MHz clock by 17,408 ticks and allows one packet per direction. The guest clock starts 5 ms ahead. Initial clock acquisition takes 883.46 ms on the ideal link. Then the delayed cases hold packets for 11 blocks each way (7.98 ms). Fault injection drops every 97th outgoing packet and duplicates every 43rd surviving opportunity by sequence number, preserving order. The same events, including the first 400-block link outage, replay without random wall-clock input.

## Simulated session times

| Case | Initial join | FM-Link bytes during join | Warm project and clock | Warm including position | Further wait to bar | Total rejoin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Zero added transit | 767 ms | 16,550 | 906 ms | 1,084 ms | 250 ms | 1,334 ms |
| Added transit | 7,970 ms | 19,054 | 7,974 ms | 8,402 ms | 929 ms | 9,331 ms |
| Transit, loss and duplicates | 8,770 ms | 19,534 | 8,774 ms | 9,220 ms | 2,109 ms | 11,330 ms |
| Same faults, missing sample on first join | 18,817 ms | 43,872 | 9,174 ms | 9,601 ms | 1,728 ms | 11,330 ms |

Join starts at the session buttons after clock acquisition. Byte counts include both directions, control traffic and attempted sends before fault injection. The missing sample spanned 9,932 ms across 516 data replies. The fault runs lost 43 of 4,229 and 58 of 5,674 messages across the complete scenarios. The guest already had the bank at rejoin in every case.

The pair starts a looping two-row song with three- and four-step patterns and unequal repeat counts. On row two the harness drops the link, keeps the host running through 290 ms offline, restores connectivity and explicitly opens the session on both panels. Rejoin timing starts at that point. No scan, authentication or automatic discovery time is included. The harness checks continuous host musical time, waits for the guest to validate position and catch up silently, then checks the entry bar. Both fault cases entered 20 ticks into the bar in Q16 beat units, with the first nonzero guest mix block 0.73 ms later. For 6,000 further blocks the row, repeat and all eight step counters and probability states agreed across both song rows. This is a sequencer-state comparison. It does not measure analog output skew.

## Simulated panel and headphone response

For each delayed case the panels alternate one accepted step per track while playing. Times begin at the simulated key press. Peer acceptance means the peer queued the step in [the live scheduler](../../firmware/src/bt_live.c). Application means both engines contained the new gate value. With four observations per direction, nearest-rank p95 equals the maximum.

| Direction | Peer queue median / max | Both engines median / max |
| --- | ---: | ---: |
| Host to guest | 9.43 / 9.43 ms | 49.32 / 49.32 ms |
| Guest to host | 12.33 / 12.33 ms | 60.20 / 60.20 ms |

Immediately pressing a step after switching guest rows produced **WAIT FOR GRID** on each of three moves. [The guard](../../firmware/src/bt_session_native.c) rejected the press. A valid grid arrived 17.41 ms later and the fixture retried the press. These waits are separate from accepted-step times. Preset browsing targeted guest track seven, then moved the cursor to track eight. The host stayed on track four. The host accepted the change in 26.11 ms. All track hashes agreed another 2,605 ms later with cached assets and 2,412 ms later in the originally missing-bank scenario.

The mixers supply uninterrupted 256-frame halves to independent production SBC encoders. The harness skips service for 21 or 33 blocks every 1,379 blocks and pulls at most one packet every five or six blocks. In both fault cases the 44.1 and 48 kHz paths reached 768 and 1,398 queued PCM frames respectively. Maximum successful pull gaps were 43.52 and 47.87 ms. The four role and asset combinations decoded nonzero PCM on both receivers with zero input drops or encoded-queue stalls. These intervals include startup. The model omits radio contention, USB and physical panel cost. This test cannot establish continuous audible playback or replace a 30-minute listening trial.

## Stage 1 follow-up

The [replication loop](../../firmware/src/bt_replica.c) requests one offset at a time with at most 11 literal bytes or 16 sparse bytes in each compact reply. Its sensitivity to added transit makes a bounded window of transfers and cached manifest validation worth testing first. Measure the same cases before and after changing the protocol. Retain the ownership and version guards when improving fast row changes. The live scheduler deliberately allows 48 ms for distribution under light load. Evaluate a shorter deadline separately under loss. Keep the existing corruption, automatic discovery, save and paired PCM checks alongside this fixture.
