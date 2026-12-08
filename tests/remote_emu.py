#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The remote panel (command 0x13, tools/fm1_remote.py) against a WZ_LINK_DIAG=1 package in the pinned fm1-emu.

Open loop: the emulator's FM1_USB_SEND plays a script of commands at fixed times and prints every answer, so each step
leaves a long enough pause for the page to draw. Replies are decoded with fm1_remote.Screen. Checks that injected keys
and knob turns drive the real pages and that the text read back names them: MENU (HOME held), SELECT turns, OK,
BACK, on the Wi-Fi panel's MENU, SESSION and HEADPHONES pages.

  python tests/remote_emu.py PACKAGE [--exe fm1-live]"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_remote as R  # noqa: E402
import linkdiag  # noqa: E402

EXE = ROOT / "build/emu0/fm1-emu/target/release/fm1-live"


def cmd(*body):
    return linkdiag.frame(R.CMD, bytes(body))


def script():
    """(ms, label, frame): what to send when, and what the screen after it must show"""
    t, steps = 2600, []

    def at(dt, label, frame):
        nonlocal t
        t += dt
        steps.append((t, label, frame))

    at(0, "arm", cmd(0))                                        # the first command redraws the page
    at(500, "home screen", cmd(0))
    at(500, "HOME held", cmd(3, 6, 900 & 0xFF, 900 >> 8))      # opens the MENU after 0.7 s
    at(2200, "menu", cmd(0))
    at(300, "SELECT +1", cmd(4, 0, 1))
    at(900, "menu row 1", cmd(0))
    at(300, "SELECT -1", cmd(4, 0, 0xFF))
    at(900, "menu row 0", cmd(0))
    at(300, "SELECT +1 again", cmd(4, 0, 1))
    at(900, "HEADPHONES selected", cmd(0))
    at(300, "OK", cmd(3, 13, 150 & 0xFF, 0))
    at(1500, "headphones page", cmd(0))
    at(300, "BACK", cmd(3, 12, 150 & 0xFF, 0))
    at(1500, "menu again", cmd(0))
    at(300, "SELECT -1", cmd(4, 0, 0xFF))
    at(900, "SESSION selected", cmd(0))
    at(300, "OK", cmd(3, 13, 150 & 0xFF, 0))
    at(1500, "session page", cmd(0))
    at(300, "SELECT +3", cmd(4, 0, 3))
    at(1200, "session row 3", cmd(0))
    at(300, "BACK", cmd(3, 12, 150 & 0xFF, 0))
    at(1500, "menu once more", cmd(0))
    at(300, "SESSION again", cmd(3, 13, 150 & 0xFF, 0))
    at(1800, "session page 2", cmd(0))
    at(300, "HOST", cmd(3, 13, 150 & 0xFF, 0))
    at(500, "host page 0.5 s", cmd(0))
    at(1000, "host page 1.5 s", cmd(0))
    at(1500, "host page", cmd(0))
    at(300, "JOIN row", cmd(4, 0, 1))
    at(1200, "join selected", cmd(0))
    at(300, "JOIN", cmd(3, 13, 150 & 0xFF, 0))
    at(500, "join page 0.5 s", cmd(0))
    at(1500, "join page", cmd(0))
    at(300, "bad id", cmd(3, 99))
    at(500, "bad knob", cmd(4, 9, 1))
    return steps


def run(package, exe):
    steps = script()
    send = ";".join(f"{ms}:{fr.hex()}" for ms, _, fr in steps)
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FM1_")}
    env["FM1_USB_SEND"] = send
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / "work").mkdir()
        res = subprocess.run([str(exe), "--fwsc", str(package), "--mhz", "240", "--shot", str(steps[-1][0] + 1500),
                              "--lcd-only", "--usb"], env=env, cwd=tmp, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=900)
    if res.returncode:
        print(res.stdout.decode(errors="replace")[-1500:])
    answers = []
    for line in res.stdout.decode(errors="replace").splitlines():
        if "usb in:" in line:
            body = R.reply_body(bytes.fromhex(line.partition("usb in:")[2].strip().replace(" ", "")), R.CMD)
            if body is not None:
                answers.append(R.Screen(body.decode("ascii", "replace")))
    return steps, answers


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("package", type=Path)
    ap.add_argument("--exe", type=Path, default=EXE)
    a = ap.parse_args()
    steps, answers = run(a.package.resolve(), a.exe)
    print(f"{len(steps)} commands sent, {len(answers)} answers")
    by = {}
    for (ms, label, _), s in zip(steps, answers):
        print(f"--- {ms} ms {label}: ack={s.get('ack')} t={s.get('t')} fresh={s.fresh}")
        print("    " + s.brief().replace("\n", "\n    "))
        by[label] = s
    bad = []

    def check(cond, what):
        print(("ok   " if cond else "FAIL ") + what)
        if not cond:
            bad.append(what)

    check(len(answers) == len(steps), "every command was answered")
    if len(answers) != len(steps):
        return 1
    check(by["home screen"].menu == 0, "the main screen shows before the menu")
    check(by["menu"].menu == 1 and by["menu"].kind == "MENU" and by["menu"].find("SESSION") is not None,
          "HOME held 900 ms opened the MENU, and its rows are named")
    check(by["menu"].sel == by["menu"].find("SESSION"), "the cursor starts on SESSION")
    check(by["menu row 1"].sel == 1 and by["menu row 1"].selected()["label"] == "HEADPHONES", "SELECT +1 moved to HEADPHONES")
    check(by["menu row 0"].selected()["label"] == "SESSION", "SELECT -1 moved back to SESSION")
    check(by["headphones page"].route_name == "PHONES" and by["headphones page"].fresh,
          "OK on HEADPHONES opened the headphones page: " + by["headphones page"].title)
    check(by["menu again"].menu == 1, "BACK returned to the MENU")
    check(by["session page"].route_name == "SESSION" and by["session page"].find("HOST") is not None
          and by["session page"].find("JOIN") is not None, "OK on SESSION opened it, HOST and JOIN are listed")
    check(by["session row 3"].sel == by["session page"].sel + 3 or by["session row 3"].n < 4, "SELECT +3 moved three rows")
    # this emulator image has no radio and no saved project (ws_file_active / bt_session_busy): HOST and JOIN answer
    # with their refusal (btp.msg, shown as the page's status) instead of opening the pairing page, and the readback names it
    for k, title in (("host page 0.5 s", "HOST A PROJECT"), ("join page 0.5 s", "JOIN A PROJECT")):
        x = by[k]
        opened = x.route_name == "CODE" and x.title == title
        refused = x.route_name == "SESSION" and x.status in ("STOP AND FINISH EDIT", "RESTART TO RETRY")
        check(opened or refused, f"{k}: {x.title} / {x.status} ({'opened' if opened else 'refusal read back'})")
    check(by["bad id"].get("ack") == "badid" and by["bad knob"].get("ack") == "badid", "bad ids are refused")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
