#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The guest's session mode after a restart or a link loss, and PLAY / STOP in each mode (hardware, 2026-12-08: after
both units restarted, the pair relinked by itself but the guest, EDITING before, came back SOLO; there its own PLAY
did nothing, without a word, while the host played).

Two Wi-Fi edition cores (tests/wz_modes_device.c) with their own flash. A restart saves each unit's store, starts a
new core from its flash with Bluetooth off, and starts the radio by AUTOSTART as on the target; the link comes up once
both radios are on. Checked:
- EDITING comes back EDITING after both units restart, the host first or the guest first, and after a link loss;
- a guest whose host no longer shares says HOST NOT SHARING: SOLO within the rejoin wait (bt_page.c BT_REJOIN_MS),
  and its PLAY and STOP then work; it rejoins by itself once the host shares again;
- SOLO comes back SOLO and TIME SYNC comes back TIME SYNC;
- SOLO: the guest's PLAY starts its own project at once while the host is stopped and on the host's next bar while
  the host plays, in step with it; its STOP stops only itself, and the host's PLAY and STOP leave it as it is;
- EDITING: PLAY and STOP from either panel start and stop both units."""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import wz_bulk  # noqa: E402
import wz_pair  # noqa: E402
from session_pair import FLASH, HOME, K1, OK, PLAY, device  # noqa: E402

SOLO, SHARE, EDIT = 0, 1, 2
HOST_ID = bytes([0x02, 0x11, 0x22, 0x33, 0x44, 0x55, 1])
GUEST_ID = bytes([0x06, 0x66, 0x77, 0x88, 0x99, 0xAA, 1])
BAR = 4 << 16
STEP = BAR // 16
MS = wz_pair.TICKS / 24000                          # one audio block
REJOIN_MS = 8000


class Modes:
    def __init__(self, root, name):
        self.root, self.folder, self.boots = root, root / name, 0
        self.link = wz_bulk.Link(root, name)
        self.peers()
        self.trace = {}

    @property
    def h(self):
        return self.link.h

    @property
    def g(self):
        return self.link.g

    def peers(self):
        self.h.modes_peer(GUEST_ID)
        self.g.modes_peer(HOST_ID)

    def ticks(self, ms):
        for _ in range(int(ms / MS)):
            self.link.tick()

    def until(self, label, condition, ms=20000, watch=None):
        for i in range(int(ms / MS)):
            if condition():
                self.trace[label] = round(i * MS)
                return round(i * MS)
            self.link.tick()
            if watch:
                watch()
        raise AssertionError((label, self.state()))

    def state(self):
        return dict(h_mode=self.h.mode(), g_mode=self.g.mode(), h_saved=hex(self.h.modes_saved()),
                    g_saved=hex(self.g.modes_saved()), rejoin=self.g.modes_rejoin(), g_detail=self.g.detail(),
                    h_play=self.h.modes_heard(), g_play=self.g.modes_heard(), lead=self.g.modes_lead(),
                    ready=self.link.ready())

    def editing(self):
        return self.h.mode() == SHARE and self.g.mode() == EDIT and self.link.ready()

    def share(self):
        """the first session: both OK on SHARING, synced, and remembered by both"""
        h, g = self.h, self.g
        self.until("clock", g.replica_test_clock)
        self.link.delay = self.link.transit
        h.device_button(OK)
        g.device_button(OK)
        h.device_button(HOME)
        self.until("first join", self.link.ready, 60000)
        g.device_button(HOME)
        self.until("remembered", lambda: h.modes_saved() == 1 | 2 << 8 and g.modes_saved() == 2 | 2 << 8)

    def leave_sharing(self, unit):
        """SESSION > SHARING, K1 left: stop sharing or editing and stay linked"""
        unit.device_open_session_row()
        unit.device_turn(K1, -1)
        unit.device_button(HOME)
        self.ticks(50)
        assert unit.mode() == SOLO and unit.modes_saved() >> 8 == 0, self.state()

    def restart(self, first="host", gap_ms=3000):
        """both units restart from their flash; AUTOSTART on `first`, gap_ms later on the other; then the link"""
        flashes = []
        for unit in (self.h, self.g):
            assert not unit.playing()
            unit.modes_commit()
            flash = FLASH()
            unit.device_flash(flash)
            flashes.append(flash)
        self.link.connected = False
        self.link.queue.clear()
        self.boots += 1
        units = [device(self.folder, self.root / "wifi.so", f"boot{self.boots}-{role}", role == "guest", flash)
                 for role, flash in zip(("host", "guest"), flashes)]
        for unit in units:
            unit.modes_cold_boot()
            unit.device_link(0)
        self.link.h, self.link.g = units
        self.link.units = units
        self.peers()
        self.ticks(100)
        order = units if first == "host" else units[::-1]
        order[0].modes_autostart()
        self.ticks(gap_ms)
        order[1].modes_autostart()
        for unit in units:
            if not unit.modes_radio():               # (AUTOSTART is for a remembered session or a bond: this harness
                unit.modes_radio_on()                # has no Wi-Fi bond, so a unit without a session is switched on)
            for _ in range(3):                      # a recovered project's RESUME choice: keep the startup version
                if unit.modes_resume_pending():
                    unit.modes_resume_keep()
            unit.device_link(1)
        self.link.connected = True

    def link_loss(self, ms=1500):
        self.link.connected = False
        self.link.queue.clear()
        for unit in (self.h, self.g):
            unit.device_link(0)
        self.ticks(ms)
        for unit in (self.h, self.g):
            unit.device_link(1)
        self.link.connected = True

    def press(self, unit, label, want, ms=4000):
        unit.device_button(PLAY)
        return self.until(label, lambda: want(), ms)


def aligned(h, g):
    """the guest's sequencer position against the host's, in Q16 beats"""
    d = (h.modes_beats() - g.modes_beats()) & 0xffffffff
    return min(d, 0x100000000 - d)


def editing_back(m, label, **restart):
    m.restart(**restart)
    t = m.until(label, m.editing, REJOIN_MS + 4000)
    assert m.g.modes_saved() == 2 | 2 << 8 and m.h.modes_saved() == 1 | 2 << 8
    print(f"ok  {label}: EDITING again {t} ms after the link came up")


def follow_both_panels(m, label):
    h, g = m.h, m.g
    times = [m.press(h, f"{label} host PLAY", lambda: h.modes_heard() and g.modes_heard()),
             m.press(h, f"{label} host STOP", lambda: not h.playing() and not g.playing()),
             m.press(g, f"{label} guest PLAY", lambda: h.modes_heard() and g.modes_heard()),
             m.press(g, f"{label} guest STOP", lambda: not h.playing() and not g.playing())]
    print(f"ok  {label}: EDITING follows PLAY and STOP from both panels (ms: {', '.join(map(str, times))})")


def solo_transport(m, label):
    h, g = m.h, m.g
    assert g.mode() == SOLO and g.modes_solo() and not h.playing() and not g.playing()
    # the host stopped: the guest's own project, at once
    t0 = m.press(g, f"{label} PLAY, host stopped", lambda: g.modes_heard(), 200)
    m.ticks(1000)
    assert g.modes_heard() and not h.playing(), m.state()
    m.press(g, f"{label} STOP, host stopped", lambda: not g.playing(), 200)
    # the host plays: the guest stays as it is, then its PLAY starts on the host's next bar
    m.press(h, f"{label} host PLAY", lambda: h.modes_heard(), 2000)
    m.ticks(1500)
    assert h.modes_heard() and g.modes_lead() and not g.playing(), m.state()
    g.device_button(PLAY)
    t1 = m.until(f"{label} PLAY on the bar", g.playing, 2600)
    assert g.modes_beats() % BAR < STEP // 4 and aligned(h, g) < STEP // 8, (g.modes_beats(), h.modes_beats())
    m.ticks(3000)
    assert g.modes_heard() and h.modes_heard() and aligned(h, g) < STEP // 8, (aligned(h, g), m.state())
    m.press(g, f"{label} STOP while the host plays", lambda: not g.playing(), 200)
    m.ticks(500)
    assert h.modes_heard() and not g.playing(), m.state()
    g.device_button(PLAY)
    m.until(f"{label} PLAY again on the bar", g.playing, 2600)
    assert aligned(h, g) < STEP // 8
    # the host's STOP leaves the guest playing its own; its STOP then stops it
    m.press(h, f"{label} host STOP", lambda: not h.playing(), 2000)
    m.ticks(1000)
    assert g.modes_heard() and not h.playing(), m.state()
    m.press(g, f"{label} STOP", lambda: not g.playing(), 200)
    print(f"ok  {label}: SOLO PLAY starts the guest's own project at once with the host stopped ({t0} ms), on the "
          f"host's next bar while it plays ({t1} ms), in step; STOP stops only the guest; the host's transport "
          f"leaves it as it is")


def main():
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        wz_bulk.build(root, "tests/wz_modes_device.c")

        m = Modes(root, "editing")
        m.share()
        follow_both_panels(m, "first session")
        editing_back(m, "both restart, host first", first="host")
        editing_back(m, "both restart, guest first", first="guest")
        editing_back(m, "both restart together", gap_ms=0)
        m.link_loss()
        t = m.until("after a link loss", m.editing, REJOIN_MS + 4000)
        print(f"ok  link loss: EDITING again {t} ms after the link came back")
        follow_both_panels(m, "after the restarts")

        # the host stopped sharing before the restart: the guest says so within the rejoin wait and is SOLO
        m.leave_sharing(m.h)
        m.restart(first="guest")
        said = []
        m.until("host not sharing", lambda: not m.g.modes_rejoin() and said, REJOIN_MS + 3000,
                watch=lambda: said.append(1) if m.g.detail() == b"HOST NOT SHARING: SOLO" else None)
        assert m.g.mode() == SOLO and m.g.modes_saved() == 2 | 2 << 8, m.state()
        print(f"ok  host not sharing: the guest says HOST NOT SHARING: SOLO after {m.trace['host not sharing']} ms")
        solo_transport(m, "remembered guest, host not sharing")
        m.h.device_open_session_row()
        m.h.device_button(OK)                       # the host shares again: the stopped guest rejoins by itself
        m.h.device_button(HOME)
        t = m.until("rejoin once shared", m.editing, 20000)
        print(f"ok  the host shares again: the guest is EDITING {t} ms later")

        # SOLO comes back SOLO: no rejoin wait, no session, its own transport
        m.leave_sharing(m.g)
        m.restart(first="host")
        m.until("host shares", lambda: m.h.mode() == SHARE and m.g.replica_test_clock(), REJOIN_MS)
        for _ in range(int(REJOIN_MS / 2 / MS)):
            m.link.tick()
            assert m.g.mode() == SOLO and not m.g.modes_rejoin(), m.state()
        print("ok  SOLO comes back SOLO after both restart, the host sharing")
        solo_transport(m, "SOLO after a restart")

        # TIME SYNC comes back TIME SYNC
        m.g.modes_time_sync(1)
        m.restart(first="guest")
        m.until("time sync", lambda: m.g.modes_time_only() and m.g.replica_test_clock(), REJOIN_MS)
        m.ticks(REJOIN_MS / 2)
        assert m.g.mode() == SOLO and m.g.modes_time_only() and not m.g.modes_rejoin(), m.state()
        print("ok  TIME SYNC comes back TIME SYNC after both restart")
    print("Session modes: EDITING, SOLO and TIME SYNC survive restarts and link loss; PLAY and STOP in SOLO and "
          "EDITING")


if __name__ == "__main__":
    main()
