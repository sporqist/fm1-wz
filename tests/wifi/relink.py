"""Bonded relink on simulated FM-1s: real panels, the real raw link and a shared simulated air (tests/wifi/guided.py).

Hardware, 2026-12-08: after both units restarted, RECONNECT on one and JOIN AT BOOT (then LEAVE and RECONNECT) on the
other left both at WAITING FOR PARTNER for minutes. Both radios were HOST and neither transmitted: a HOST only answered
a guest's HELLO1, and each unit restores the role saved with its own session, which can disagree with its partner's.

A pair is made by guided pairing and a synced session (the host shares, the guest's replica is ready), then both units
restart from their flash as on the target: power-on, BLUETOOTH started by AUTOSTART 5 s on (bt_autostart) when JOIN AT
BOOT is on, otherwise SESSION > RECONNECT pressed. Every case must link within LINK_MS of the last unit starting or
pressing, and sync the project (host SHARING, guest EDITING with its replica ready) within SYNC_MS: both JOIN AT BOOT,
RECONNECT on both at once, RECONNECT while the partner already waits (both orders), either unit powered on first, LEAVE
and RECONNECT, 30 % of frames lost, and saved roles that disagree (both HOST, one without a saved role, both JOIN).
Run with RELINK_LEGACY=1 against the firmware before the fix to see the deadlock cases fail.
"""
import ctypes as C
import os
from pathlib import Path
import random
import shutil
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tests" / "wifi"))
import guided as G  # noqa: E402
import session_pair  # noqa: E402

WA_RETRY = 3
HELLO1 = 6
WS_SHARE, WS_EDIT = 1, 2
LINK_MS, SYNC_MS = 3000, 20000
LEGACY = os.environ.get("RELINK_LEGACY") == "1"


class Unit(G.Unit):
    """A panel as on the target: the FM-Link peer is the radio's partner, AUTOSTART runs from the panel's frame."""

    def __init__(self, folder, panel_lib, radio, name, nickname, saved=None, cold=False):
        if not cold:
            super().__init__(folder, panel_lib, radio, name, nickname, saved)
            return
        self.p = session_pair.device(folder, panel_lib, name, saved=saved)
        self.p.device_guide_text.restype = C.c_char_p
        self.p.device_link(0)
        self.p.device_nickname(nickname)
        self.p.device_cold_boot()                   # power-on: Bluetooth off until AUTOSTART or a session choice
        self.r = radio
        radio.unit = self
        self.ops = (C.c_void_p * 7)(*[C.cast(getattr(radio.lib, f), C.c_void_p) for f in G.SAS_OPS])
        self.p.device_sas_radio(self.ops)
        radio.lib.endpoint_paired(C.cast(self.p.core_wifi_paired, C.c_void_p))
        self.linked = 0
        self.autodraw = True
        self.name = G.NAMES[nickname]
        self.code = C.create_string_buffer(8)

    def tick(self, now, draw):
        self.p.device_autostart()
        peer = (C.c_uint8 * 7)()
        if self.r.lib.wz_wifi_peer(peer):
            self.p.device_fml_peer(peer)
        if LEGACY:
            self.r.lib.endpoint_code(self.code if self.p.core_wifi_code(self.code) else None)
            self.r.lib.endpoint_tick(now, self.p.device_radio_want(), self.p.device_radio_role() == 1)
            self.legacy_rest(now, draw)
        else:
            super().tick(now, draw)

    def legacy_rest(self, now, draw):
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

    def reconnect(self):
        self.p.device_open_session()
        assert self.p.device_session_choose(WA_RETRY), f"{self.name}: no RECONNECT row"

    def state(self):
        p = self.p
        return dict(name=self.name, saved=hex(p.device_saved_role()), clock=p.device_clock(),
                    claim=p.device_radio_claim(), active=p.device_pair_active(), ws=p.device_ws_mode(),
                    ready=self.r.lib.wz_wifi_ready(), link_role=self.r.lib.wz_wifi_link_role(),
                    replica=p.device_replica_ready(), route=p.device_route(), left=p.device_left(),
                    dbg=hex(p.device_session_debug()))

    def synced(self):
        mode = self.p.device_ws_mode()
        return self.r.lib.wz_wifi_ready() and (mode == WS_SHARE or (mode == WS_EDIT and self.p.device_replica_ready()))


G.Unit = Unit                                       # (World.unit builds these)


class LossyAir(G.Air):
    def __init__(self, loss, seed):
        super().__init__()
        self.loss, self.rng = loss, random.Random(seed)
        self.log = []                               # (sender, frame type) of every frame sent

    def send(self, sender, frame):
        self.log.append((sender, frame[24] if len(frame) > 24 else None))
        if self.loss and self.rng.random() < self.loss:
            return
        super().send(sender, frame)


def paired(folder, panel, radio):
    """A guided pairing, then the synced session: both flashes as the units power off."""
    world = G.World(folder / "pair", panel, radio)
    world.folder.mkdir()
    h, g = G.happy(world)
    world.until("session synced", lambda: h.synced() and g.synced(), SYNC_MS)
    world.tick(100)
    out = []
    for unit in (h, g):
        unit.p.panel_commit()
        flash = session_pair.FLASH()
        unit.p.device_flash(flash)
        out.append(flash)
    roles = [u.p.device_saved_role() for u in (h, g)]
    assert roles == [1 | 2 << 8, 2 | 2 << 8], f"saved roles and remembered sessions {roles}"
    return out


def case(label, folder, panel, radio, flashes, boot_at=(0, 0), join_at_boot=(1, 1), saved=(None, None),
         press=(), loss=0.0, seed=1):
    """boot_at: ms each unit powers on. press: (ms, unit, action), action 'reconnect' or 'leave'. The clock for the
    limits starts when the later unit is active: AUTOSTART 4 s after its power-on (5 s on its clock) with JOIN AT
    BOOT, or its last RECONNECT."""
    world = G.World(folder / label.replace(" ", "_").replace("%", "pc").replace(",", ""), panel, radio)
    world.folder.mkdir()
    world.air = LossyAir(loss, seed)
    world.air.cells.append(set())
    units, active = [None, None], [None, None]
    events = sorted([(t, i, "boot") for i, t in enumerate(boot_at)] + list(press))
    for t, i, action in events:
        while world.now < t:
            world.tick()
        if action == "boot":
            world.ids += 1                          # each unit keeps its radio address from the pairing
            path = world.folder / f"radio{world.ids}.so"
            shutil.copyfile(world.radio_lib, path)
            radio_i = G.Radio(path, i + 1, world.air)
            u = Unit(world.folder, world.panel_lib, radio_i, f"panel{world.ids}", (G.LUNA, G.ORBIT)[i], flashes[i],
                     cold=True)
            world.units.append(u)
            u.p.device_join_at_boot(join_at_boot[i])
            if saved[i] is not None:
                u.p.device_set_saved_role(saved[i])
            world.air.cells[0].add(u.r)
            units[i] = u
            active[i] = t + 4000 if join_at_boot[i] else None
        elif action == "reconnect":
            units[i].reconnect()
            active[i] = t
        elif action == "leave":
            units[i].p.device_leave()
            active[i] = None
    assert all(a is not None for a in active), "both units take part"
    start = max(active)
    world.until(f"{label}: link", lambda: all(u.r.lib.wz_wifi_ready() for u in units),
                max(start - world.now, 0) + LINK_MS)
    linked = max(world.now - start, 0)
    try:
        world.until(f"{label}: project sync", lambda: all(u.synced() for u in units), SYNC_MS)
    except AssertionError as e:
        raise AssertionError(f"{e}: {[u.state() for u in units]}") from None
    synced = world.now - start
    modes = sorted(u.p.device_ws_mode() for u in units)
    assert modes == [WS_SHARE, WS_EDIT], modes
    host = next(u for u in units if u.p.device_ws_mode() == WS_SHARE)
    guest = next(u for u in units if u is not host)
    assert host.p.device_clock() != 4 and guest.p.device_clock() == 4
    assert host.p.device_saved_role() & 0xff == 1 and guest.p.device_saved_role() & 0xff == 2, \
        [u.p.device_saved_role() for u in units]
    world.tick(30)
    assert all(u.r.lib.wz_wifi_ready() for u in units), f"{label}: link dropped after sync"
    print(f"ok  {label}: linked {linked} ms, synced {synced} ms after the later unit started; {host.name} hosts")
    return world, units


def lone(folder, panel, radio, flashes):
    """JOIN AT BOOT with the partner off: HELLO1 every 102 ms for 10 s, then about once a second; the partner,
    switched on after two minutes, still links within a second of its own start."""
    world = G.World(folder / "lone", panel, radio)
    world.folder.mkdir()
    world.air = LossyAir(0, 1)
    world.air.cells.append(set())
    units = []
    for i in (0, 1):
        if i:
            world.tick(120000 // 10)
            late = sum(1 for s, t in world.air.log[early:] if s is units[0].r and t == HELLO1)
            assert late <= 135, f"{late} HELLO1 in the last 110 s of waiting"
        world.ids += 1
        path = world.folder / f"radio{world.ids}.so"
        shutil.copyfile(world.radio_lib, path)
        u = Unit(world.folder, world.panel_lib, G.Radio(path, i + 1, world.air), f"panel{world.ids}",
                 (G.LUNA, G.ORBIT)[i], flashes[i], cold=True)
        world.units.append(u)
        u.p.device_join_at_boot(1)
        world.air.cells[0].add(u.r)
        units.append(u)
        if not i:
            world.tick(4000 // 10 + 1)              # AUTOSTART
            world.tick(10000 // 10)
            early = len(world.air.log)
            fast = sum(1 for s, t in world.air.log if s is u.r and t == HELLO1)
            assert 80 <= fast <= 105, f"{fast} HELLO1 in the first 10 s"
    start = world.now + 4000
    world.until("late partner links", lambda: all(u.r.lib.wz_wifi_ready() for u in units), 4000 + 1500)
    linked = world.now - start
    world.until("late partner syncs", lambda: all(u.synced() for u in units), SYNC_MS)
    print(f"ok  Waiting alone: {fast} HELLO1 in the first 10 s, {late} in the next 110 s; the partner switched on "
          f"after 2 min links {max(linked, 0)} ms after its AUTOSTART and syncs")


def coex(folder, radio):
    """The vendor's coexistence table follows the headphone stream once the Wi-Fi side is up (wz_wifi_coex)."""
    path = folder / "coex.so"
    shutil.copyfile(radio, path)
    air = G.Air()
    r = G.Radio(path, 9, air)
    last = C.c_uint.in_dll(r.lib, "wz_coex_last")
    n = C.c_uint.in_dll(r.lib, "wz_coex_switches")
    r.lib.wz_wifi_coex(5)
    assert n.value == 0, "nothing to switch before the Wi-Fi side is up"
    r.lib.endpoint_code(b"12345678")
    r.lib.endpoint_tick(10, 1, 1)
    r.lib.wz_wifi_coex(0)
    assert n.value == 0, "fm1_wifi_up already wrote table 0"
    for table, count in ((5, 1), (5, 1), (0, 2), (5, 3)):
        r.lib.wz_wifi_coex(table)
        assert (n.value, last.value) == (count, table), (n.value, last.value)
    print("ok  Coexistence: table 5 while the headphone stream runs, 0 otherwise, switched only on a change "
          "with the Wi-Fi side up")


def main():
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        panel, radio = G.build(folder)
        flashes = paired(folder, panel, radio)
        coex(folder, radio)
        lone(folder, panel, radio, flashes)
        H, J = 0, 1
        case("both JOIN AT BOOT", folder, panel, radio, flashes)
        case("host first by 4 s", folder, panel, radio, flashes, boot_at=(0, 4000))
        case("guest first by 4 s", folder, panel, radio, flashes, boot_at=(4000, 0))
        case("RECONNECT on both at once", folder, panel, radio, flashes, join_at_boot=(0, 0),
             press=((6000, H, "reconnect"), (6000, J, "reconnect")))
        case("host waits, guest presses RECONNECT", folder, panel, radio, flashes, join_at_boot=(1, 0),
             press=((15000, J, "reconnect"),))
        case("guest waits, host presses RECONNECT", folder, panel, radio, flashes, join_at_boot=(0, 1),
             press=((15000, H, "reconnect"),))
        case("guest LEAVE then RECONNECT", folder, panel, radio, flashes, join_at_boot=(0, 1),
             press=((8000, J, "leave"), (9000, H, "reconnect"), (12000, J, "reconnect")))
        case("30 % frame loss", folder, panel, radio, flashes, loss=0.3, seed=7)
        case("RECONNECT on both, 30 % loss", folder, panel, radio, flashes, join_at_boot=(0, 0),
             press=((6000, H, "reconnect"), (6000, J, "reconnect")), loss=0.3, seed=11)
        # Saved roles that disagree (the hardware case): both HOST; the guest's role lost (a default HOST);
        # both JOIN. The firm claim keeps its role, of two as firm the lower address hosts.
        case("both saved HOST, RECONNECT on both", folder, panel, radio, flashes, join_at_boot=(0, 0),
             saved=(1, 1), press=((6000, H, "reconnect"), (6000, J, "reconnect")))
        _, units = case("guest without a saved role, JOIN AT BOOT", folder, panel, radio, flashes, saved=(None, 0))
        assert units[0].p.device_ws_mode() == WS_SHARE, "the unit that saved HOST keeps hosting"
        _, units = case("host without a saved role, guest saved HOST", folder, panel, radio, flashes,
                        join_at_boot=(1, 0), saved=(0, 1), press=((6000, J, "reconnect"),))
        assert units[1].p.device_ws_mode() == WS_SHARE, "the firm HOST hosts, the other unit takes JOIN"
        case("both saved JOIN, JOIN AT BOOT", folder, panel, radio, flashes, saved=(2, 2))
        case("both saved HOST, JOIN AT BOOT, 30 % loss", folder, panel, radio, flashes, saved=(1, 1), loss=0.3,
             seed=5)
    print("Bonded relink: JOIN AT BOOT, RECONNECT in any order, boot order, LEAVE, frame loss and disagreeing saved "
          "roles passed")


if __name__ == "__main__":
    main()
