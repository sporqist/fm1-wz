#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Render every page of the Wi-Fi edition's panel on the host (tests/wifi/panel.c) as PNGs: python3 tools/wz_lists_shots.py DIR."""
import ctypes as C
import os
from pathlib import Path
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tests" / "wifi"))
import guided  # noqa: E402
import session_pair  # noqa: E402
from PIL import Image  # noqa: E402

MI = dict(SESSION=0, HEADPHONES=1, OUTPUT=2, MIXER=3, CONTROLS=4, DISPLAY=5, PROJECTS=9)
(ROOT_, SESSION, OUTPUT, PHONES, OVERVIEW, CODE, TIME, WARN, ALIGN, FORGET, LEAVE, RESUME, MIXER, CONTROLS,
 DISPLAY, PROJECTS) = range(16)
CHECK, WAIT, FAIL = 3, 4, 6


def main(out):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        panel, _ = guided.build(folder)
        d = session_pair.device(folder, panel, "shots")
        d.device_colour()

        def shot(name):
            d.device_screen(os.fsencode(folder / "s.ppm"))
            Image.open(folder / "s.ppm").save(out / (name + ".png"))
            d.device_screen(os.fsencode(folder / "s.ppm"))   # a second frame must not change it
            assert Image.open(folder / "s.ppm").tobytes() == Image.open(out / (name + ".png")).tobytes(), name

        d.device_shot_menu(0)
        shot("menu")
        d.device_shot_menu(7)
        shot("menu-row8")
        d.device_shot_btpage()
        shot("bt-page")
        d.device_shot_open(MI["SESSION"]); shot("session")
        d.device_shot_route(SESSION, 5); shot("session-row6")
        d.device_shot_route(TIME, 0); shot("timesync")
        d.device_shot_route(LEAVE, 1); shot("leave")
        d.device_shot_route(FORGET, 0); shot("forget")
        d.device_shot_open(MI["OUTPUT"]); shot("output")
        d.device_shot_route(WARN, 1); shot("output-warn")
        d.device_shot_route(ALIGN, 2); shot("align")
        d.device_shot_open(MI["DISPLAY"]); shot("display")
        d.device_shot_open(MI["CONTROLS"]); shot("controls")
        d.device_shot_route(RESUME, 0); shot("recovery")
        d.device_shot_guide(1, 0, 0, 0); shot("pair-host-waiting")
        d.device_shot_guide(1, 0, 0, 1); shot("pair-guest-pick")
        d.device_shot_guide(CHECK, 123456, 0, 1); shot("pair-check")
        d.device_shot_guide(WAIT, 123456, 0, 1); shot("pair-wait")
        d.device_shot_guide(FAIL, 0, 5, 1); shot("pair-fail")
        d.device_shot_open(MI["HEADPHONES"]); shot("phones-home")
        for name, page in (("prep", 1), ("find", 2), ("forget", 7), ("error", 8), ("help", 6)):
            d.device_shot_phones(page); shot("phones-" + name)
        d.device_shot_open(MI["MIXER"]); shot("mixer")
        d.device_shot_open(MI["PROJECTS"]); shot("projects")
    print(len(list(out.glob("*.png"))), "shots in", out)


if __name__ == "__main__":
    main(sys.argv[1])
