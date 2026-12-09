# SPDX-License-Identifier: GPL-3.0-only
"""The scratch slot (--scratch-slot A|B|C|D, required, no default). The tests that edit the project (knobs, steps, locks,
arpeggiator settings) do it on that slot and nowhere else, and give it back as they found it:

  prepare()  refuses when any other slot has unsaved changes (cueing C away from it would park them), or when C itself
             has unsaved changes (they would be lost; --discard-scratch-edits accepts that). Then it backs up C's flash
             record, lock bank and variations (BACKUP_LIST, BACKUP_GET, CRC-32 checked) into the log folder, and cues C
             (stopped: the switch happens at once, nothing sounds).
  finish()   (always, in a finally) puts the three objects back by RESTORE when C's flash copy differs or C shows
             unsaved changes. RESTORE reloads the loaded slot, so live edits go too. The result is read back and
             compared by CRC-32.

No test ever sends SAVE; the only flash write is this RESTORE of the scratch slot's own backup (or `seed-c`, which the
operator asks for, into an empty scratch slot only). The other three slots are never written: their record / lock / variation
hashes (CRC-32 of the backup list) are read before the first write and again at the end, and a difference fails the run.
An empty scratch slot cannot be cued ("SLOT x EMPTY"): the test then stops with a message, and
`run.py seed-c --scratch-slot X --from Y` copies a project into it."""
import hashlib
import json
import time
from pathlib import Path

import edproto
import units as U


class ScratchError(RuntimeError):
    pass


SLOTS = "ABCD"


def slot_index(letter):
    """'A'..'D' -> 0..3; ValueError for anything else (there is no default scratch slot)"""
    if not isinstance(letter, str) or letter.upper() not in tuple(SLOTS):
        raise ValueError(f"--scratch-slot must be one of A B C D, not {letter!r}")
    return SLOTS.index(letter.upper())


def slot_hashes(u, only=None):
    """{'A': [(present, size, crc) x 3], ...}: the record / lock bank / variations of each slot as the unit lists them (the CRC-32
    is the unit's own, over the object). only: a set of slot indices (default all four)."""
    lst = u.backup_list()
    return {SLOTS[k]: [(lst[o].present, lst[o].size, lst[o].crc) for o in edproto.objs_of_slot(k)]
            for k in range(4) if only is None or k in only}


def require_scratch(args, writes):
    """the run's scratch slot index, or SystemExit-style ScratchError when a test that writes a slot has none. The
    old --discard-c-edits implies C."""
    letter = getattr(args, "scratch_slot", None)
    if getattr(args, "discard_c_edits", False):
        if letter and letter.upper() != "C":
            raise ScratchError(f"--discard-c-edits means slot C, --scratch-slot says {letter}; use --discard-scratch-edits")
        letter = letter or "C"
    if not letter:
        if writes:
            raise ScratchError("this test writes a project slot and has no default: give --scratch-slot A|B|C|D "
                               "(the slot you do not mind losing; it is backed up first and restored afterwards)")
        return None
    return slot_index(letter)


class ScratchSlot:
    def __init__(self, unit, folder, log=print, discard_edits=False, slot=None):
        if slot is None:
            raise ScratchError("no scratch slot given")
        self.u, self.log, self.discard, self.slot = unit, log, discard_edits, slot
        self.name = SLOTS[slot]
        self.folder = Path(folder) / f"slot{self.name}-{unit.role}-{time.strftime('%Y%m%d-%H%M%S')}"
        self.saved = None            # [record, locks, vars] bytes, b"" for an absent part; None: the slot was empty
        self.entries = None
        self.others_before = None
        self.prepared = False
        self.before = None           # the slot (0..3) that was loaded before this run touched the unit; None: nothing loaded

    def prepare(self, load=True):
        u, n = self.u, self.name
        if u.stop_if_playing().seq:                 # stops only playback this run started
            raise ScratchError(f"{u.name}: playing, and not started by this run; not touching it")
        st = u.state()
        self.before = st["slot"] if st["slot"] in (0, 1, 2, 3) else None
        if st["noflash"]:
            raise ScratchError(f"{u.name}: no flash this boot (NOFLASH): backup and restore are refused")
        if st["restoring"]:
            raise ScratchError(f"{u.name}: a restore is running")
        other = st["dirty"] & ~(1 << self.slot) & 0x0F
        if other:
            slots = "".join(SLOTS[i] for i in range(4) if other >> i & 1)
            raise ScratchError(f"{u.name}: slot(s) {slots} have unsaved changes; save or discard them on the unit first")
        if st["dirty"] >> self.slot & 1 and not self.discard:
            raise ScratchError(f"{u.name}: slot {n} has unsaved changes (--discard-scratch-edits to drop them)")
        self.others_before = slot_hashes(u, set(range(4)) - {self.slot})          # before the first write
        lst = u.backup_list()
        objs = edproto.objs_of_slot(self.slot)
        self.entries = [lst[o] for o in objs]
        digest = None
        if not self.entries[0].present:
            self.saved = None
            self.log(f"{u.name}: slot {n} is empty: nothing to back up")
        else:
            self.saved = [u.backup_read(e) if e.present else b"" for e in self.entries]
            self.folder.mkdir(parents=True, exist_ok=True)
            for name, data in zip(("record", "locks", "vars"), self.saved):
                (self.folder / f"{name}.bin").write_bytes(data)
            digest = hashlib.sha256(b"".join(len(p).to_bytes(4, "little") + p for p in self.saved)).hexdigest()
            (self.folder / "meta.json").write_text(json.dumps(
                {"unit": u.role, "slot": n, "radio": u.ident.get("mac"), "sha256": digest,
                 "others": {k: [list(t) for t in v] for k, v in self.others_before.items()},
                 "objects": [e._asdict() for e in self.entries]}, indent=1))
            self.log(f"{u.name}: scratch slot {n} backed up to {self.folder} ({[len(p) for p in self.saved]} B) sha256 {digest}")
        self.prepared = True
        if load:
            self.load()
        return {"slot": n, "was_loaded": SLOTS[self.before] if self.before is not None else None,
                "backup": str(self.folder) if self.saved else None, "empty": self.saved is None,
                "sha256": digest, "crc": [e.crc for e in self.entries],
                "sizes": [len(p) for p in self.saved] if self.saved else None,
                "others_before": {k: [list(t) for t in v] for k, v in self.others_before.items()}}

    def load(self):
        """load the scratch slot (stopped: at once). Another slot loaded (the owner's C): the editor's CUE, which files the
        outgoing slot's live state in RAM only. NOTHING loaded (state slot 127): CUE is refused (SAVE TO A SLOT FIRST), so the
        panel's PROJECT > LOAD is used; that replaces the unit's unsaved working project, so it needs --discard-scratch-edits.
        An empty slot is refused by the unit; say so."""
        u, n = self.u, self.name
        st = u.state()
        if st["slot"] == self.slot:
            return st
        if st["playing"]:
            raise ScratchError(f"{u.name}: playing; refusing to cue")
        if st["slot"] not in (0, 1, 2, 3):
            if self.saved is None:
                raise ScratchError(f"{u.name}: slot {n} is empty; copy a project into it: run.py seed-c --scratch-slot {n} --from X")
            if not self.discard:
                raise ScratchError(f"{u.name}: no project is loaded; loading slot {n} replaces its unsaved working project "
                                   f"(--discard-scratch-edits to allow it)")
            self.log(f"{u.name}: no project loaded; loading scratch slot {n} from the panel (PROJECT > LOAD)")
            try:
                st = u.load_slot_panel(self.slot, discard=True)
            except RuntimeError as e:
                raise ScratchError(str(e)) from e
            if st["slot"] != self.slot:
                raise ScratchError(f"{u.name}: panel LOAD {n} left slot {st['slot']} loaded")
            return st
        try:
            r = u.ed(*edproto.req_cue(0, self.slot))
        except U.EdError as e:
            if e.rc == 2 and e.detail == 4:
                raise ScratchError(f"{u.name}: slot {n} is empty; copy a project into it: run.py seed-c --scratch-slot {n} --from X") from e
            raise
        st = edproto.parse_cue(r.body)["state"]
        if st["slot"] != self.slot:
            raise ScratchError(f"{u.name}: CUE {n} left slot {st['slot']} loaded")
        return st

    def give_back_loaded(self):
        """after the scratch slot is restored: load again what was loaded before (CUE, never a write). Nothing loaded before
        cannot be undone from the protocol: the scratch slot stays loaded. Returns the log record."""
        u, n = self.u, self.name
        if self.before is None:
            return {"loaded_after": n, "loaded_before": None, "note": "nothing was loaded before; scratch slot left loaded"}
        if self.before == self.slot:
            return {"loaded_after": n, "loaded_before": n}
        b = SLOTS[self.before]
        try:
            u.stop_if_playing()
            if u.state()["slot"] == self.before:
                return {"loaded_after": b, "loaded_before": b}
            if not u.backup_list()[edproto.objs_of_slot(self.before)[0]].present:
                return {"loaded_after": n, "loaded_before": b, "note": f"slot {b} is empty now; scratch slot left loaded"}
            st = edproto.parse_cue(u.ed(*edproto.req_cue(0, self.before)).body)["state"]
            if st["slot"] != self.before:
                return {"loaded_after": SLOTS[st["slot"]] if st["slot"] in (0, 1, 2, 3) else None, "loaded_before": b,
                        "note": f"CUE {b} left slot {st['slot']} loaded"}
            return {"loaded_after": b, "loaded_before": b, "restored_loaded": True}
        except Exception as e:
            return {"loaded_after": n, "loaded_before": b, "note": f"could not load {b} again ({type(e).__name__}: {e}); "
                                                                    f"scratch slot left loaded"}

    def others_check(self):
        """(unchanged, {slot: (before, after)} of the ones that differ): the other three slots, read now"""
        now = slot_hashes(self.u, set(range(4)) - {self.slot})
        diff = {k: (self.others_before[k], now[k]) for k in now if now[k] != self.others_before[k]}
        return not diff, diff

    def finish(self):
        """give the scratch slot back. Returns the log record: {'action', 'others_unchanged', ...}"""
        if not self.prepared:
            return {"action": "none (not prepared)", "others_unchanged": True}
        u = self.u
        try:
            u.stop_if_playing()
            st = u.state()
            now = [u.backup_list()[o] for o in edproto.objs_of_slot(self.slot)]
            dirty = bool(st["dirty"] >> self.slot & 1)
            if self.saved is None:
                rec = {"action": f"none: {self.name} was empty", "dirty_now": dirty}
            else:
                same = [(a.present, a.size, a.crc) == (b.present, b.size, b.crc) for a, b in zip(self.entries, now)]
                if all(same) and not dirty:
                    rec = {"action": "unchanged", "dirty_now": False}
                else:
                    self.log(f"{u.name}: restoring slot {self.name} (flash same {same}, unsaved edits {dirty})")
                    u.restore_project(self.slot, self.saved)
                    after = [u.backup_list()[o] for o in edproto.objs_of_slot(self.slot)]
                    ok = all((a.present, a.size, a.crc) == (b.present, b.size, b.crc) for a, b in zip(self.entries, after))
                    rec = {"action": "restored", "verified": ok, "dirty_before": dirty, "flash_same_before": same,
                           "crc_before": [e.crc for e in self.entries], "crc_after": [e.crc for e in after]}
            rec.update(self.give_back_loaded())
            if rec.get("note"):
                self.log(f"{u.name}: {rec['note']}")
            unchanged, diff = self.others_check()
            rec["others_unchanged"] = unchanged
            if not unchanged:
                rec["others_changed"] = {k: [list(map(list, v[0])), list(map(list, v[1]))] for k, v in diff.items()}
            return rec
        except Exception as e:                      # never raise out of a cleanup; the backup files are on disk
            return {"action": "FAILED", "error": f"{type(e).__name__}: {e}", "backup": str(self.folder),
                    "others_unchanged": None}


SlotC = ScratchSlot            # the name before --scratch-slot


def seed(unit, src_slot, log=print, dest_slot=None):
    """run.py seed-c: copy slot src_slot's project (flash copy) into the scratch slot dest_slot when it is empty. Never
    overwrites, never writes another slot."""
    if dest_slot is None:
        raise ScratchError("no scratch slot given (--scratch-slot)")
    if dest_slot == src_slot:
        raise ScratchError("the source and the scratch slot are the same; --from takes any other slot")
    if unit.stop_if_playing().seq:
        raise ScratchError(f"{unit.name}: playing, and not started by this run; not touching it")
    lst = unit.backup_list()
    cobjs = edproto.objs_of_slot(dest_slot)
    if lst[cobjs[0]].present:
        raise ScratchError(f"{unit.name}: slot {SLOTS[dest_slot]} already holds a project; not touching it")
    sobjs = edproto.objs_of_slot(src_slot)
    if not lst[sobjs[0]].present:
        raise ScratchError(f"{unit.name}: slot {'ABCD'[src_slot]} is empty too")
    before = slot_hashes(unit, set(range(4)) - {dest_slot})
    parts = [unit.backup_read(lst[o]) if lst[o].present else b"" for o in sobjs]
    unit.restore_project(dest_slot, parts)
    if slot_hashes(unit, set(range(4)) - {dest_slot}) != before:
        raise ScratchError(f"{unit.name}: another slot changed while seeding (not expected)")
    log(f"{unit.name}: slot {SLOTS[src_slot]} copied into empty slot {SLOTS[dest_slot]}")
