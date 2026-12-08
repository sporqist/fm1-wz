"""Guided session pairing on simulated FM-1s: real panels, the real Wi-Fi radio code and a shared simulated air.

Each unit is a complete panel image (tests/wifi/panel.c) wired to its own radio endpoint
(tests/wifi/endpoint.c, which includes firmware/src/wifi/wz_wifi.c and wz_sas.c). Nobody types a code.
P-192, SHA-256 and HMAC come from sas_crypto.py in place of the vendor objects linked on the target.
"""
import ctypes as C
from collections import deque
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tests" / "wifi"))
import sas_crypto  # noqa: E402
import session_pair  # noqa: E402
from session_pair import SELECT, OK, BACK, HOME, PLAY  # noqa: E402

TX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_uint)
RX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint)
MSG = C.CFUNCTYPE(None, C.c_void_p, C.c_uint)
WA_HOST, WA_JOIN, WA_TIME, WA_RETRY = range(4)
WZ_SESSION, WZ_CODE = 1, 5
OFF, SEARCH, LINK, CHECK, WAIT, DONE, FAIL = range(7)
LOST, DECLINED, CANCELLED, MISMATCH, TIMEOUT, UNCONFIRMED = range(1, 7)
LUNA, ORBIT, NOVA, ECHO = 1, 2, 3, 4
NAMES = {LUNA: "LUNA", ORBIT: "ORBIT", NOVA: "NOVA", ECHO: "ECHO"}
SAS_OPS = ("wz_sas_open", "wz_sas_close", "wz_sas_hosts", "wz_sas_pick", "wz_sas_decide", "wz_sas_view",
           "wz_sas_bond")


class View(C.Structure):
    _fields_ = [("state", C.c_uint8), ("reason", C.c_uint8), ("local", C.c_uint8), ("code", C.c_uint32),
                ("name", C.c_char * 17)]


class Air:
    """Frames reach every other radio in the sender's cell. Radios filter addresses themselves."""

    def __init__(self):
        self.cells = []
        self.mute = set()
        self.tamper = None

    def send(self, sender, frame):
        if sender in self.mute:
            return
        if self.tamper:
            frame = self.tamper(sender, frame)
        for cell in self.cells:
            if sender in cell:
                for radio in cell:
                    if radio is not sender and radio not in self.mute:
                        radio.frames.append(frame)


class Radio:
    def __init__(self, path, ident, air):
        self.lib = C.CDLL(str(path))
        self.air = air
        self.frames = deque()
        self.unit = None
        self.callbacks = TX(self.tx), RX(self.rx), MSG(self.message)
        self.lib.endpoint_init(ident, *self.callbacks)
        self.crypto = sas_crypto.Crypto()
        self.crypto.install(self.lib)
        self.lib.wz_sas_open.argtypes = [C.c_char_p]
        self.lib.endpoint_code.argtypes = [C.c_void_p]

    def tx(self, p, n, slot, ack):
        self.air.send(self, C.string_at(p, n))
        return 0

    def rx(self, p, capacity):
        if not self.frames:
            return 0
        frame = self.frames.popleft()
        header = bytearray(20)
        header[6:8] = len(frame).to_bytes(2, "little")
        assert len(frame) + 16 <= capacity
        C.memmove(p, bytes(header) + frame, len(frame) + 20)
        return len(frame) + 16

    def message(self, p, n):
        if self.unit:
            self.unit.p.device_rx(C.string_at(p, n), n)

    def view(self):
        v = View()
        self.lib.wz_sas_view(C.byref(v))
        return v


class Unit:
    """A panel image driving its radio, as ble.c and bt_service do on the target."""

    def __init__(self, folder, panel_lib, radio, name, nickname, saved=None):
        self.p = session_pair.device(folder, panel_lib, name, saved=saved)
        self.p.device_guide_text.restype = C.c_char_p
        self.p.device_link(0)
        self.p.device_nickname(nickname)
        self.p.panel_restore()  # Radio on as BLUETOOTH ON leaves it, with any saved partner.
        self.r = radio
        radio.unit = self
        self.ops = (C.c_void_p * 7)(*[C.cast(getattr(radio.lib, f), C.c_void_p) for f in SAS_OPS])
        self.p.device_sas_radio(self.ops)
        radio.lib.endpoint_paired(C.cast(self.p.core_wifi_paired, C.c_void_p))
        self.linked = 0
        self.autodraw = True
        self.name = NAMES[nickname]
        self.code = C.create_string_buffer(8)

    def text(self, which):
        return self.p.device_guide_text(which).decode()

    def tick(self, now, draw):
        self.r.lib.endpoint_code(self.code if self.p.core_wifi_code(self.code) else None)
        self.r.lib.endpoint_tick(now, self.p.device_radio_want(), self.p.device_radio_claim())
        self.p.device_link_role(self.r.lib.wz_wifi_link_role())
        ready = self.r.lib.wz_wifi_ready()
        if ready != self.linked:
            self.p.device_link(ready)
            self.linked = ready
        self.p.device_tick(10)
        self.p.device_service()
        packet = session_pair.PACKET()
        n = self.p.device_take(packet)
        if n > 20:
            self.r.lib.wz_wifi_file_send(packet, C.byref(packet, 8), n - 8)
        elif n:
            self.r.lib.wz_wifi_send(packet, n)
        if draw:
            self.p.device_draw()

    def press(self, button):
        self.p.device_draw()  # The player acts on what the last frame showed.
        self.p.device_button(button)

    def bond(self):
        out = C.create_string_buffer(8)
        return out.raw if self.p.device_session_bond(out) else None


class World:
    def __init__(self, folder, panel_lib, radio_lib):
        self.folder, self.panel_lib, self.radio_lib = folder, panel_lib, radio_lib
        self.air = Air()
        self.units, self.bare = [], []
        self.now = 0
        self.ids = 0

    def radio(self):
        self.ids += 1
        path = self.folder / f"radio{self.ids}.so"
        shutil.copyfile(self.radio_lib, path)
        return Radio(path, self.ids, self.air)

    def unit(self, nickname, saved=None):
        unit = Unit(self.folder, self.panel_lib, self.radio(), f"panel{self.ids}", nickname, saved)
        self.units.append(unit)
        return unit

    def attacker(self, host):
        radio = self.radio()
        radio.host = host
        self.bare.append(radio)
        return radio

    def cell(self, *radios):
        self.air.cells.append(set(radios))

    def tick(self, n=1):
        for _ in range(n):
            self.now += 10
            for unit in self.units:
                unit.tick(self.now, unit.autodraw and self.now % 50 == 0)
            for radio in self.bare:
                radio.lib.endpoint_tick(self.now, 1, radio.host)

    def until(self, what, test, limit_ms=15000):
        for _ in range(limit_ms // 10):
            if test():
                return
            self.tick()
        raise AssertionError(f"{what} not reached by {self.now} ms")


def start(world, host_nick=LUNA, guest_nick=ORBIT, time_sync=False):
    h, g = world.unit(host_nick), world.unit(guest_nick)
    world.cell(h.r, g.r)
    for unit, action in ((h, WA_HOST), (g, WA_JOIN)):
        unit.p.device_open_session()
        if time_sync:
            assert unit.p.device_session_choose(WA_TIME)
            unit.p.device_turn(SELECT, action)
            unit.press(OK)
        else:
            assert unit.p.device_session_choose(action)
        assert unit.p.device_route() == WZ_CODE and unit.p.device_guided() == 1
        assert not unit.p.core_wifi_code(unit.code), "no code reaches the radio while pairing"
    return h, g


def pick(world, g, name):
    world.until("discovery", lambda: g.text(2) == name)
    assert g.text(1) == "PICK THE HOST", (g.text(0), g.text(1), g.r.view().state, g.p.device_guide_fail())
    g.press(OK)
    assert g.r.view().state == LINK


def to_check(world, h, g, host_name="LUNA", guest_name="ORBIT"):
    pick(world, g, host_name)
    world.until("comparison", lambda: h.r.view().state == CHECK and g.r.view().state == CHECK)
    world.tick(5)
    assert h.text(0) == g.text(0) == "CHECK THE NUMBER"
    assert h.text(2) == guest_name and g.text(2) == host_name
    return h.text(3), g.text(3)


def assert_unbonded(*units):
    for unit in units:
        assert unit.bond() is None and unit.r.lib.wz_wifi_ready() == 0, (unit.name, unit.bond(), unit.r.lib.wz_wifi_ready())


def happy(world):
    h, g = start(world)
    hcode, gcode = to_check(world, h, g)
    assert hcode == gcode and len(hcode) == 7 and hcode[3] == " "
    assert h.text(4) == g.text(4) == "OCT+ SAME    OCT- NOT SAME"
    g.press(OK)
    world.tick(3)
    assert g.text(1) == "WAITING FOR PARTNER" and g.r.view().local
    assert h.r.view().state == CHECK and not h.r.view().local
    assert_unbonded(h, g)
    h.press(OK)
    world.until("session link", lambda: h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready())
    world.until("panels leave pairing", lambda: h.p.device_guided() == g.p.device_guided() == 0, 2000)
    assert h.bond() == g.bond() and h.bond() not in (None, bytes(8))
    world.tick(10)
    assert h.p.device_route() == WZ_SESSION
    assert h.r.crypto.ops == g.r.crypto.ops == 2  # One key pair and one DHKey per side.
    assert not h.r.lib.endpoint_pairing() and not g.r.lib.endpoint_pairing()
    payload = bytes(range(20))
    assert g.r.lib.wz_wifi_send(payload, 20)
    print(f"ok  Both approve {hcode}: shared bond saved after the session link came up; FM-Link payloads flow")
    return h, g


def remembered(world, h, g):
    bond = h.bond()
    ops = h.r.crypto.ops + g.r.crypto.ops
    world.air.mute = {h.r, g.r}
    world.until("outage", lambda: not h.r.lib.wz_wifi_ready() and not g.r.lib.wz_wifi_ready(), 6000)
    world.air.mute = set()
    world.until("reconnect", lambda: h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready(), 15000)
    assert h.p.device_guided() == g.p.device_guided() == 0 and h.bond() == g.bond() == bond
    assert h.r.crypto.ops + g.r.crypto.ops == ops
    # Cold boot both from flash with fresh radios. Auto-join uses the saved bond without a prompt.
    flashes = []
    for unit in (h, g):
        unit.p.panel_commit()
        flash = session_pair.FLASH()
        unit.p.device_flash(flash)
        flashes.append(flash)
    world.units.clear()
    world.air.cells.clear()
    h2, g2 = world.unit(LUNA, flashes[0]), world.unit(ORBIT, flashes[1])
    world.cell(h2.r, g2.r)
    world.until("cold rejoin", lambda: h2.r.lib.wz_wifi_ready() and g2.r.lib.wz_wifi_ready(), 15000)
    assert h2.p.device_guided() == g2.p.device_guided() == 0
    assert h2.r.crypto.ops == g2.r.crypto.ops == 0 and h2.bond() == g2.bond() == bond
    print("ok  Remembered partner rejoins after an outage and a cold boot without a prompt or key exchange")


def host_declines(world):
    h, g = start(world)
    to_check(world, h, g)
    g.press(OK)
    world.tick(3)
    h.press(BACK)
    world.until("guest told", lambda: g.p.device_guide_fail() == DECLINED, 2000)
    assert g.text(0) == "NOT PAIRED" and g.text(1) == "DECLINED" and g.text(4) == "OCT+ RETRY   OCT- BACK"
    world.until("host waits again", lambda: h.r.view().state == SEARCH, 2000)
    assert h.text(1) == "WAITING FOR A GUEST" and h.p.device_guided() == 1
    assert_unbonded(h, g)
    g.press(OK)  # Try again: back to the list, then pair properly.
    world.tick(2)
    assert g.p.device_guide_fail() == 0 and g.r.view().state == SEARCH
    to_check(world, h, g)
    g.press(OK)
    h.press(OK)
    world.until("link after retry", lambda: h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready())
    assert h.bond() == g.bond() is not None
    print("ok  Host declines: guest shows DECLINED, nothing saved; a second attempt pairs")


def guest_cancels(world):
    h, g = start(world)
    # Searching: Back leaves pairing entirely.
    world.until("list", lambda: g.text(2) == "LUNA")
    g.press(BACK)
    assert g.p.device_route() == WZ_SESSION and g.p.device_guided() == 0 and not g.r.lib.endpoint_pairing()
    assert g.p.device_session_choose(WA_JOIN)
    # Connecting: Back returns to the list and the host keeps waiting.
    pick(world, g, "LUNA")
    world.tick(2)
    g.press(BACK)
    assert g.r.view().state == SEARCH and g.p.device_route() == WZ_CODE
    world.until("host idle", lambda: h.r.view().state == SEARCH, 6000)
    # Comparing: Back tells the host, which keeps waiting.
    to_check(world, h, g)
    g.press(BACK)
    assert g.r.view().state == SEARCH
    world.until("host back to waiting", lambda: h.r.view().state == SEARCH, 2000)
    # Approved and waiting for the host: Back still cancels.
    to_check(world, h, g)
    g.press(OK)
    world.tick(2)
    assert g.r.view().state == WAIT
    g.press(BACK)
    world.until("host notified", lambda: h.r.view().state == SEARCH, 2000)
    h.press(OK)  # A late approval on the host does nothing.
    assert_unbonded(h, g)
    # The host cancels while waiting: back to the Session page.
    h.press(BACK)
    assert h.p.device_route() == WZ_SESSION and h.p.device_guided() == 0 and not h.r.lib.endpoint_pairing()
    print("ok  Guest cancels while searching, connecting, comparing and waiting; host cancel; nothing saved")


def mitm(world):
    # A relay sits between both players with its own keys under the real names.
    h, g = world.unit(LUNA), world.unit(ORBIT)
    fake_host, fake_guest = world.attacker(True), world.attacker(False)
    world.cell(g.r, fake_host)
    world.cell(fake_guest, h.r)
    fake_host.lib.wz_sas_open(b"LUNA")
    fake_guest.lib.wz_sas_open(b"ORBIT")
    for unit, action in ((h, WA_HOST), (g, WA_JOIN)):
        unit.p.device_open_session()
        assert unit.p.device_session_choose(action)
    world.until("relay sees host", lambda: fake_guest.lib.wz_sas_hosts(0, (C.c_uint8 * 6)(),
                                                                       C.create_string_buffer(17)) == 1)
    host_id = (C.c_uint8 * 6)()
    fake_guest.lib.wz_sas_hosts(0, host_id, C.create_string_buffer(17))
    assert fake_guest.lib.wz_sas_pick(host_id)
    hcode, gcode = to_check(world, h, g)
    assert hcode != gcode, "a relay must not reproduce the comparison"
    for radio in (fake_host, fake_guest):
        radio.lib.wz_sas_decide(1)
    h.press(BACK)
    g.press(BACK)
    world.tick(100)
    assert_unbonded(h, g)
    world.air.cells.clear()
    world.bare.clear()
    world.units.clear()
    print(f"ok  Relay attacker: host shows {hcode}, guest {gcode}; players decline and nothing is saved")


def tamper(world):
    h, g = start(world)

    def nonce(sender, frame):
        # The host's revealed nonce (last 18 UDP bytes) no longer matches its commitment.
        if sender is h.r and frame[-18:-16] == b"\x04\x04":
            return frame[:-1] + bytes([frame[-1] ^ 1])
        return frame
    world.air.tamper = nonce
    pick(world, g, "LUNA")
    world.until("commitment check", lambda: g.p.device_guide_fail() == MISMATCH, 4000)
    assert g.text(1) == "CHECK FAILED"
    world.until("host aborted", lambda: h.r.view().state == SEARCH, 2000)

    revealed = []

    def off_curve(sender, frame):
        # The guest key message carries a point off P-192: the host refuses it
        # before it reveals its nonce.
        if sender is h.r and frame[-18:-16] == b"\x04\x04":
            revealed.append(frame)
        if sender is g.r and frame[-66:-64] == b"\x04\x01":
            return frame[:-17] + bytes([frame[-17] ^ 1]) + frame[-16:]
        return frame
    world.air.tamper = off_curve
    g.press(OK)
    pick(world, g, "LUNA")
    world.until("point check", lambda: g.p.device_guide_fail() == MISMATCH, 4000)
    world.until("host refused", lambda: h.r.view().state == SEARCH, 2000)
    assert not revealed
    assert_unbonded(h, g)

    def rename(sender, frame):
        # A changed name in the host key message is bound into the comparison.
        if sender is h.r and len(frame) > 82 and frame[-82:-80] == b"\x04\x02":
            return frame[:-1] + b"X"
        return frame
    world.air.tamper = rename
    g.press(OK)
    hcode, gcode = to_check(world, h, g, guest_name="ORBIT", host_name="LUNA")
    assert hcode != gcode
    h.press(BACK)
    world.until("guest told", lambda: g.p.device_guide_fail() == DECLINED, 2000)
    world.air.tamper = None
    assert_unbonded(h, g)
    print("ok  Altered nonce fails the commitment, an off-curve key is refused, an altered key message "
          "changes the number; all fail closed")


def hosts_seen(radio):
    return radio.lib.wz_sas_hosts(0, (C.c_uint8 * 6)(), C.create_string_buffer(17))


def timeouts(world):
    h, g = start(world)
    extra = [world.unit(NOVA), world.unit(ECHO)]
    for unit in extra:
        world.air.cells[0].add(unit.r)
        unit.p.device_open_session()
        assert unit.p.device_session_choose(WA_HOST)
    hosts = {u.name: u for u in (h, *extra)}
    world.until("three hosts", lambda: hosts_seen(g.r) == 3)
    # The highlight follows the host, not its row, while results change.
    g.p.device_draw()
    g.p.device_turn(SELECT, 2)
    g.p.device_draw()
    chosen = hosts[g.text(5)]
    leaving = hosts[g.text(2)]
    assert leaving is not chosen
    leaving.press(BACK)
    world.until("list shrinks", lambda: hosts_seen(g.r) == 2, 5000)
    g.p.device_draw()
    assert g.text(5) == chosen.name
    assert leaving.p.device_session_choose(WA_HOST)
    world.until("host returns", lambda: hosts_seen(g.r) == 3, 3000)
    g.p.device_draw()
    assert g.text(5) == chosen.name
    g.press(OK)
    world.until("chosen host connects", lambda: chosen.r.view().state == LINK, 6000)
    assert all(u.r.view().state == SEARCH for u in hosts.values() if u is not chosen)
    print(f"ok  Highlight stays on {chosen.name} while {leaving.name} leaves and returns; OK reaches only it")
    g.press(BACK)
    world.until("chosen host idle", lambda: chosen.r.view().state == SEARCH, 6000)
    # Stale result: OK acts on the last frame after that host has gone.
    world.until("all listed", lambda: hosts_seen(g.r) == 3, 3000)
    g.p.device_draw()
    gone = hosts[g.text(5)]
    g.autodraw = False
    gone.press(BACK)
    world.until("result expires", lambda: hosts_seen(g.r) == 2, 5000)
    g.p.device_button(OK)  # No redraw: the cursor still names the vanished host.
    g.autodraw = True
    assert g.r.view().state == SEARCH
    assert all(u.r.view().state != LINK for u in hosts.values())
    print(f"ok  Stale result: OK on vanished {gone.name} is refused and selects nobody else")
    for unit in extra:
        if unit.p.device_guided():
            unit.press(BACK)
        world.air.cells[0].discard(unit.r)
        world.units.remove(unit)
    if not h.p.device_guided():
        assert h.p.device_session_choose(WA_HOST)
    # Connecting to a host that falls silent times out.
    pick(world, g, "LUNA")
    world.air.mute = {h.r}
    world.until("connect timeout", lambda: g.p.device_guide_fail() == TIMEOUT, 9000)
    assert g.text(1) == "TIMED OUT"
    world.air.mute = set()
    g.press(OK)
    world.until("host recovers", lambda: h.r.view().state == SEARCH, 6000)
    # Nobody decides within a minute.
    to_check(world, h, g)
    world.until("decision timeout", lambda: g.p.device_guide_fail() == TIMEOUT, 61000)
    world.until("host waits", lambda: h.r.view().state == SEARCH, 2000)
    # The host approves and the link drops: it may only try the bond, then fails closed.
    g.press(OK)
    to_check(world, h, g)
    h.press(OK)
    world.air.mute = {h.r, g.r}
    world.until("guest lost", lambda: g.p.device_guide_fail() == LOST, 6000)
    world.until("host tries bond", lambda: h.p.device_guided() == 2, 2000)
    assert h.text(1) == "APPROVED  /  CONNECTING"
    world.air.mute = set()
    world.until("unconfirmed", lambda: h.p.device_guided() == 1 and h.r.view().state == SEARCH, 22000)
    assert_unbonded(h, g)
    print("ok  Connect, decision and provisional-bond timeouts fail closed without saving anything")


def concurrent(world):
    h, g = world.unit(LUNA), world.unit(ORBIT)
    world.cell(h.r, g.r)
    slot = (C.c_uint8 * 32)(*range(1, 33))
    g.p.device_bond(0, slot, 1)
    g.p.device_set_speaker(2)  # Digital Only on the guest.
    g.p.device_media(1)
    h.p.device_open_session()
    assert h.p.device_session_choose(WA_HOST)
    h.p.device_button_state(HOME, 1)  # Hold HOME: back to the instrument, pairing continues.
    for _ in range(800):
        h.p.device_panel()
    h.p.device_button_state(HOME, 0)
    h.press(PLAY)
    world.tick(20)
    assert h.p.playing() and h.p.device_menu() == 0, (h.p.playing(), h.p.device_menu(), h.p.device_route())
    g.p.device_open_session()
    assert g.p.device_session_choose(WA_JOIN)
    pick(world, g, "LUNA")
    for i in range(30):  # The host edits while the headset on the guest drops and reconnects.
        h.p.local_knob(i % 4, 20 + i)
        g.p.device_media(i % 3 != 0)
        world.tick(5)
        assert h.p.playing()
    world.until("guest compares", lambda: g.r.view().state == CHECK)
    world.tick(20)
    assert h.p.device_menu() == 0 and h.p.playing(), "pairing must not take over the host panel"
    h.p.device_open_session()
    assert h.p.device_session_choose(WA_RETRY)
    assert h.p.device_route() == WZ_CODE and h.text(0) == "CHECK THE NUMBER" and h.text(3) == g.text(3)
    h.press(OK)
    g.press(OK)
    world.until("linked", lambda: h.r.lib.wz_wifi_ready() and g.r.lib.wz_wifi_ready())
    assert h.p.playing() and g.p.device_speaker() == 2
    after = (C.c_uint8 * 32)()
    g.p.device_bond(0, after, 0)
    assert bytes(after) == bytes(slot), "headset bond untouched"
    print("ok  Host keeps playing and editing on its own page; guest headset drops and returns; Digital Only kept")


def build(folder):
    radio = folder / "radio.so"
    cc = os.environ.get("CC", "cc")
    subprocess.run([cc, "-O1", "-g", "-shared", "-fPIC", "-Wl,-Bsymbolic", "-Itests/wifi",
                    "-Ifirmware/third_party/fm1_wifi", *os.environ.get("WZ_SAN", "").split(),
                    *os.environ.get("WZ_WIFI_DEFS", "").split(),
                    "tests/wifi/endpoint.c", "-o", radio], cwd=ROOT, check=True)
    panel = folder / "panel.so"
    subprocess.run([cc, "-O2", "-shared", "-fPIC", "-Wno-int-to-pointer-cast", "-DFELUCCA_BLE=1",
                    "-DWZ_WIFI_SESSION=1", "-DFELUCCA_HEADPHONE_AUDIO=1", "-Ibuild/gen", "-Ifirmware/src",
                    "tests/wifi/panel.c", "-lm", "-o", panel], cwd=ROOT, check=True)
    return panel, radio


def main():
    print(sas_crypto.self_test())
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        panel, radio = build(folder)
        for i, scenario in enumerate((None, host_declines, guest_cancels, mitm, tamper, timeouts, concurrent)):
            world = World(folder / str(i), panel, radio)
            world.folder.mkdir()
            if scenario is None:
                remembered(world, *happy(world))
            else:
                scenario(world)
    print("Guided pairing: approve on both panels, decline, cancel, relay and tamper, timeouts, "
          "remembered rejoin and concurrent use passed")


if __name__ == "__main__":
    main()
