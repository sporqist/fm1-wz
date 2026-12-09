# Vector fault: TIMER5 entry on a corrupted VEC[63] (2026-12-09)

## What the records say

Seven crash records since 2026-12-08, both units, several builds: CPU exception (vector 1) with the PC at the TIMER5
handler's offset and wrong high bits. `isr_timer5` is at 0x0200046e; the faulting PCs were 0x0000046e (5 times, DBG_MSG
0x80000, invalid access), 0x0240046e and 0x02c0846e (DBG_MSG 0x1000, PC limit). RETS differs every time; every record is at
breadcrumb stage 9, page 37 (the main loop's 15 ms frame wait: `ui_input` and `ed_service`). The last one (B) was in
BACKUP_LIST: `edb_slot` → `edb_rec_ver` → `proj_hash`, an FNV-1a over a project record read straight from XIP flash.
lcd.c's vector scan (top byte of each entry only) found the table intact: for the five 0x0000046e cases that rules out a
stored 0x0000046e in VEC[63] at the time of the red screen; it cannot rule out 0x0240046e / 0x02c0846e.

## How vectors are set up

- The table is fixed at 0x01C7FE00 (128 words; SDK `hwi.h` ISR_ENTRY). pi32v2 has no vector base register (SDK `csfr.h`).
- `fm1_irq_init` (cstart) fills all 128 with fatal stubs; `main.c` attaches ALNK0 (audio) and TIMER5 (`timer5_start`, prio 4),
  then `fm1_guard_lock_top()` write-protects 0x01C7FD50..0x01C7FFFF against **CPU0** writes (DBG_MSG bit 13), then enables
  interrupts. TIMER5 is never attached again.
- At runtime only `core_irq_attach` writes the table: the BT/Wi-Fi libraries' `request_irq` (priority capped at 2) and the
  headphone SWI (vector 127). It unlocks the guard for the one store and locks it again.
- Not covered: peripheral (DMA) writes. The PRP write limit (`PRP_WR_LIMIT_EN`) is not armed.
- The flash driver switches XIP off (`fm1_flash.h` `fl_enter`/`fl_exit`) with interrupts off: `st_read` (256-byte windows,
  every project/backup read that goes through storage.c), erase, program, and the handshake's JEDEC read. `irq_restore` is an
  unconditional `csync; sti`, so a TIMER5 that became pending during the window is the first thing taken after it.
- No public pi32v2 / AC79 errata about interrupt vector fetch were found (web search, SDK headers and datasheets in the
  reference SDK).

## Hypotheses

| # | Hypothesis | For | Against | What the vecdiag build / soak tells |
|---|---|---|---|---|
| 1 | The vector read or the jump is corrupted in transit when the bus is busy with XIP: a cache-line refill from flash (proj_hash streams a whole record), or the SFC just switched back on after an SFC-off window | Last crash inside BACKUP_LIST's XIP hashing; stage 9 is where `ed_service` serves BACKUP_LIST/GET; low bits always right, high bits wrong both ways | The table is in SRAM, not XIP; RETS differs each time (not always one call site) | `vd_sfc_us` / kind at the fault; CACHE_CON / SFC_CON; soak phases `backup` vs `idle` |
| 2 | Electrical / timing margin on the core or SRAM (supply droop under radio load: Wi-Fi TX power 4, headphone extra packets) | Random bit errors in both directions, both units, several builds; the table read back intact afterwards | Always vector 63 and stage 9 (but TIMER5 is the 10 kHz vector and stage 9 is where the loop waits) | soak `linked` vs `idle`; `vd_radio` at the fault; supply registers already in R |
| 3 | Something writes VEC[63] and puts it back: a runtime attach with the guard open, or a DMA write into the top 512 bytes | The write guard covers CPU0 only; request_irq runs at runtime | TIMER5 is attached once at boot; a stored bad value would fault again within 100 us; no DBG bit 13 ever | The full comparison against the shadow at the fault (index, value read, value attached), VEC[63] raw, attach count/time, PRP write-limit and AXI ids |
| 4 | A core erratum in interrupt entry (taken right after `csync; sti`, during a multi-register push/pop, or nesting into ALNK0/BT) | Nothing rules it out; no errata are published | No direct evidence | ETM trace, PSR/ICFG in R; whether faults cluster right after SFC windows (`sfc_us` small) |

## The vecdiag build (branch `vecfault-diag`)

`firmware/src/vec_diag.c`, WZ_LINK_DIAG builds only, read-only: a shadow of the table (taken at the first main-loop pass,
updated by `core_irq_attach`), compared entry by entry at the fault (lcd.c's red-screen hook); VEC[63] raw; the time since the
last SFC-off window (µs, TIMER4) and since the last erase/program (ms); Wi-Fi role/link and headphone stream/media; runtime
attach count, last index and time; CACHE_CON, SFC_CON, AXI invalid-access ids, write-limit error counts and id; ICFG word 7.
The record (96 bytes) is kept over the reboot in the pool region's last 128 bytes (0x01C73F80, above `_pool_end`; .noinit is
full and app.ld is frozen), with a magic, the exception count it belongs to and a checksum. The reply's 'V' section carries it
and the live comparison (`tools/linkdiag.py` VFIELDS, `tools/fm1_crash.py` prints it). Costs 784 B of pool (560 B shadow and state)
the rest the longer reply; 592 B stay spare, so the diag package is built with `WZ_POOL_RESERVE=256`. App flash +1212 B (3732 B spare), .data+.bss unchanged.

## Soak

`python tools/hwtest/run.py soak-vec --scratch-slot A [--phase-minutes 60] [--phases idle,backup,linked,linked-backup]`
(docs/HWTEST.md): exceptions per hour per phase and unit, stopping a phase at 3 crashes, reads only.
