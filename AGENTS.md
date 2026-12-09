# Agent instructions: WZ Hortator (fm1-wz)

Read `docs/AGENT-BRIEF.md` first. It has the repo map, the doc index, build and test commands, and the budgets.

## Token discipline

- Read the brief, then only the sections and files the task names.
- Use `grep -n` and `sed -n 'a,bp'` ranges, not whole files.
- Filter test and build output to failures and the summary line.
- Never wait on your own background jobs: finish, report once.
- Keep reports short: paths, commit sha, numbers. No pasted logs.

## Hard rules

- **Frozen files** (`firmware/hal/`, `firmware/loader/`, `ota.c`, `usb.c`, `usb_app.c`, `crt0.S`, `app.ld`, most of `storage.c` and `main.c`): do not edit. Run `python3 tools/check_untouched.py` before committing firmware changes. Moving the baseline is the owner's decision.
- **RAM**: `.data+.bss` must stay under the BLE gate (94160 B, `tools/build.py`); about 168 B were left on 2026-12-09. Check `tools/wz_regions.py` after a build. Flash has about 4.9 KB spare.
- **Git**: push only to `wip/<name>`, never `main`. Author `sporqist <22202402+sporqist@users.noreply.github.com>`. End every commit message with:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`
  `Claude-Session: https://claude.ai/code/session_0145hA1iA3rqx3faDWRa5bHD`
- Never mention licensing motives in repo text (code, docs, commit messages).
- Naming: "WZ Hortator", never "two-player". The button is **SEL**.
- **Hardware**: agents never touch the units (no USB, no MIDI ports, no installs, no hwtest beyond `--dry-run`). The coordinator does. No sound at night; never lower the owner's volume.
- The repo lives in WSL Debian (`/tmp/fm1-remote` and worktrees `/tmp/fm1-*`). `C:\Users\maroa\fm1-wz` is stale. Do not touch other agents' worktrees.
