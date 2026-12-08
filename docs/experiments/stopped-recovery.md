# Stopped project recovery

The Wi-Fi session candidate adds a boot choice for solo and Host. A new guest session uses the current host mix. The guest's previous recovery and named projects stay local. A reboot retires borrowed tracks, then the host publishes the current Split allocation during rejoin. No audio starts as part of a local resume.

## What survives

- Automatic recovery snapshots the current project, base pattern, motion and locks, variations, project settings, song, selected track and current variation. The active variation uses the CRC-covered reserved byte of the existing 40-byte WCR1 commit. Its range is 0–7. Older records select the base variation.
- Resume installs an unsaved working image in RAM. Keep named dismisses the choice for this boot. Neither response writes A–D or consumes the recovery copy. Existing project-load discard and save confirmations still apply. Returning guests bypass this choice. Live clock routing stays local.
- Only a complete checkpoint with valid component CRCs, links and current dependency hashes is offered. A changed sample, dependent row or personal patch can make a copy unavailable. An intervening edit, active session or transport blocks a stale Resume. The UI can still dismiss the choice.
- The last active step, arbitrary playback position and edits held only in RAM are not durable. If power fails during playback, **everything since the last successful stopped checkpoint or explicit save can be lost**. A full variation bank, a busy store or an unavailable dependency can extend that interval.

## Showing what is not safe

The top bar shows an inverted `!` tag whenever the working state differs from what a power cut would restore, and the SAVE LED glows once when a stopped checkpoint commits or a SAVE is written. The marker reuses `ss_digest`: every 250 ms `ss_safe_poll` hashes the live state with the three slot and role-clock cursors masked (`ss_edit_digest`) and compares it with the digest taken at the last point the checkpoint held the live state (boot, a commit, a Resume, or a stopped check whose key equals the saved one). When they differ and the loaded slot is dirty or absent the tag is shown. No export runs and no flash is written. Where no checkpoint is taken (a session guest, CLK LINK, a pending Resume, 30 s after a write) the tag stays until a save or commit.

## Flash and scheduling

Each of three ranges has eight 4 KiB sectors. Four populated named slots can each pin one record, one lock bank and one variation bank. Recovery skips every pinned sector and the current recovery generation. It rotates across the other positions, writes and checks each new payload before programming the commit header, then reads that header back. A colliding named save relocates the recovery first. All writes fit below the updater's 0xf00 sweep. No flash region, project schema or persistent RAM layout grew.

The main service checks at 700 ms intervals while stopped. A quiet-panel digest avoids repeatedly exporting the full live project under an interrupt mask. The full export runs again at least every 30 seconds of continuous idle. Two matching snapshots are required for a changed revision. With a free store and ordinary polling the first changed revision takes about 0.7–1.4 seconds after settling. Subsequent automatic commits are separated by at least 30 seconds per boot, with a 10-second write-error retry delay. Explicit saves and required relocations are independent. Cursor, selected track and external clock changes alone cause no write.

A bounded playback journal would still need page programs and eventually an erase. The existing flash driver blocks the audio path during erases, and all three ranges can contain named data, the last known good checkpoint and a replacement. No separate pre-erased journal or proven nonblocking flash path is available in this layout. Recovery therefore stays stopped. No flash endurance rating or hardware timing has been inferred from the simulator.

## Validation

Run `python3 tools/build.py --gen-only` then `python3 tests/wz_recovery_test.py` on Linux. The tests use independent panel cores with simulated NOR and radio boundaries.

- A complete fixture with all A–D slots populated took 34 erase/program operations for one changed checkpoint. All 35 cut boundaries recovered a complete old or new revision. Corrupting each of the three newest payloads separately fell back to the prior generation. Cuts are between operations and do not model analog failures within a page program.
- Sixteen changed snapshots with variations made 48 erases, four per available sector across the three ranges. Repeated stopped checks without edits and an active transport produced no automatic writes. Neither boot choice changed a flash byte.
- Paired checks cover a guest taking track 1, an accepted edit, a cold restart of both cores, host recovery and automatic rejoin with eight matching track hashes. The guest kept its personal named projects and recovery copy. The existing interrupted named-save relocation and missing-sample checks also passed.

Physical brownout, radio coexistence, write latency and physical flash endurance remain unverified.
