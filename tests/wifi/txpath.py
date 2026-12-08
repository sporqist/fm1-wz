"""Raw Wi-Fi link: the transmit path on a stand-in MAC that keeps each frame's buffer (tests/wifi/fake_mac.h).

The FM-1's TX DMA reads a frame's buffer until its done bit comes, and a transfer into a full MAC packet buffer stalls
while the air is busy. Here the stand-in MAC holds every transfer for a while, keeps a copy of the buffer when it is
handed over, and counts a transfer whose bytes changed before the MAC read them, a transfer started while another was
open and one started while the packet buffer had no room. Every frame on the air must open with the reference AES-CCM
(rawlink.py), every accepted payload must arrive once and in order, refused ones are counted, and no call waits for
the MAC. All results are simulated: no MAC, radio or FM-1 is involved."""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rawlink  # noqa: E402

(QUEUED, BUSY, STARTED, DONE, WAITED, ABANDONED, STALE, QMAX, US_MIN, US_MAX, COST, PCNT, STA, PBF, FIFO, FIFO_OK,
 FIFO_ACK, FIFO_ACK_OK, FIFO_LAST, WALL, DEPTH) = range(21)
ALTERED, OVERLAP, FULL_STARTS, STARTS, COMPLETED, ABORTED, POLLS, OPEN = range(8)
TXQ = 4                                              # wz_wifi.c: TXQ buffers, TXQ - 1 queued or open


def seen(radio, which):
    return radio.lib.endpoint_mac_seen(which)


def txq(radio, which):
    return radio.lib.endpoint_txq(which)


def clean(radio):
    assert seen(radio, ALTERED) == 0, "a buffer changed after the DMA had it"
    assert seen(radio, OVERLAP) == 0, "a transfer started while another was open"
    assert seen(radio, FULL_STARTS) == 0, "a transfer started into a full packet buffer"


def all_open(air, h, g, since):
    """every sealed frame either side put on the air since `since` opens with the reference"""
    keys, _ = rawlink.session_keys(air, h, g)
    n = 0
    for _, sender, f in air.log[since:]:
        if rawlink.kind(f) == rawlink.SEALED:
            assert rawlink.open_frame(keys[sender], f) is not None, "a frame on the air fails its MIC"
            n += 1
    return n


def held_frames(air, h, g):
    """A burst while the MAC holds each transfer for 7 ms: TXQ - 1 accepted, the rest refused at once."""
    mark, g.messages[:] = len(air.log), []
    h.lib.endpoint_mac_hold(7, 1, 0)
    accepted, refused0, polls0 = [], txq(h, BUSY), seen(h, POLLS)
    for i in range(10):
        p = bytes([0x10 + i]) * 20
        if h.send(p):
            accepted.append(p)
            assert seen(h, OPEN), "the call waited for the MAC"
    assert len(accepted) == TXQ - 1 and txq(h, DEPTH) == TXQ - 1, (accepted, txq(h, DEPTH))
    assert txq(h, BUSY) - refused0 == 10 - len(accepted)
    assert seen(h, POLLS) - polls0 <= 3 * 10, "done-bit reads per call are bounded"
    # sustained: two sends a millisecond for 1 s, the MAC taking one frame per 7 ms; the link's own pings are
    # built while the queue is full
    for t in range(1000):
        for k in range(2):
            p = bytes([t & 0xFF, k]) + bytes([0x55]) * 18
            if h.send(p):
                accepted.append(p)
        air.tick(1)
    air.until(lambda: txq(h, DEPTH) == 0 and len(g.messages) == len(accepted), 200)
    clean(h)
    assert g.messages == accepted, "an accepted payload was lost, repeated or reordered"
    assert txq(h, QUEUED) >= len(accepted) and txq(h, QMAX) == TXQ - 1
    n = all_open(air, h, g, mark)
    h.lib.endpoint_mac_hold(0, 1, 0)
    print(f"ok  MAC holds each transfer 7 ms: {len(accepted)} payloads delivered intact and in order, "
          f"{txq(h, BUSY) - refused0} refused without waiting, {n} sealed frames open with the reference")


def full_packet_buffer(air, h, g):
    """The MAC's packet buffer full for 60 ms: frames wait in the queue, no transfer starts, then all go out."""
    g.messages.clear()
    h.lib.endpoint_mac_hold(0, 0, 0)
    started, waited = txq(h, STARTED), txq(h, WAITED)
    sent = [bytes([0x60 + i]) * 20 for i in range(TXQ - 1)]
    assert all(h.send(p) for p in sent) and not h.send(b"\x6f" * 20)
    air.tick(60)
    assert txq(h, STARTED) == started and txq(h, WAITED) == waited + 1 and not g.messages
    h.lib.endpoint_mac_hold(0, 1, 0)
    air.until(lambda: g.messages == sent, 20)
    clean(h)
    print("ok  Full packet buffer: frames wait queued, no transfer starts until it has room, then all arrive in order")


def stuck_transfer(air, h, g):
    """A transfer whose done bit never comes is abandoned after 100 ms; the link goes on."""
    h.lib.endpoint_mac_hold(0, 1, 1)
    abandoned, aborted = txq(h, ABANDONED), seen(h, ABORTED)
    assert h.send(b"\x77" * 20)
    air.tick(98)
    assert txq(h, ABANDONED) == abandoned and seen(h, OPEN)
    air.tick(4)
    assert txq(h, ABANDONED) == abandoned + 1 and seen(h, ABORTED) == aborted + 1
    h.lib.endpoint_mac_hold(0, 1, 0)
    rawlink.flows(air, h, g, b"\x78" * 20)
    clean(h)
    print("ok  A transfer that never completes is abandoned after 100 ms and counted; the link carries on")


def role_change_while_open(air, h, g):
    """The host leaves the session while the MAC holds its transfer: nothing writes that buffer; the link returns."""
    h.lib.endpoint_mac_hold(30, 1, 0)
    assert h.send(b"\x80" * 20) and seen(h, OPEN)
    h.enabled = 0
    air.tick(3)
    h.enabled = 1
    air.tick(40)
    clean(h)
    h.lib.endpoint_mac_hold(0, 1, 0)
    air.until(lambda: not g.ready(), 6000)
    rawlink.join(air, h, g)
    rawlink.flows(air, g, h)
    clean(h)
    print("ok  Role change with a transfer open: its buffer untouched until done, the session rejoins")


def status_fifo(air, h):
    air.tick(2)
    assert txq(h, FIFO) == seen(h, COMPLETED), (txq(h, FIFO), seen(h, COMPLETED))
    assert txq(h, FIFO_ACK_OK) <= txq(h, FIFO_ACK) <= txq(h, FIFO) and txq(h, FIFO_LAST) & 1
    assert txq(h, STARTED) == txq(h, DONE) + txq(h, ABANDONED) + seen(h, OPEN)
    print(f"ok  TX status FIFO drained every pass: {txq(h, FIFO)} entries for {seen(h, COMPLETED)} completed frames")


def main():
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        lib = rawlink.build(folder, "tx")
        air, h, g = rawlink.world(folder, lib)
        rawlink.join(air, h, g)
        held_frames(air, h, g)
        full_packet_buffer(air, h, g)
        stuck_transfer(air, h, g)
        role_change_while_open(air, h, g)
        status_fifo(air, h)
        for r in (h, g):
            clean(r)
    print("Transmit path: held buffers, full packet buffer, stuck transfer, role change and status FIFO passed "
          "(simulated)")


if __name__ == "__main__":
    main()
