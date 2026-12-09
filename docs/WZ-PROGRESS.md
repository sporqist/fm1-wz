# Wanderzirkus delivery checklist

The [roadmap](WZ-ROADMAP.md) defines scope. This log separates tests on a computer from physical FM-1 results. Stage 2 is outside the current work.

## Stage 0 · 7 December 2026

- [x] [Recover the cloud firmware and reproduce the Wi-Fi package](experiments/cloud.md). The two clean builds match the original package digest. Panel pairing supplies credentials at runtime.
- [x] Integrate the [cloud research and studies](research/README.md), [Firmware Room](FIRMWARE_ROOM.md), linker explorer and isolated connectionless probe. Both Wi-Fi images passed [muted browser replay](experiments/room.md). The unauthenticated experimental transport stays out of the firmware.
- [x] [Reproduce WZ26 twice](experiments/reference.md) from clean checkouts. Both application, loader and installer checks passed byte for byte.
- [x] Establish a [separate public comparison](experiments/reference.md#separate-public-source-and-stack-comparison). All 50 non-BLE functions matched. Keep the missing historical frozen-base-11 comparison explicitly skipped. Classic task stacks still need physical measurements.
- [x] Run the host audio and paired-session suites from clean sources under GCC and Clang. Add a sanitizer run and compare SBC output with the WZ26 reference.
- [x] Run the full GCC drum suite against the WZ26 source guard with Node and all four external fidelity references. All tests ran. The USB bus model now reproduces the 2 kHz polling fault under GCC and Clang with division-by-zero traps enabled.
- [x] [Capture the eight-track paired baseline](experiments/pair.md). With simulated transit and loss, initial join took 8.77 s and warm recovery took over 9 s before bar wait. Prioritize project transfers and guest editing after row changes.
- [x] [GitHub Actions run 47898943901](https://github.com/sporqist/fm1-wz/actions/runs/47898943901) passed on GCC and Clang, including the sanitized Clang audio build.
- [x] Pin the Linux toolchain archive, verify it before extraction and check existing tools on reuse.
- [x] [Boot the actual package in fm1-emu](experiments/emulator.md). Ten LCD frames, two audio captures and the SAFE START USB identity matched. [Firmware Room](experiments/room.md) now imports the recovered packages.
- [x] [Measure incremental builds](experiments/incremental.md). The radio edit took 25.14 s versus 38.13 s clean. A menu edit still rebuilt both large objects. Keep clean release builds.
- [x] Verify [signed build reports](experiments/report.md) using disposable keys on the actual reference builds. Application, loader and installer match. Runtime stack headroom is unknown.
- [x] Run Windows web and editor automation locally. Both passed, including 233 editor checks. Regeneration of device data needs a C compiler on PATH. The package-specific browser check requires a separate installer fixture.
- [x] Correct the Windows generator dependency. [Run 47908190943](https://github.com/sporqist/fm1-wz/actions/runs/47908190943) passed GCC, Clang and Windows. The [Wi-Fi candidate job](https://github.com/sporqist/fm1-wz/actions/runs/47915027290) passed alongside the host jobs.
- [x] C1/C3. [Compare open LLVM and binary tools](experiments/llvm.md) on Windows and Linux. 8 December: the ROM findings are resolved by a dataflow guard with negative fixtures, and both editions pass every release gate with no whitelist. **Adopt for WZ 1.0 (`make firmware wifi`), pending hardware; the JieLi build stays as the fallback (`make firmware-vendor wifi-vendor`).** Linux and native Windows give the same bytes. RAM code has 20 B spare. Host- and emulator-verified.
- [x] C4. [Compare four packaged builds](experiments/comparison.md). Vendor WZ26 and the patched vendor build matched. Open builds saved the same project but missed fast encoder input and started 256 audio frames earlier in the emulator. 8 December: both causes fixed in the firmware (the encoder drop and the LCD waits); the JieLi and open builds now make the same frames and byte-identical audio at 1x, 2x and 3x knob speed, WZ26 and Wi-Fi.
- [x] C2. [Compare AC79 1.2.14](experiments/sdk14.md) with both WZ26 vendor builds. Keep 1.2.13 pending Wi-Fi integration and hardware tests.
- [x] O1–O3. [Measure selective LTO, profiles and DSP](experiments/optimization.md). SBC-only LTO saved 116 bytes. Keep release flags pending hardware timing. Both compilers encountered target profile limitations.
- [x] R1–R3. [Radio and Link host probes](experiments/radio.md) passed. Advance bounded scheduling to Wi-Fi integration. Retain the current headset implementation and qualify interoperability on hardware separately.
- [x] M1–M3. [Model RAM, flash and interrupted writes](experiments/layout.md). Keep the existing partitions. A second full image cannot fit. Wireless recovery still requires a trusted loader design and hardware qualification.
- [x] Record [toolchain choices, fallback and reproducibility evidence](experiments/handoff.md) for the Stage 1 candidate.
- [x] V1, V2 and V4–V10. [Measure the vendor libraries and replace the Wi-Fi Bluetooth stack on the host](experiments/vendor-libs.md). The vendor archives take 126 KB of the Wi-Fi image. fm1-base's open stack links with 78,076 bytes less flash and no binary-only library. Keep the vendor stack pending a headphone port and hardware tests. V3 [trims the vendor stack](experiments/vendor-trim.md) separately.
- [x] [Trim the vendor radio stack](experiments/vendor-trim.md) with checked link-time stubs. Saves 1,112 and 1,116 bytes of flash and 192 and 176 bytes of RAM in Wi-Fi and WZ26. The pool is unchanged. WZ26 matched in the simulator. Pairing, reconnect and heap high-water need hardware.
- [ ] Qualify candidates on a physical pair after consent.

### Host evidence

Run from a clean Linux checkout with Python 3, Pillow and the chosen host compiler. No SDK, private recordings or connected device is needed.

```sh
CC=gcc sh tools/wz_host_checks.sh
CC=clang SANITIZE=1 sh tools/wz_host_checks.sh
```

GCC 14.2 and Clang 19.1.7 passed audio, paired playback, recovery, Split, Shared and Time Sync tests on WSL. The initial Clang UndefinedBehaviorSanitizer run caught signed left shifts of negative samples in the DC blocker and SBC encoder. The corrected audio fixture passed AddressSanitizer and UndefinedBehaviorSanitizer. Both compilers produced the same 44,544-byte SBC capture before and after the fix, including the sanitized run. The script checks its SHA-256. This covers the test mix, not every possible input or real headset delivery.

## Stage 1 · Engineering candidate

**Feature freeze since 8 December 2026:** only the hardware rounds and their fixes remain. Stage 2 continues in a separate firmware.

The [handoff and rollback procedure](experiments/cloud.md) preserves both reference packages. Physical qualification remains outstanding.

- [x] Establish the Wi-Fi candidate on the host. Run panel pairing, independent audio encoding, outage recovery and wide saves on simulated instruments.
- [x] [Share drawing helpers and optimize constant bounds](experiments/ui-space.md). Recover 4,192 bytes in the Wi-Fi build. All 898 integrated LCD fixtures matched.
- [x] [Reject stale transport and duplicate clock samples](experiments/clock.md). The simulated counter boundary case now holds within 1.007 ms. Physical output skew remains unmeasured.
- [x] Add the signed PEER tempo badge. Verify guest requests, lost receipts, host changes, menu suppression, expiry and rollover on the host computer. The optional TIME extension leaves the five-byte clock prefix intact.
- [x] [Accelerate project and position transfer](experiments/bulk.md). The integrated simulation with loss joined in 875 ms and revalidated in 963 ms. A missing 66,049-byte sample with damage took 9.98 s to join.
- [x] [Negotiate track handover and presence](experiments/handover.md). Test delayed and duplicate operations, competing offers and return after link loss with both software peers.
- [x] [Measure the stereo bus and add optional peak protection](experiments/master.md). The default Classic render remains bit-exact. Test the mixer and routing controls separately.
- [ ] Verify accepted revisions, conflict handling, clock, recovery and dual-headset playback together on real instruments.
- [x] [Reuse verified turn grants and retire stale replies](experiments/live.md). Median simulated guest knob acceptance fell from 26.11 to 8.70 ms. Ten of 32 turns still exceeded 20 ms. The median engine application time was 37.72 ms.
- [x] Separate Session, [Bluetooth](experiments/headsets.md) and Audio Output. Exercise pairing, duplicate receiver names, shared and personal click controls, cancellation, and the Digital Only warning. Unsupported headphone battery telemetry is labelled N/A.
- [x] Show session overview and offer, request and accept track transfers. Check incremental display, ownership conflicts and Time Sync transport hints.
- [x] [Offer stopped recovery at startup](experiments/stopped-recovery.md). Verify both choices through the actual panel input handlers. Simulate interrupted writes, corruption, full A–D and cold rejoin. Playback edits in RAM remain vulnerable until a stopped checkpoint.
- [x] Add MIXER, display dimming, decorative motion options, stable view recall and local names in the Wi-Fi edition. Two panel simulations exchanged names and edited channel levels during playback. One active meter strip transferred 3,600 pixels. A static mixer transferred none.
- [x] Show bar, beat and subdivision with partner, motion and lock marks. STEP transferred 2,537 LCD pixels at a beat and 5,074 on bar rollover. These are bus counts, not measured frame rates.
- [x] Validate the [project browser](experiments/projects.md) and its confirmation guards with an audition stub. Repeat with the private voice.
- [x] [Browse and preview sounds](experiments/sounds.md) on both panels. The private project test produced 32 non-silent Bluetooth blocks per role with unchanged master, flash and tracks. Transition edge results varied. Listening tests remain open.
- [x] Publish and merge the reviewed [cloud additions](https://github.com/sporqist/fm1-wz/tree/handoff/cloud-additions). Pin the candidate name and [verify bootstrap reuse and provenance](experiments/report.md).
- [x] [Recover accepted live state](experiments/state.md) after dropped edits, a stale guest epoch or disconnect before queued changes apply. Exercise all 80 queued entries.
- [x] [Measure headphone queues and recovery](experiments/headphone-queues.md). Delay padding added 23.22 ms and lost more audio during a downstream outage. Keep fixed startup with one bounded media restart.
- [x] [Reduce drawing traffic](experiments/frames.md) on busy pages. All 1,792 simulated frames matched full redraws. Desktop timing cannot establish target frame rate.
- [x] Restore default render costs within existing budgets. ROOM measured 185/210 and MEMB 82/106. 18,432 dedicated software blocks matched before and after. Add the missing LAYER render hash without changing the other 45.
- [x] Restore personal recovery for a saved guest starting solo. Check manual startup and automatic guest startup separately. Show the selected headset and guidance on Monitor Alignment.
- [x] Guard [MIDI](experiments/session-midi.md), USB editor and raw sample selectors. Exercise ownership refusal, a full queue, lost acknowledgements and a guest recording occupying the same bank.
- [x] Boot [275df13](experiments/handoff.md) and WZ26 using the muted Firmware Room worklet. Publish the [candidate player guide](WZ-CANDIDATE.md).
- [x] Repeat the public comparison with all drum fidelity references and Linux Node 22.14.0 at `09c8469`. All available host tests passed. The original private H2/H3 comparison remains skipped.
- [x] Cover [dormant banks and clamped locks](experiments/sample-dependencies.md), including both guest remap directions. Keep pre-upgrade recovery work in a named slot before changing versions.
- [x] Exercise click direction, comparison, cancellation and the muted-output guard. Test the [console analysis](experiments/soak.md) and [common-recorder skew checker](experiments/skew.md) with synthetic input.
- [ ] Finish integration measurements, physical listening tests and release packaging.
- [ ] Wireless installation is [blocked by storage and the recovery loader](experiments/ota.md). USB recovery passed 715 simulated interruption cases. Keep the existing loader and wireless installation disabled.
- [x] Keep a rejoining guest in headset pairing and drain the playing edit queue before a stopped panel commits. Both have simulated regression tests. The Wi-Fi app grew 112 bytes.
- [x] [Pair new partners by comparing six digits](experiments/guided-pairing.md) instead of typing a code. Simulate approval, decline, cancel at each step, a relay, tampering, timeouts, stale discovery and remembered rejoin. The Wi-Fi app grew 3,124 bytes. Typed codes are removed.
- [x] [Carry the Wi-Fi session over sealed raw 802.11 frames](experiments/raw-link.md) without association or IP. In simulation the link withstood tampering, replay, reflection, a wrong bond, stale hellos and nonce reuse. The Wi-Fi app has 9,316 bytes free instead of 468. WPA2 and UDP remain behind `WZ_WIFI_IP=1`. Reception and MAC CCMP without association need hardware checks.
- [ ] Two-player hardware qualification, listening tests and release documentation.
- [x] Fix a lost encoder detent: `enc_drop` threw away a click the scan completed while a `ui_input` pass ran, depending on the pass's length (and so on the compiler). `enc_hold` and `enc_drop_held` keep it for the next pass. Fix only, no feature. JieLi image 48 B smaller on WZ26 and 96 B on Wi-Fi, static RAM +16 B (WZ26) and +32 B (Wi-Fi). Host- and emulator-verified.
- [x] Time the LCD power-on waits with TIMER4 instead of counted loops, so they do not depend on the compiler. JieLi image a further 32 B (WZ26) and 48 B (Wi-Fi) smaller. Host- and emulator-verified.
- [x] Drop `lib_sbc_eng.a`, `lib_ccm_aes.a` and `circular_buf.c.o` from the Wi-Fi link (V5/V6): byte-identical image and installer with both compilers.
- [x] Make the open LLVM the release build and keep the JieLi build as the fallback ([BUILDING.md](../BUILDING.md)). The hardware rounds qualify the open build; the fallback ships if they fail it.
- [x] Drop the sound-compatibility requirement (owner decision, 8 December 2026). Features stay; their implementation and exact sound may change. Projects must still open without data loss.
- [x] [Reclaim memory](WZ-STAGE-1.md#memory-reclamation) for hardware fixes. The raw link and the vendor trim leave the Wi-Fi app 10,428 bytes of flash and the Classic app 3,452 bytes (`c35cf7a`). The Classic pool still has 196 bytes. Under the feature freeze, the restored sound items move to Stage 2.
- [x] [Guest full control](experiments/live.md#guest-edits-full-control) (owner request 9 December 2026; the freeze lifted for it). The guest uses the normal pages: FX, sounds, mixer, mute and solo, FILL, PERFORM, steps, locks, motion and the song. Each change goes to the host as an EDIT, which the host checks and plays on both units as its own; the guest shows it pending until then. New settings start in SHARED. Simulated on two host-compiled units: stopped and playing, the same knob on both, lost EDIT and ACK, Split refusals, a handover, relink and project load, with equal project digests afterwards; an older host keeps the native panel. LLVM release image +6,584 B (566,060 to 572,644; 8,920 B left in the slot), static RAM +528 B (93,084 to 93,612; 548 B under the BLE gate), pool unchanged; measured with `tools/build.py` on WSL. Hardware: [the desk checklist](experiments/remote-panel.md#guest-full-control-on-the-desk).
- [x] Session editor reduced to its PROJECT and VARIATION pages, native fallback removed (owner approval, 9 December 2026). A guest shows SYNCING until full control is ready; older hosts are unsupported. The grid poll and the other editor sections are gone. Host-compiled checks only.
- [ ] Guest full control on two physical units: the desk checklist, then listening.
