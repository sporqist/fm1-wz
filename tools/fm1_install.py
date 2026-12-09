#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
"""Install a Felucca package (.fwsc) on an FM-1 over USB-MIDI.

The same update as the web installer (web/fm1ota.js): step 1, the
running firmware reads parts of the package and starts the update loader;
step 2, the loader reads the whole package and writes it. In both steps the
device asks (SysEx read requests on the logical image) and we answer. Then
the FM-1 restarts and the installed identity is checked.

  fm1_install.py PACKAGE.fwsc [--unit A|B | --flash-id HEX | --port NAME] [--roles FILE] [--yes] [--force]
  fm1_install.py FM-1.fwsc            (the official V15 file: back to the stock firmware)
  fm1_install.py --info [--unit A|B | --flash-id HEX | --port NAME]

WHICH UNIT. The ports are found and paired by measurement and the units are told apart by the id in their handshake
reply (tools/fm1_ident.py: product, flash JEDEC id, unit serial), never by port name: on Windows two units are both
"WZ FM-1", the ports are renumbered at every restart, and the GS Wavetable synth takes an output slot. With one FM-1
connected, nothing needs to be given. With more, say which: --unit A|B (the roles file: tools/hwtest/roles.json, else
roles.example.json next to it, or --roles FILE), --flash-id HEX (6 digits, e.g. 856014), or --port NAME (part of a
port name; the identity is still checked). More than one unit matching, or a match that cannot be told apart, is
refused before anything is sent. After the restart the same unit is found again by its id, whatever its ports are
called now, and its product and id are checked; no other unit is ever looked at. A unit running a firmware that
reports no id (before 2026-12) is found again by elimination, only when every other unit has an id.

If the FM-1 is still in update mode (an earlier install was cut off), the install finishes the write. Needs
python-rtmidi (pip install python-rtmidi); on Windows the built-in winmm is used without it.

Exit codes: 0 done, 1 cancelled or other error, 2 bad arguments or package,
3 FM-1 not found, 4 connection lost or the device stopped, 5 timeout (no
loader / no restart), 6 wrong model, or another identity after the install,
or the restarted unit cannot be told from another, 7 more than one unit matches (say which).
"""
import argparse
import hashlib
import os
import queue
import re
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fm1_ident as ID  # noqa: E402
from fm1_ident import HS_QUERY, Identity, pack7, parse_identity, unpack7  # noqa: E402,F401

UPGRADE = bytes([0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7])
FINISH_CHECK, FINISH_WRITE = 0xE0000000, 0xF0000000
MAXDATA = 512
BLOCKS, BLK, KEEP = 20, 0x30, 0x2F
LOADER_MARK = b"FELUCCA-LOADER-1"
# the unmodified official FM-1 V15 (FM-1.fwsc from M-VAVE): returning to it is allowed without --force,
# as the web installer's "Return to official V15" (web/fm1pkg.js validateStockPackage)
STOCK_V15_SHA256 = "db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a"
PORT_RE = ID.MATCH   # never probe other gear
# (the app's USB name: "WZ FM-1" since 1.3.0 ("WZ FM-1 8ch" with USB AUDIO 10 CH); before: "Hortator"; older firmware:
# "Felucca"; the update loader: "Felucca Update". "WZ FM-1" holds "fm-1".)
HERE = Path(__file__).resolve().parent
ROLES_FILES = [HERE / "hwtest" / "roles.json", HERE / "hwtest" / "roles.example.json"]

# seconds; the tests shorten them
DELAY = {"open": 0.3, "start": 2.0, "reply": 0.01, "loader": 3.0, "reboot": 3.0, "retry": 1.0,
         "poll": 1.0, "hs": 1.0, "idle_check": 8.0, "idle_write": 180.0,
         "wait_loader": 30.0, "wait_reboot": 40.0}

EXIT = {"usage": 2, "badpkg": 2, "notfound": 3, "model": 6, "lost": 4, "stopped": 4, "badreq": 4,
        "noloader": 5, "noreturn": 5, "mismatch": 6, "unverified": 6, "ambiguous": 7}


class InstallError(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


# ------------------------------------------------------------ wire format ---

def response(addr, data, fl=0):
    n = len(data)
    body = bytearray([0x00, 0x59, 0x30, (n + 8) & 0xFF, ((n + 8) >> 8) & 0xFF, 0, fl])
    body += addr.to_bytes(4, "little") + bytes([n & 0xFF, (n >> 8) & 0xFF, 0]) + bytes(data)
    body.append(~sum(body[6:]) & 0xFF)
    return b"\xF0" + pack7(body) + b"\xF7"


def parse_request(pkt):
    """-> (flags, addr, len) or None"""
    if len(pkt) < 2 or pkt[0] != 0xF0 or pkt[-1] != 0xF7:
        return None
    u = unpack7(pkt[1:-1])
    if len(u) != 15 or u[:3] != b"\x00\x59\x30" or ~sum(u[6:14]) & 0xFF != u[14]:
        return None
    return u[6], int.from_bytes(u[7:11], "little"), int.from_bytes(u[11:14], "little")


# (parse_identity and Identity: tools/fm1_ident.py. The reply's product string ends at the first NUL; what follows it,
# the flash id of WZ Trapez and of Hortator since the `ident` build, is the unit id.)


# --------------------------------------------------------------- package ---

def product_of(raw):
    """the package identity ("FM-1_906"): one marker byte after each of the first 20 blocks"""
    if len(raw) < BLOCKS * BLK:
        raise InstallError("badpkg", "not an FM-1 package (too short)")
    return "".join(chr((m - i - 1) & 0xFF) for i in range(BLOCKS) if (m := raw[i * BLK + KEEP]) != 0x7D)


def logical_image(raw):
    """the image the device reads during an update: the package without the 20 marker bytes"""
    out = bytearray()
    for i in range(BLOCKS):
        out += raw[i * BLK:i * BLK + KEEP]
    return bytes(out + raw[BLOCKS * BLK:])


def model_of(text):
    return text.split("_")[0].removeprefix("ota-")


# ------------------------------------------------------------------ MIDI ---

class Link:
    """one opened MIDI in/out pair (by index, from a measured Found) with a SysEx queue"""

    def __init__(self, midi, found):
        self.midi, self.name = midi, found.in_name
        self.q = queue.Queue()
        self.handle = midi.open(found.in_index, found.out_index, lambda s: self.q.put(bytes(s)))
        self.count = midi.ports()[0].count(found.in_name)
        time.sleep(DELAY["open"])   # CoreMIDI may drop a message sent just after opening

    @property
    def lost(self):
        """a port of this name left (the unit unplugged or restarted)"""
        return self.midi.ports()[0].count(self.name) < self.count

    def send(self, pkt):
        try:
            self.midi.send(self.handle, pkt)
            return True
        except Exception:
            return False

    def read(self, timeout):
        try:
            return self.q.get(timeout=max(timeout, 0))
        except queue.Empty:
            return None

    def drain(self):
        while not self.q.empty():
            self.q.get_nowait()

    def close(self):
        try:
            self.midi.close(self.handle)
        except Exception:
            pass


def default_backend():
    try:
        import linkdiag
        return linkdiag.backend("auto")
    except (ImportError, SystemExit, OSError):
        raise InstallError("usage", "needs python-rtmidi (pip install python-rtmidi), or Windows (winmm)")


# --------------------------------------------------------------- updater ---

class Device:
    def __init__(self, link, found):
        self.link, self.found = link, found
        self.id, self.name = found.identity, found.in_name


def handshake(link, tries=3):
    link.drain()
    for _ in range(tries):
        if not link.send(HS_QUERY):
            return None
        end = time.monotonic() + DELAY["hs"]
        while (left := end - time.monotonic()) > 0:
            p = link.read(left)
            if p is None:
                break
            ident = parse_identity(p)
            if ident:
                return ident
    return None


def describe(f):
    i = f.identity
    bits = [i.text] + ([f"flash {i.flash_id}"] if i.flash_id else []) + ([f"serial {i.serial}"] if i.serial else [])
    return "  ".join(bits) + ("" if i.id.known or i.loader else "  (no id: an older firmware)")


class Updater:
    def __init__(self, midi, port=None, log=lambda m: None):
        self.midi, self.port, self.log = midi, port, log
        self.others = []        # the ids of the other units seen before the install: never taken for this one
        self.match = re.compile(ID.MATCH.pattern + "|" + re.escape(port), re.I) if port else ID.MATCH

    def discover(self):
        """[Found]: every FM-1 port pair that answers the handshake, paired by measurement (fm1_ident.discover)"""
        return ID.discover(self.midi, self.match, self.log, timeout=DELAY["hs"], tries=2)

    def open(self, found):
        """a Device on that pair, after the handshake on the opened ports said the same thing again (the numbers may have moved
        since the listing); None when it did not"""
        try:
            link = Link(self.midi, found)
        except Exception:
            return None
        ident = handshake(link, 2)
        if ident is None or ident.text != found.identity.text or ID.same_unit(ident.id, found.identity.id) is False:
            link.close()
            return None
        return Device(link, found._replace(identity=ident))

    def wait_loader(self, secs):
        """the one unit in update mode (the loader reports no id: it is the only unit in that mode)"""
        end = time.monotonic() + secs
        while time.monotonic() < end:
            loaders = [f for f in self.discover() if f.identity.loader]
            if len(loaders) > 1:
                raise InstallError("ambiguous", f"{len(loaders)} units are in update mode: " + "; ".join(f.in_name for f in loaders)
                                   + ". Replug the other one (or finish its update first)")
            if loaders and (dev := self.open(loaders[0])):
                return dev
            time.sleep(DELAY["retry"])
        return None

    def serve(self, link, image, finish, idle, progress):
        """answer read requests until the device asks for `finish`; -> (served, finished, lost)"""
        served, last = 0, time.monotonic()
        while True:
            pkt = link.read(DELAY["poll"])
            if pkt is None:
                if link.lost:
                    return served, False, True
                if time.monotonic() - last > idle:
                    return served, False, False
                continue
            r = parse_request(pkt)
            if not r:
                continue
            fl, addr, n = r
            last = time.monotonic()
            if addr in (FINISH_CHECK, FINISH_WRITE):
                link.send(response(addr, b"success\0"))
                if addr == finish:
                    return served, True, False
                continue
            if n > MAXDATA or addr + n > len(image):
                raise InstallError("badreq", f"the device asked for {addr:#x}+{n}, outside the package")
            time.sleep(DELAY["reply"])
            if not link.send(response(addr, image[addr:addr + n], fl)):
                return served, False, True
            served += 1
            progress(served, addr + n)

    def check(self, dev, image, step):
        """step 1: the running firmware checks the package and starts the loader"""
        step("start", dev.id.text)
        dev.link.send(UPGRADE)
        time.sleep(DELAY["start"])
        served, finished, lost = self.serve(dev.link, image, FINISH_CHECK, DELAY["idle_check"],
                                            lambda k, end: step("check", k))
        dev.link.close()
        if not finished:
            raise InstallError("lost" if lost else "stopped",
                               f"the FM-1 {'was disconnected' if lost else 'stopped answering'} after "
                               f"{served} requests; nothing was written")
        step("loader")
        time.sleep(DELAY["loader"])
        ota = self.wait_loader(DELAY["wait_loader"])
        if not ota:
            raise InstallError("noloader", "the update loader did not appear. Replug the USB cable and "
                                           "run the install again: the FM-1 stays in update mode until it is done")
        return ota

    def write(self, ota, image, step):
        """step 2: the loader reads and writes the whole package, then restarts"""
        step("write", 0)
        ota.link.send(UPGRADE)
        time.sleep(DELAY["start"])
        served, finished, lost = self.serve(ota.link, image, FINISH_WRITE, DELAY["idle_write"],
                                            lambda k, end: step("write", min(99, end * 100 // len(image))))
        ota.link.close()
        if not finished:
            raise InstallError("lost" if lost else "stopped",
                               f"the loader {'was disconnected' if lost else 'stopped answering'} after "
                               f"{served} requests. Replug the USB cable and run the install again to finish")
        step("write", 100)

    def verify(self, product, target, step):
        """the restarted unit, found by its id (target: UnitId from before the install); only it is looked at"""
        step("reboot")
        time.sleep(DELAY["reboot"])
        try:
            back = ID.find_again(self.midi, target, others=self.others, accept=lambda i: not i.loader,
                                 wait=DELAY["wait_reboot"], poll=DELAY["retry"], match=self.match, log=self.log,
                                 timeout=DELAY["hs"], tries=2)
        except ID.Ambiguous as e:
            raise InstallError("ambiguous", f"written, but the restarted unit cannot be told from another: {e}")
        except ID.IdentError as e:
            raise InstallError("unverified", f"written, but the restarted unit cannot be identified: {e}. "
                                             "Check with --info that the right unit runs the new firmware")
        if not back:
            raise InstallError("noreturn", f"the FM-1 ({target}) did not come back: power-cycle it")
        if back.identity.text != product:
            raise InstallError("mismatch", f"written, but the FM-1 ({back.identity.id}) reports {back.identity.text} "
                                           f"(expected {product})")
        step("done", back.identity.text + (f"  ({back.identity.id})" if back.identity.id.known else ""))
        return back.identity.text

    def install(self, dev, image, product, step=lambda *a: None):
        """running firmware -> loader -> new firmware; dev from open(). A device already in update mode only needs
        the write. self.others must hold the ids of the other units (run() sets it)."""
        if model_of(dev.id.text) != model_of(product):
            dev.link.close()
            raise InstallError("model", f"the device is {dev.id.text}, the package is for {product}")
        target = dev.id.id
        ota = dev if dev.id.loader else self.check(dev, image, step)
        self.write(ota, image, step)
        return self.verify(product, target, step)


# ------------------------------------------------------------------- CLI ---

def load_package(path, force):
    try:
        raw = open(path, "rb").read()
    except OSError as e:
        raise InstallError("badpkg", f"cannot read {path}: {e.strerror}")
    product = product_of(raw)
    if not re.fullmatch(r"[^_]+_\d+", product):
        raise InstallError("badpkg", f"{path}: not an FM-1 package (identity {product!r})")
    official = hashlib.sha256(raw).hexdigest() == STOCK_V15_SHA256
    if LOADER_MARK not in raw and not official and not force:
        raise InstallError("badpkg", f"{path}: no Felucca update loader in this package; only Felucca's own "
                                     "packages and the unmodified official V15 (FM-1.fwsc) are installed "
                                     "(--force overrides)")
    return product, logical_image(raw)


def not_found(up, what=None):
    names = up.midi.ports()[0]
    where = what or (f"no MIDI port matching {up.port!r} answered" if up.port else "FM-1 not found")
    return InstallError("notfound", f"{where} (USB data cable? another app using it?)"
                        f"\n  MIDI inputs: {', '.join(names) if names else '(none)'}")


class Progress:
    def __init__(self, out):
        self.out, self.line = out, False

    def __call__(self, k, a=None):
        if k == "check":
            self.put(f"checking the package ({a} reads)")
        elif k == "write":
            self.put(f"writing {a:3d}%")
        else:
            self.end()
            msg = {"start": f"starting the update on {a}", "loader": "switching to update mode",
                   "reboot": "restarting", "done": f"done: the FM-1 runs {a}"}[k]
            print(msg, file=self.out, flush=True)

    def put(self, s):
        print(f"\r{s}\033[K", end="", file=self.out, flush=True)
        self.line = True

    def end(self):
        if self.line:
            print(file=self.out, flush=True)
            self.line = False


def roles_for(a):
    path = a.roles or os.environ.get("FM1_ROLES") or next((p for p in ROLES_FILES if p.exists()), None)
    if a.unit and not path:
        raise InstallError("usage", f"--unit needs a roles file (--roles FILE, or {ROLES_FILES[0]})")
    if a.roles and not Path(a.roles).exists():
        raise InstallError("usage", f"roles file {a.roles} not found")
    return ID.load_roles(path)


def pick(found, a, roles, up):
    """the one unit the install or --info is for; InstallError (never a guess) when none or more than one"""
    if a.port:
        found = [f for f in found if a.port.lower() in f.in_name.lower()]      # the input's name, as before
    if not found:
        raise not_found(up)
    try:
        if a.unit:
            return ID.select(found, role=a.unit, roles=roles)
        if a.flash_id:
            return ID.select(found, flash_id=a.flash_id)
    except ID.Ambiguous as e:
        raise InstallError("ambiguous", f"{e}; nothing was sent")
    except ID.IdentError as e:
        raise InstallError("notfound", str(e))
    except ValueError as e:
        raise InstallError("usage", f"--flash-id: {e}")
    if len(found) > 1:
        raise InstallError("ambiguous", f"{len(found)} FM-1s answered; say which one (--unit A|B, --flash-id HEX or --port NAME). "
                                        "Nothing was sent:\n  " + "\n  ".join(f"{describe(f)}  port {f.in_name!r}" for f in found))
    return found[0]


def preflight(target, found):
    """refuse, before anything is written, what could not be checked afterwards"""
    others = [f for f in found if f is not target]
    if not target.identity.loader and any(f.identity.loader for f in others):
        raise InstallError("ambiguous", "another unit is in update mode (an update that was cut off): the loader that "
                                        "appears could not be told from it. Finish or replug that unit first")
    if not target.identity.id.known and not target.identity.loader and any(not f.identity.id.known for f in others):
        raise InstallError("ambiguous", "this unit and another report no id (an older firmware): after the restart they could "
                                        "not be told apart. Install the ident build on one first, or unplug the other unit")
    return [f.identity.id for f in others]


def run(a, midi, out, ask):
    up = Updater(midi, a.port)
    roles = roles_for(a) if a.unit else None
    if a.info:
        found = up.discover()
        if not found:
            raise not_found(up)
        if a.unit or a.flash_id or a.port:
            found = [pick(found, a, roles, up)]
        for f in found:
            mode = "update loader (update not finished)" if f.identity.loader else "running"
            role = ""
            if not roles and any(ROLES_FILES[k].exists() for k in range(2)):
                roles = ID.load_roles(next(p for p in ROLES_FILES if p.exists()))
            if roles and roles.table:
                r, _ = roles.role_of(f.identity.id)
                role = f"  role {r}" if r else ""
            print(f"{describe(f)}  [{mode}]{role}  port: {f.in_name}", file=out)
        return 0
    product, image = load_package(a.package, a.force)
    print(f"package: {product}  ({a.package})", file=out)
    found = up.discover()
    if not found:
        raise not_found(up)
    target = pick(found, a, roles, up)
    up.others = preflight(target, found)
    print(f"device:  {describe(target)}  ({target.in_name})"
          + ("  in update mode: the write will be finished" if target.identity.loader else "")
          + (f"  [{len(found)} units connected]" if len(found) > 1 else ""), file=out)
    if model_of(target.identity.text) != model_of(product):
        raise InstallError("model", f"the device is {target.identity.text}, the package is for {product}")
    if not a.yes and not ask("Install? Do not unplug the FM-1 while writing. [y/N] "):
        print("cancelled", file=out)
        return 1
    dev = up.open(target)
    if not dev:
        raise InstallError("lost", "the unit's ports changed while starting (replugged?); nothing was sent. Run again")
    prog = Progress(out)
    try:
        up.install(dev, image, product, prog)
    finally:
        prog.end()
    record_install(a.package, target)
    return 0


def record_install(package, target):
    """one line in installed.jsonl next to the package: which unit runs which package (its sha256), for
    tools/fm1_crash.py to find the ELF stored next to it (tools/wz_store.py). A folder that cannot be written is skipped."""
    import json
    p = Path(package).resolve()
    try:
        rec = {"time": time.strftime("%Y-%m-%dT%H:%M:%S"), "flash_id": target.identity.flash_id,
               "serial": target.identity.serial, "package": p.name, "sha256": hashlib.sha256(p.read_bytes()).hexdigest()}
        with open(p.parent / "installed.jsonl", "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(rec) + "\n")
    except OSError:
        pass


def ask_tty(prompt):
    try:
        return input(prompt).strip().lower() in ("y", "yes")
    except EOFError:
        return False


def main(argv=None, backend=None, out=sys.stdout, ask=ask_tty):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("package", nargs="?", help="Felucca package (.fwsc)")
    ap.add_argument("--info", action="store_true", help="print the identity of the connected FM-1s")
    which = ap.add_mutually_exclusive_group()
    which.add_argument("--unit", choices=("A", "B"), help="the unit with this role in the roles file")
    which.add_argument("--flash-id", metavar="HEX", help="the unit with this flash JEDEC id (6 hex digits, e.g. 856014)")
    ap.add_argument("--roles", metavar="FILE", help="roles file (JSON; default tools/hwtest/roles.json)")
    ap.add_argument("--port", metavar="NAME", help="MIDI port to use (part of its name); the identity is still checked")
    ap.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    ap.add_argument("--force", action="store_true", help="install a package without the Felucca loader marker")
    a = ap.parse_args(argv)
    if bool(a.info) == bool(a.package):
        ap.error("give a PACKAGE.fwsc or --info")
    try:
        return run(a, backend or default_backend(), out, ask)
    except InstallError as e:
        print(f"error: {e}", file=sys.stderr)
        return EXIT.get(e.code, 1)
    except KeyboardInterrupt:
        print("\ninterrupted: if the FM-1 is in update mode, run the install again to finish", file=sys.stderr)
        return 130


if __name__ == "__main__":
    sys.exit(main())
