"""Two WZ endpoints exchange the session hello and FM-Link frames over the raw link.

WZ_WIFI_DEFS=-DWZ_WIFI_IP=1 runs the same checks over the WPA2 and IPv4/UDP transport."""
import ctypes as C
from collections import deque
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import sas_crypto  # noqa: E402

DEFS = os.environ.get("WZ_WIFI_DEFS", "").split()
TX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint, C.c_uint, C.c_uint)
RX = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_uint)
MSG = C.CFUNCTYPE(None, C.c_void_p, C.c_uint)


class Endpoint:
    def __init__(self, path, identity):
        self.lib = C.CDLL(str(path))
        self.frames = deque()
        self.messages = []
        self.transmit = TX(self.tx)
        self.receive = RX(self.rx)
        self.delivery = MSG(lambda p, n: self.messages.append(C.string_at(p, n)))
        self.lib.endpoint_init(identity, self.transmit, self.receive, self.delivery)
        # The session hello uses the vendor HMAC-SHA-256, simulated here.
        self.crypto = sas_crypto.Crypto()
        self.crypto.install(self.lib)
        self.drop = False

    def tx(self, p, n, slot, ack):
        if not self.drop:
            self.peer.frames.append(C.string_at(p, n))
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


def run(folder, benchmark=False):
    a = folder / "a.so"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-Wl,-Bsymbolic",
                    "-Itests/wifi", "-Ifirmware/third_party/fm1_wifi", "-I"+str(folder), *DEFS,
                    "tests/wifi/endpoint.c", "-o", a], cwd=ROOT, check=True)
    b = folder / "b.so"
    shutil.copyfile(a, b)
    host, guest = Endpoint(a, 1), Endpoint(b, 2)
    host.peer, guest.peer = guest, host
    now = 0

    def tick(n, swap=False):
        nonlocal now
        for _ in range(n):
            now += 10
            host.lib.endpoint_tick(now, 1, not swap)
            guest.lib.endpoint_tick(now, 1, swap)

    def verify():
        assert host.lib.wz_wifi_ready() and guest.lib.wz_wifi_ready()
        for sender in (host, guest):
            payload = bytes(range(20))
            assert sender.lib.wz_wifi_send(payload, len(payload)) == 1
            tick(5, reversed_roles)
            assert sender.peer.messages.pop() == payload

    reversed_roles = False
    sys.path.insert(0, str(ROOT / "tests"))
    import session_pair
    import headphone_pair
    phones = folder / "session.so"
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC",
                    "-Wno-int-to-pointer-cast", "-DFELUCCA_BLE=1", "-DWZ_WIFI_SESSION=1", *(["-DWZ_LAYER_BENCH"] if benchmark else []),
                    "-DFELUCCA_HEADPHONE_AUDIO=1", "-Ibuild/gen", "-Ifirmware/src",
                    "tests/wifi/panel.c", "-lm", "-o", phones], cwd=ROOT, check=True)
    panels = [session_pair.device(folder, phones, "panel" + str(i)) for i in range(2)]
    code = C.create_string_buffer(8)
    for i, panel in enumerate(panels):
        panel.device_link(0)
        panel.device_turn(session_pair.SELECT, -3)
        assert panel.device_menu_row() == b"ROLE"
        # RADIO SETTINGS > ROLE opens guided pairing: no code to show or type.
        panel.device_turn(session_pair.K1, 1 if i else -1)
        assert panel.device_guided() == 1 and not panel.core_wifi_code(code)
    # tests/wifi/guided.py runs the exchange. Here both panels approved and
    # hold the bond it derived; a partner with any other bond never links.
    bond = bytes.fromhex("5a17c3e0094bd2f6")
    panels[0].device_session_approved(bond)
    assert panels[0].core_wifi_code(code) and code.raw == bond
    host.lib.endpoint_code(code.raw)
    guest.lib.endpoint_code(b"bad-code")
    tick(600)
    assert not host.lib.wz_wifi_ready() and not guest.lib.wz_wifi_ready()
    panels[1].device_session_approved(bond)
    entered = C.create_string_buffer(8)
    assert panels[1].core_wifi_code(entered) and entered.raw == code.raw
    guest.lib.endpoint_code(entered.raw)
    tick(200)
    verify()
    host.drop = guest.drop = True
    tick(400)
    assert not host.lib.wz_wifi_ready() and not guest.lib.wz_wifi_ready()
    host.drop = guest.drop = False
    tick(600)
    verify()
    reversed_roles = True
    tick(300, True)
    verify()

    def transfer(from_host, data):
        sender = guest if from_host else host  # Roles were exchanged above.
        if len(data) > 20:
            assert sender.lib.wz_wifi_file_send(data[:8], data[8:], len(data) - 8)
        else:
            assert sender.lib.wz_wifi_send(data, len(data))
        for _ in range(12):
            tick(1, True)
            if sender.peer.messages:
                break
        received = sender.peer.messages.pop()
        assert received == data
        return received

    for size in (1, 12, 13, 16, 17, 191, 192):
        header = bytes([0xb6, 0, 1, 0, 0, 0, 0, 0])
        body = bytes(range(size))
        assert host.lib.wz_wifi_file_send(header, body, size)
        tick(5, True)
        assert guest.messages.pop() == header + body
    for i, panel in enumerate(panels):
        panel.panel_commit()
        flash = session_pair.FLASH()
        panel.device_flash(flash)
        restored = session_pair.device(folder, phones, "cold" + str(i), saved=flash)
        restored.panel_restore()
        assert restored.core_wifi_code(entered) and entered.raw == code.raw
    encoders = headphone_pair.compile_pair(folder)
    if benchmark:
        from layer_bench import LayerBench
        probe = LayerBench(panels, encoders)
        def timed_transfer(from_host, data):
            received = transfer(from_host, data)
            for _ in range(4):
                probe.block()
            return received
        session_pair.run(folder, phones, phones, transfer=timed_transfer)
        probe.report()
    else:
        session_pair.run(folder, phones, phones, transfer=transfer)
    headphone_pair.run(*encoders,
                       service=lambda: transfer(True, bytes(range(20))))
    transport = ("Raw link", "Raw link (MAC CCMP)", "WPA2 and UDP")[host.lib.endpoint_transport()]
    print(f"{transport} Host/Join, bidirectional 20-byte FM-Link, outage recovery and role exchange passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        run(Path(temp), "--layer-bench" in sys.argv)
