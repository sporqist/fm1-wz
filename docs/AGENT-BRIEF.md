# Agent brief: WZ Hortator (fm1-wz)

Read this, then only the sections and files your task names. Numbers below were measured on branch `ident`
(754a252) on 2026-12-09; re-measure before relying on them (`tools/wz_regions.py`, see Rules).

## 1. What this is

- **WZ Hortator** is the Wanderzirkus fork of the Hortator FM-1 drum firmware (itself a fork of upstream Felucca).
- Firmware version line **1.4.0-pre** (`WZ_FW_VERSION`, default in `tools/build_headphone.py`); `VERSION.txt` still says 1.3.0.
- Release edition: **WZ1.0-RC1 Wi-Fi** (host makes a WPA2 channel-6 network, guest enters a code; Classic A2DP headphones per unit).
- Two physical units: **A** and **B** (roles file `tools/hwtest/roles.json`, identified by flash id / serial, never by port name).
- Target: JieLi AC79 (pi32v2), built with the open pi32v2 LLVM; the update loader is a pinned binary.

## 2. Repo map

| Path | What lives there |
| --- | --- |
| `firmware/src/` | The app: engine `dm_*.c`, sequencer `seq.c`/`song.c`, UI `ui*.c`/`pages.c`, project `project.c`, editor `editor*.c` |
| `firmware/src/wz_*.c` | WZ layer: pairing, panel, phones, projects, sounds, mixer, overview, resume |
| `firmware/src/bt_*.c`, `fmlink.c` | FM-Link sessions, split, handover, live, replica, arp over the link |
| `firmware/src/wifi/` | Wi-Fi link (`wz_link.c`, `wz_wifi*.c`, `wz_sas.c`, `wz_link_diag.c` = WZ_LINK_DIAG only) |
| `firmware/src/ble/` | BLE/Classic radio glue, `headphone_audio.[ch]`, `headphone_radio.[ch]` (HP_BT_TX_LEVEL, HP_EXTRA_START) |
| `firmware/hal/`, `firmware/loader/` | FROZEN. Hardware layer and the update loader |
| `firmware/src/{ota,usb,usb_app,libc,main,storage}.c`, `crt0.S`, `app.ld` | FROZEN or partly frozen (see Rules) |
| `firmware/third_party/` | Vendor Wi-Fi/radio pieces |
| `tools/build.py`, `build_headphone.py` | Build drivers (gates: RAM, pool, loader pin); `build_headphone.py` reads the `WZ_*` env flags |
| `tools/wz_regions.py`, `wz_space.py`, `wz_layout.py` | Flash/RAM/pool report of a finished build |
| `tools/check_*.py`, `frozen_base.txt`, `rom_guard.py` | Gates; `frozen_base.txt` pins the frozen-base tag and the loader SHA |
| `tools/fm1_install.py`, `fm1_ident.py`, `fm1pkg_make.py` | Install over USB-MIDI, unit identity, package maker |
| `tools/fm1_remote.py`, `linkdiag.py` | Remote panel and raw-link diagnostics (WZ_LINK_DIAG builds only) |
| `tools/hwtest/` | Unattended two-unit hardware suite (on `hwtest-handsoff`; not yet on `ident`), docs in `docs/HWTEST.md` there |
| `tests/` | Host tests: `run_tests.sh` (drum/base), `tests/wifi/*.py` + `wz_*` (Wi-Fi edition), `fakebus.py` |
| `web/` | Installer, web editor (`web/editor/`), simulator, Firmware Room; `web/test_web.mjs` |
| `docs/` | Manual, specs/plans, WZ-* plans, research (index below) |
| `experiments/`, `assets/` | Radio experiments; fonts, logo, CC0 samples |
| `.github/workflows/` | `wz-host.yml`, `wz-llvm.yml`, `wz-cloud-handoff.yml` |
| `build/` | Output, untracked. Each worktree has its own; `build/wz-deps` holds toolchains (`WZ_DEPS`) |

## 3. Doc index (open only what the task needs)

| Doc | Answers | Sections that matter |
| --- | --- | --- |
| `docs/WZ-STAGE-0.md` (78 lines) | How inputs are locked, comparison, build/test automation, vendor reduction | 1, 4, 5 |
| `docs/WZ-STAGE-1.md` (153) | What 1.0 ships: one project on two units, audio, panel, measurement targets, Wi-Fi OTA | One project on two instruments; Measurement targets |
| `docs/WZ-ROADMAP.md` (101), `WZ-PROGRESS.md` (90) | Stage order and delivery checklist | Stage 1 |
| `docs/WZ-PANEL-FLOWS.md` (205) | Panel design: HOME, headphone pairing, session, project/sound browser | The flow you touch |
| `docs/WZ-CANDIDATE.md` (44) | Player-facing RC1 guide | Set up a pair |
| `docs/PROJECT_STATUS.md` (50) | Historical snapshot of 2026-12-07; numbers are old | Build and verification (stale) |
| `docs/PERFORMANCE.md` (103) | Measured FM-1 CPU baseline, BENCH use | 1, 3 |
| `docs/VERSIONING.md` | Version numbering, release steps | whole (short) |
| `docs/ble/FIT.md` (251) | RAM/flash/pool accounting, the gates, pool-reserve decision 2026-12-08 | RAM; Checks; Pool reserve |
| `docs/superpowers/specs/2026-10-06-frozen-baseline-stage2-design.md` | The frozen-file mechanism and baseline tags | 1, 2 |
| `docs/superpowers/specs/2026-12-09-arp-steps-design.md` | Newest spec (ARP STEPS/CHORD/DEST); specs follow `docs/superpowers/specs/<date>-<topic>-design.md` | all (54 lines) |
| `docs/superpowers/plans/` | Task plans per feature (same date-topic naming as specs) | Open the one matching your feature |
| `docs/manual/01..19-*.md` | User manual; `03-panel`, `04-sequencer`, `12-bluetooth`, `16-install` are the usual ones | Edit when behaviour visible to players changes |
| `docs/experiments/*.md` | One page per radio/link experiment (`raw-link`, `llvm`, `remote-panel`, `headphone-queues`) | The page for your subsystem |
| `docs/research/README.md` (117) | Synthesis-only redesign brief (future, Stage 2) | Current design brief |
| `docs/RECOVERY.md`, `DEVICE_INSTALL.md` | Boot-mode recovery; install steps (coordinator use) | Not for agents |
| `BUILDING.md` (155), `WANDERZIRKUS.md` (284) | Build prerequisites and the LLVM release build; user guide to Wi-Fi sessions | BUILDING: Wanderzirkus release build; Tests |
| `docs/HWTEST.md` | Hardware suite usage, limits, per-test cost (branch `hwtest-handsoff`) | Whole |

## 4. Rules

| Rule | Detail |
| --- | --- |
| Frozen files | `firmware/hal/`, `firmware/loader/`, `ota.c`, `usb.c` (loader), `usb_app.c`, `crt0.S`, `app.ld` byte for byte; `storage.c` except `ST_MAGIC` and the user-approved object enum/map lines; `main.c` except `felucca_init()` and boot titles; boot-guard tail of `core.h`. Check: `python3 tools/check_untouched.py` (also `check_usb_fork.py`, `check_loader.py`, `check_update_path.py`). Moving `tools/frozen_base.txt` (now `frozen-base-11`) or the loader pin is the owner's decision. |
| RAM under the BLE gate | `.data+.bss` must stay <= 94160 B (`BLE_RAM_MAX`, `tools/build.py`). Now 93992 B: **168 B left**. Static RAM total 4312 B spare of 98304, RAM code 20 B spare, no-init 8 B spare. Any new global needs a matching cut. |
| Pool | 344064 B region, 1376 B spare on the `ident` build; `POOL_RESERVE` default 2048 B (`WZ_POOL_RESERVE`, lowered only for diag builds). Check the build's `pool headroom` note. |
| Flash | App flash 576620 of 581564 B: **4944 B spare** (ident). `arp-steps` f91cfaf: 5200 B. Get yours: `python3 tools/wz_regions.py build/headphone-session-wz1.0-rc1-llvm`. |
| Release package | `make wifi` (LLVM 23.1.6-2): defaults only. `WZ_HP_TXPWR` unset (HP_BT_TX_LEVEL 8, valid 0..11), `WZ_POOL_RESERVE` 2048, `WZ_LINK_DIAG` unset, `WZ_HP_EXTRA` 0 (extra startup packets), toolchain LLVM. |
| Diag package | Same tree plus `WZ_LINK_DIAG=1` (remote panel + link diagnostics; what hwtest needs), optionally `WZ_POOL_RESERVE=<lower>`, `WZ_HP_TXPWR=<n>`, `WZ_HP_EXTRA=<n>`. Name packages `WZ-<ver>-<branch>-<sha>[-diag].fwsc`. Exact flags per old package were not recorded: ask the coordinator. |
| Version string | INFO/ABOUT: `1.4.0-pre-WZ1.0-RC1` (`WZ_FW_VERSION` overrides). `tools/version.py check build` ties app and installer to `VERSION.txt`. |
| Git | Push only to `wip/<name>`, never `main`. Author `sporqist <22202402+sporqist@users.noreply.github.com>`. Trailers on every commit: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_0145hA1iA3rqx3faDWRa5bHD`. |
| Text | Never mention licensing motives in repo text (code, docs, commits). Say "WZ Hortator", never "two-player". The button is **SEL**. |
| Worktrees | Main clone `/tmp/fm1-remote` (WSL Debian), worktrees `/tmp/fm1-*`. The Windows clone `C:\Users\maroa\fm1-wz` is stale. Never touch another agent's worktree. |

## 5. Build and test

Run inside WSL: `wsl -d Debian -- bash -lc 'cd /tmp/fm1-<wt> && ...'`. Prefix `WZ_DEPS=/tmp/fm1-remote/build/wz-deps`
(or your tree's `build/wz-deps`) when the tree has no deps of its own. Timings were not measured for this brief; time a
command once, then run long ones in the background and read the tail.

| Goal | Command (quiet form) |
| --- | --- |
| Host Wi-Fi regressions | `WZ_DEPS=... make -s wifi-test 2>&1 \| grep -E "FAIL\|Error\|Traceback\|passed\|PASS" \| tail -20` |
| Quick host set | `make -s check 2>&1 \| tail -15` (audio, sessions, headphones, replica, split) |
| Dry check of a target | `make -n wifi` (prints the steps, builds nothing) |
| Release build | `make wifi 2>&1 \| tail -25`, then `tools/wz_regions.py` for budgets |
| Diag build | `WZ_LINK_DIAG=1 make wifi` (add `WZ_POOL_RESERVE`, `WZ_HP_TXPWR`, `WZ_HP_EXTRA` as needed) |
| Vendor fallback | `make wifi-vendor` (needs the JieLi toolchain) |
| Base/drum suite | `DRUM_PACKAGE=1 ./build.sh && tests/run_tests.sh 2>&1 \| grep -E "^FAILED\|ALL HOST\|HOST TESTS FAILED\|SKIPPED"` |
| Gates only | `python3 tools/check_untouched.py`; `python3 tools/check_loader.py build` |
| Package | `tools/build.py --toolchain llvm` (via `make wifi`) writes `build/headphone-session-wz1.0-rc1-llvm/Wanderzirkus-FM1-WZ1.0-RC1.fwsc` and `build-report.json` (check `source_dirty`); copy to `C:\Users\maroa\fm1-backups\packages` with the naming above, plus a `.sha256` |

`tests/run_tests.sh` known failures, unrelated to your change (do not fix, do not report as new):

| Failure | Cause |
| --- | --- |
| `bt_fml_test.c` does not compile | pre-existing |
| frozen-base-11 tag guard in `check_untouched.py` | local tag missing or moved vs the pin in `frozen_base.txt` |
| `web/editor/test_page.mjs` | web editor page test, environment |
| `tools/check_default_build.sh` | needs the JieLi toolchain |

Hardware suite (coordinator only, branch `hwtest-handsoff`, `docs/HWTEST.md`):

| Command | Purpose |
| --- | --- |
| `python3 tools/hwtest/run.py <cmd> --dry-run` | Print the plan, open no port (agents may do this) |
| `run.py discover` / `preflight` | Which port is which unit; firmware, silence guard, slot C check (~1 min) |
| `run.py pair\|transport\|fullctl\|arp\|sync\|soak\|phones\|overnight` | Tests; `sync` ~4 min; `soak --minutes 15` |
| `run.py seed-c --scratch-slot X --from A` | Copy project from slot A into an EMPTY scratch slot X, never overwrites |
| `--units-free` | Owner says units are free; overrides SESSION/PANEL, never PLAYING/HEADSET. Ask, do not guess |
| `python3 tools/fm1_ident.py [--json]` | List units: product, flash id, serial, role |
| `python3 tools/fm1_install.py PKG.fwsc --unit A\|B [--yes]` | Install to one unit (`--info` reads only); exit codes in `--help` |

## 6. Token discipline

- Read this brief, then only the sections and files the task names. Do not read `docs/DEVICE_INSTALL.md` (1223 lines).
- `grep -n` and `sed -n 'a,bp'` ranges, never whole large files (`ui.c`, `felucca.c`, `project.c`).
- Filter test and build output to failures and the summary line (see the quiet forms above).
- Never wait on your own background jobs: finish, report once.
- Reports: a few lines, with paths, commit sha and numbers; no logs pasted.

## 7. Hardware

- Agents never touch the units: no USB, no MIDI ports, no installs, no `run.py` beyond `--dry-run`. The coordinator does.
- The owner's slots on unit A: **B, C, D are theirs; A is scratch**. Never overwrite theirs.
- No sound at night: digital only (`AUDIO OUTPUT = DIGITAL ONLY`). Never lower the owner's volume.
- Do not run anything while the owner plays; the hands-off gate refuses, and so should you.

## 8. Outside the repo

| What | Where |
| --- | --- |
| Packages (`.fwsc`, `.sha256`, `.wz.bin`) | `C:\Users\maroa\fm1-backups\packages` |
| Project backups (slot dumps) | `C:\Users\maroa\fm1-backups\projects` |
| Other backups | `C:\Users\maroa\fm1-backups\{diag,hwlogs,renders,rom,stock}`, unit flash dumps `unit-*.bin` |
| Remote | `origin` = github.com/sporqist/fm1-wz; push `wip/<branch>` only |

Branches (2026-12-09, `git log -1`; verify before relying):

| Branch | Tip | What |
| --- | --- | --- |
| `ident` | 754a252 | Unit identity by handshake (serial 16..21, JEDEC 24..26), version 1.4.0-pre; base of this brief |
| `arp-steps` | f91cfaf | ARP STEPS/CHORD/DEST feature, spec `2026-12-09-arp-steps-design.md` |
| `hwtest-handsoff` | 824d7a4 | tools/hwtest suite, hands-off gate, pairing via fm1_ident |
| `origin/main` | 8fc8802 | Integration of 1.4 (= local `integrate-1.4`); updated only by the owner |
| `agent-brief` | this | This brief, AGENTS.md, CLAUDE.md |
