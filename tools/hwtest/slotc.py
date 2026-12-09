# SPDX-License-Identifier: GPL-3.0-only
"""Scratch slot C. The tests that edit the project (knobs, steps, locks, arpeggiator settings) do it on slot C and nowhere
else, and give it back as they found it:

  prepare()  refuses when any other slot has unsaved changes (cueing C away from it would park them), or when C itself
             has unsaved changes (they would be lost; --discard-c-edits accepts that). Then it backs up C's flash
             record, lock bank and variations (BACKUP_LIST, BACKUP_GET, CRC-32 checked) into the log folder, and cues C
             (stopped: the switch happens at once, nothing sounds).
  finish()   (always, in a finally) puts the three objects back by RESTORE when C's flash copy differs or C shows
             unsaved changes. RESTORE reloads the loaded slot, so live edits go too. The result is read back and
             compared by CRC-32.

No test ever sends SAVE; the only flash write is this RESTORE of C's own backup (or `seed-c`, which the operator
asks for, into an empty C only). Slots A, B and D are never written. An empty slot C cannot be cued ("SLOT C EMPTY"):
the test then stops with a message, and `hwtest.py seed-c --from A` copies a project into it."""
import json
import time
from pathlib import Path

import edproto
import units as U


class ScratchError(RuntimeError):
    pass


class SlotC:
    def __init__(self, unit, folder, log=print, discard_edits=False):
        self.u, self.log, self.discard = unit, log, discard_edits
        self.folder = Path(folder) / f"slotC-{unit.role}-{time.strftime('%Y%m%d-%H%M%S')}"
        self.saved = None            # [record, locks, vars] bytes, b"" for an absent part; None: C was empty
        self.entries = None
        self.prepared = False

    def prepare(self, load=True):
        u = self.u
        if u.stop_if_playing().seq:                 # stops only playback this run started
            raise ScratchError(f"{u.name}: playing, and not started by this run; not touching it")
        st = u.state()
        if st["noflash"]:
            raise ScratchError(f"{u.name}: no flash this boot (NOFLASH): backup and restore are refused")
        if st["restoring"]:
            raise ScratchError(f"{u.name}: a restore is running")
        other = st["dirty"] & ~(1 << edproto.SLOT_C) & 0x0F
        if other:
            slots = "".join("ABCD"[i] for i in range(4) if other >> i & 1)
            raise ScratchError(f"{u.name}: slot(s) {slots} have unsaved changes; save or discard them on the unit first")
        if st["dirty"] >> edproto.SLOT_C & 1 and not self.discard:
            raise ScratchError(f"{u.name}: slot C has unsaved changes (--discard-c-edits to drop them)")
        lst = u.backup_list()
        objs = edproto.objs_of_slot(edproto.SLOT_C)
        self.entries = [lst[o] for o in objs]
        if not self.entries[0].present:
            self.saved = None
            self.log(f"{u.name}: slot C is empty: nothing to back up")
        else:
            self.saved = [u.backup_read(e) if e.present else b"" for e in self.entries]
            self.folder.mkdir(parents=True, exist_ok=True)
            for name, data in zip(("record", "locks", "vars"), self.saved):
                (self.folder / f"{name}.bin").write_bytes(data)
            (self.folder / "meta.json").write_text(json.dumps(
                {"unit": u.role, "radio": u.ident.get("mac"), "objects": [e._asdict() for e in self.entries]}, indent=1))
            self.log(f"{u.name}: slot C backed up to {self.folder} ({[len(p) for p in self.saved]} B)")
        self.prepared = True
        if load:
            self.load()
        return {"backup": str(self.folder) if self.saved else None, "empty": self.saved is None,
                "sizes": [len(p) for p in self.saved] if self.saved else None}

    def load(self):
        """cue slot C (stopped: at once). An empty C is refused by the unit; say so."""
        u = self.u
        st = u.state()
        if st["slot"] == edproto.SLOT_C:
            return st
        if st["playing"]:
            raise ScratchError(f"{u.name}: playing; refusing to cue")
        try:
            r = u.ed(*edproto.req_cue(0, edproto.SLOT_C))
        except U.EdError as e:
            if e.rc == 2 and e.detail == 4:
                raise ScratchError(f"{u.name}: slot C is empty; copy a project into it: hwtest.py seed-c --from A") from e
            raise
        st = edproto.parse_cue(r.body)["state"]
        if st["slot"] != edproto.SLOT_C:
            raise ScratchError(f"{u.name}: CUE C left slot {st['slot']} loaded")
        return st

    def finish(self):
        """give C back. Returns the log record: {'action', ...}"""
        if not self.prepared:
            return {"action": "none (not prepared)"}
        u = self.u
        try:
            u.stop_if_playing()
            st = u.state()
            now = [u.backup_list()[o] for o in edproto.objs_of_slot(edproto.SLOT_C)]
            dirty = bool(st["dirty"] >> edproto.SLOT_C & 1)
            if self.saved is None:
                return {"action": "none: C was empty", "dirty_now": dirty}
            same = [(a.present, a.size, a.crc) == (b.present, b.size, b.crc) for a, b in zip(self.entries, now)]
            if all(same) and not dirty:
                return {"action": "unchanged", "dirty_now": False}
            self.log(f"{u.name}: restoring slot C (flash same {same}, unsaved edits {dirty})")
            u.restore_project(edproto.SLOT_C, self.saved)
            after = [u.backup_list()[o] for o in edproto.objs_of_slot(edproto.SLOT_C)]
            ok = all((a.present, a.size, a.crc) == (b.present, b.size, b.crc) for a, b in zip(self.entries, after))
            return {"action": "restored", "verified": ok, "dirty_before": dirty, "flash_same_before": same,
                    "crc_before": [e.crc for e in self.entries], "crc_after": [e.crc for e in after]}
        except Exception as e:                      # never raise out of a cleanup; the backup files are on disk
            return {"action": "FAILED", "error": f"{type(e).__name__}: {e}", "backup": str(self.folder)}


def seed(unit, src_slot, log=print):
    """hwtest.py seed-c: copy slot src_slot's project (flash copy) into slot C when C is empty. Never overwrites."""
    if unit.stop_if_playing().seq:
        raise ScratchError(f"{unit.name}: playing, and not started by this run; not touching it")
    lst = unit.backup_list()
    cobjs = edproto.objs_of_slot(edproto.SLOT_C)
    if lst[cobjs[0]].present:
        raise ScratchError(f"{unit.name}: slot C already holds a project; not touching it")
    sobjs = edproto.objs_of_slot(src_slot)
    if not lst[sobjs[0]].present:
        raise ScratchError(f"{unit.name}: slot {'ABCD'[src_slot]} is empty too")
    parts = [unit.backup_read(lst[o]) if lst[o].present else b"" for o in sobjs]
    unit.restore_project(edproto.SLOT_C, parts)
    log(f"{unit.name}: slot {'ABCD'[src_slot]} copied into empty slot C")
