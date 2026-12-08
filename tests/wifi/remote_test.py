"""The remote panel's host side (tools/fm1_remote.py): framing, ids and the screen text parser. The firmware side runs
in the emulator (tests/remote_emu.py)."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import fm1_remote as R  # noqa: E402
import linkdiag  # noqa: E402

SAMPLE = """RP1 t=123456 cmds=7 ack=ok
menu=3 home=0 page=2 play=0 seq=1 lead=1 busy=0 route=5(CODE)
fresh=1 input=------B-------- notes=0 turning=-------
toast=
btmsg=
guide=1 fail=0 sas_state=3 sas=123 456 name=LUNA mode=1
linked=0 fml=0 hp=SCAN media=0 stream=0
K=LIST
T=CHECK THE NUMBER
S=SAME NUMBER ON BOTH?
H=OCT+ SAME    OCT- NOT SAME
N=2 TOP=0 SEL=-1
R0   LUNA
R1   123 456
"""


def main():
    f = linkdiag.frame(R.CMD, bytes([3, 13, 120, 0]))
    assert f[0] == 0xF0 and f[-1] == 0xF7 and all(b < 0x80 for b in f[1:-1])
    assert len(f) <= 20, len(f)                                   # editor.c ed_link_diag: n <= 20
    assert R.reply_body(linkdiag.frame(R.CMD, b"hello"), R.CMD) == b"hello"
    assert R.reply_body(linkdiag.frame(R.CMD, b"hello"), 0x12) is None
    assert R.key_id("HOME") == 6 and R.key_id("PLAY") == 10 and R.key_id("OK") == 13 and R.key_id("OCT-") == 12
    assert R.key_id("F3") == 14 and R.key_id("G5") == 40 and R.key_id("c4") == 14 + 7 and R.key_id(23) == 23
    assert [R.knob_id(k) for k in ("SELECT", "ALGO", "PRESETS", "K1", "k4", "5")] == [0, 1, 2, 3, 6, 5]
    s = R.Screen(SAMPLE)
    assert (s.menu, s.route_n, s.route_name, s.play, s.seq, s.lead, s.fresh) == (3, 5, "CODE", 0, 1, 1, 1)
    old = R.Screen("RP1 t=1 cmds=1 ack=ok\nmenu=0 home=0 page=0 play=1 busy=0 route=0(ROOT)\n")
    assert (old.play, old.seq, old.lead) == (1, 1, -1)              # firmware from before seq= and lead=
    assert s.title == "CHECK THE NUMBER" and s.status.startswith("SAME") and s.n == 2 and s.sel == -1
    assert s.labels() == ["LUNA", "123 456"] and s.find("luna") == 0 and s.find("nobody") is None
    assert s.sas == "123 456" and s.get("sas_state") == "3" and s.get("name") == "LUNA" and not s.turning
    assert R.Screen("RP1 t=1 cmds=1 ack=ok\nmenu=0 route=0(ROOT)\n").kind == "NONE"
    sel = R.Screen("K=MENU\nT=MENU\nS=\nH=x\nN=3 TOP=0 SEL=1\nR0   A\nR1 > B | on\nR2   C\n")
    assert sel.selected()["label"] == "B" and sel.selected()["value"] == "on" and sel.sel == 1
    print("remote panel host side ok")


main()
