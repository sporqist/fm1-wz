"""A session beside a unit's headphone radio paging its remembered headset (switched off).

Hardware, 2026-12-09, hpfix4 (WZ-1.4.0-pre-hpfix4-719598b-diag): in the pair test a page of about 8 s to the headset
overlapped the key exchange in 3 of 6 pairings. The keys went through as the page ended (4.0 s, 7.7 s against the
8 s limit) or not at all: run 6, the guest paging at PICK THE HOST, TIMED OUT on both units. In the 15-minute linked
soak each page (every 40 s on each unit) was a burst of failed frames, and every one of the guest's 25 stops fell in
one. The automatic retry now holds its pages while the session pairs, is linked or relinks.

Real panels (tests/wifi/panel.c), the real Wi-Fi link and guided pairing (tests/wifi/endpoint.c) and, per unit, the
real headphone radio's automatic retry (tests/wifi/hp_endpoint.c, firmware/src/ble/headphone_radio.c). The page
holds the one 2.4 GHz radio: while a unit pages, only one frame in sixteen reaches it or leaves it (a model: on the
hardware the paging unit's frames got through now and then, and the exchange needed the page to end).
"""
import ctypes as C
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "wifi"))
sys.path.insert(0, str(ROOT / "tools"))
import ble_libs  # noqa: E402
import guided  # noqa: E402
from guided import CHECK, LINK, LUNA, ORBIT, OK, WA_HOST, WA_JOIN, WZ_CODE  # noqa: E402

PAGE_MS = 8000     # the hardware's pages to the absent headset: about 8 s, then a page timeout
PASS = 16          # while paging, one frame in PASS gets through either way
SETUP = C.CFUNCTYPE(C.c_int)


class PagedAir(guided.Air):
    def __init__(self):
        super().__init__()
        self.paging = set()
        self.count = {}

    def passes(self, radio):
        self.count[radio] = self.count.get(radio, 0) + 1
        return self.count[radio] % PASS == 0

    def send(self, sender, frame):
        if sender in self.mute or (sender in self.paging and not self.passes(sender)):
            return
        if self.tamper:
            frame = self.tamper(sender, frame)
        for cell in self.cells:
            if sender in cell:
                for radio in cell:
                    if radio is sender or radio in self.mute:
                        continue
                    if radio in self.paging and not self.passes(radio):
                        continue
                    radio.frames.append(frame)


class Phones:
    """A unit's headphone radio, ticked after its Wi-Fi side in each main-loop pass."""

    def __init__(self, path, radio, now):
        self.lib = C.CDLL(str(path))
        self.lib.hp_endpoint_label.restype = C.c_char_p
        # The fix's signal from the unit's Wi-Fi side, if the firmware has one.
        busy = getattr(radio.lib, "wz_wifi_busy", None)
        self.busy = SETUP(lambda: busy()) if busy else SETUP(lambda: 0)
        self.lib.hp_endpoint_init(self.busy, PAGE_MS, now)

    def paging(self):
        return self.lib.hp_endpoint_paging()

    def pages(self):
        return self.lib.hp_endpoint_pages()

    def label(self):
        return self.lib.hp_endpoint_label().decode()


class World(guided.World):
    def __init__(self, folder, panel_lib, radio_lib, phones_lib):
        super().__init__(folder, panel_lib, radio_lib)
        self.air = PagedAir()
        self.phones_lib = phones_lib
        self.phones = {}

    def headphones(self, unit):
        path = self.folder / f"phones{len(self.phones)}.so"
        shutil.copyfile(self.phones_lib, path)
        self.phones[unit.r] = Phones(path, unit.r, self.now)
        return self.phones[unit.r]

    def tick(self, n=1):
        for _ in range(n):
            super().tick()
            for radio, phones in self.phones.items():
                phones.lib.hp_endpoint_tick(self.now)
                (self.air.paging.add if phones.paging() else self.air.paging.discard)(radio)


def choose(unit, action):
    unit.p.device_open_session()
    assert unit.p.device_session_choose(action)
    assert unit.p.device_route() == WZ_CODE and unit.p.device_guided() == 1


def keys(world, h, g, what):
    """From the pick to the comparison on both panels; the guest's failure, if any, ends it."""
    start = world.now
    for _ in range(12000 // 10):
        if h.r.view().state == CHECK and g.r.view().state == CHECK:
            return world.now - start
        assert not g.p.device_guide_fail(), (f"{what}: {g.text(0)} / {g.text(1)} {world.now - start} ms after the "
                                             "pick (hardware run 6: TIMED OUT at 7.95 s)")
        world.tick()
    raise AssertionError(f"{what}: no comparison {world.now - start} ms after the pick")


def approve(world, h, g):
    g.press(OK)
    h.press(OK)
    world.until("session link", lambda: h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready(), 15000)


def guest_paging(world):
    """Run 6: the last session left (host first, as the pair test does; both keep its bond), then a new pairing
    with the guest paging when it picks the host."""
    h, g = guided.happy(world)
    world.until("FM-Link up", lambda: h.p.device_session_debug() >> 10 & 1 and g.p.device_session_debug() >> 10 & 1,
                5000)
    bond = h.bond()
    h.p.device_leave()
    world.until("guest offline", lambda: not g.r.lib.wz_wifi_ready(), 8000)
    g.p.device_leave()
    world.tick(50)
    assert h.bond() == g.bond() == bond and not h.r.lib.wz_wifi_ready() and not g.r.lib.wz_wifi_ready()
    choose(h, WA_HOST)
    choose(g, WA_JOIN)
    world.until("host listed", lambda: g.text(2) == "LUNA")
    phones = world.headphones(g)
    world.until("guest paging", phones.paging, 3000)
    world.tick(30)
    assert g.text(1) == "PICK THE HOST" and phones.label() == "CONNECTING"
    # Nothing relinks to the last partner: the radio runs the public pairing link only, no bonded hello.
    assert g.r.lib.endpoint_pairing() and not g.r.lib.wz_wifi_ready()
    pages = phones.pages()
    g.press(OK)
    assert g.r.view().state == LINK
    took = keys(world, h, g, "guest paging")
    assert phones.pages() == pages and not phones.paging(), "no page of the guest's during the setup"
    approve(world, h, g)
    world.tick(6000)  # a minute linked: no page of the retry's, and the link holds
    assert phones.pages() == pages and h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready()
    g.p.device_leave()
    world.until("retry once the session is left", lambda: phones.pages() == pages + 1, 2000)
    print(f"ok  Last session left, then the guest paging its headset at the pick: the page is cancelled, keys in "
          f"{took} ms, linked a minute without a page, the retry pages once the guest leaves")


def host_paging(world):
    """Runs 1 and 3: the host paging when the guest picks it (the keys waited for the page's end: 4.0 s, 7.7 s)."""
    h, g = world.unit(LUNA), world.unit(ORBIT)
    world.cell(h.r, g.r)
    choose(h, WA_HOST)
    choose(g, WA_JOIN)
    world.until("host listed", lambda: g.text(2) == "LUNA")
    phones = world.headphones(h)
    world.until("host paging", phones.paging, 3000)
    world.until("host still listed", lambda: g.text(2) == "LUNA", 3000)
    pages = phones.pages()
    g.press(OK)
    assert g.r.view().state == LINK
    took = keys(world, h, g, "host paging")
    assert phones.pages() == pages and not phones.paging()
    approve(world, h, g)
    world.tick(6000)  # a minute linked: no page of the retry's, and the link holds
    assert phones.pages() == pages and h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready()
    h.p.device_leave()
    world.until("retry once the session is left", lambda: phones.pages() == pages + 1, 2000)
    print(f"ok  Host paging its headset when picked: cancelled once the guest is heard, keys in {took} ms, linked a "
          f"minute without a page, the retry pages once the host leaves")


def build(folder):
    panel, radio = guided.build(folder)
    phones = folder / "phones.so"
    sdk = ble_libs.SDK / "include_lib"
    includes = [sdk / d for d in ("", "system/generic", "system", "driver/cpu/wl82", "driver", "btstack", "utils")]
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-g", "-shared", "-fPIC", "-D__GCC_PI32V2__",
                    "-DCONFIG_CPU_WL82", *("-I" + str(d) for d in includes), "tests/wifi/hp_endpoint.c",
                    "-o", phones], cwd=ROOT, check=True)
    return panel, radio, phones


def main():
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        libs = build(folder)
        for i, scenario in enumerate((guest_paging, host_paging)):
            world = World(folder / str(i), *libs)
            world.folder.mkdir()
            scenario(world)
    print("Session beside headset pages: guest and host paging at the pick both link; no page while linked")


if __name__ == "__main__":
    main()
