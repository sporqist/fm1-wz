/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI: 2026 DEADACTIVE (Hortator, from fm1-lsdj 548ce73) */
/* App-only HAL for the BLE build (FELUCCA_BLE=1); the loader never includes it, and no frozen HAL file changes for it.
 * Two parts, picked by whether fm1_irq.h is already in (FM1_CRASH_MAGIC):
 *  - the core's unit (firmware/src/core_ble_api.c, after fm1_irq.h and fm1_guard.h):
 *      fm1_guard_stack_window(lo, hi)   move the EMU stack-limit window to [lo, hi] (the BLE task stacks)
 *      fm1_irq_unmask(n) / fm1_irq_is_masked(n)
 *  - the BLE unit (firmware/src/ble/ble.c), self-contained (no fm1_irq.h: it defines fm1_fault_c, one per image):
 *   fm1_clk_hz(which)      READ-ONLY decode of the clock tree: sys / hsb / lsb / sfc in Hz (registers and decode
 *                          from the AC79 SDK: asm/WL82.h, clock_hw.h, cpu.a clock.c clk_early_init)
 *   fm1_irq_off_save() / fm1_irq_restore(s)    nesting-safe cli / sti for the BT libraries' local_irq_* */
#pragma once
#include <stdint.h>
#ifndef BLE_CONSOLE                     /* 1 (default): the console's `ble` words and the diagnostics they print; 0: none
                                          * of them (a fit tool: docs/ble/PORTING.md; the serial logger then reads no BT
                                          * state) */
#define BLE_CONSOLE 1
#endif

#ifdef FM1_CRASH_MAGIC
/* PB5 reads low with a plug in the 3.5 mm jack. The jack switches the
 * speaker in hardware. Preserve the boot firmware's pin configuration. */
static inline int fm1_audio_jack_in(void) { return !(FM1_PR(FM1_PB, FM1_IN) & (1u << 5)); }

/* Test builds only (WZ_FORCE_LDO13, 2026-12-08): the boot stage of some units powers the 1.3 V rail from the DC-DC
 * converter (P3_ANA_CON0 bit 3, LDO bit 2 off), others from the LDO. Move it to the LDO at the same voltage: LDO on
 * first, then the DC-DC off (vendor p33.h LDO13_EN / DCDC13_EN). Interrupts off; not kept over a power cycle. */
static inline void fm1_ldo13_force(void)
{
    uint8_t c0 = fm1_p33_read(0x00u);
    volatile uint32_t d;
    fm1_p33_write(0x00u, (uint8_t)(c0 | 0x04u));
    for (d = 0; d < 20000u; d++)
        ;
    fm1_p33_write(0x00u, (uint8_t)((c0 | 0x04u) & ~0x08u));
}

/* WZ_RAILS_STOCK (default on since 2026-12-09; tools/build_headphone.py): the supply levels M-VAVE's own firmware sets before its radio starts,
 * VDC14 level 7 (1.60 V, P3_ANA_CON6 bits 0-2) and SYSVDD level 15 (1.38 V, the core and SRAM rail, P3_ANA_CON9 bits
 * 0-3), raised one level at a time with ~100 us between steps; never lowered. The boot loader leaves 3 and 11, where
 * values loaded into the PC come back with flipped bits while the radio transmits at higher power. Interrupts off. */
static inline void fm1_rail_step_up(uint32_t reg, uint32_t mask, uint32_t level)
{
    uint32_t v = fm1_p33_read(reg) & mask;
    volatile uint32_t d;
    while (v < level) {
        v++;
        fm1_p33_write(reg, (uint8_t)((fm1_p33_read(reg) & ~mask) | v));
        for (d = 0; d < 20000u; d++)
            ;
    }
}
static inline void fm1_rails_stock(void)
{
    fm1_rail_step_up(0x06u, 7u, 7u);
    fm1_rail_step_up(0x09u, 15u, 15u);
}

/* diagnostics (lcd.c lcd_vecscan): one entry of the interrupt vector table as it is now */
static inline uint32_t fm1_vec_read(uint32_t n) { return FM1_VEC[n & 127u]; }
/* diagnostics (vec_diag.c, the vector-fault record): read-only status words, nothing written. which: FM1_DIAG_* */
enum { FM1_DIAG_ICFG63, FM1_DIAG_CACHE_CON, FM1_DIAG_SFC_CON, FM1_DIAG_C0_WR_ERR, FM1_DIAG_PRP_WR_ERR, FM1_DIAG_PRP_WR_ID,
       FM1_DIAG_AXI_RD_INV, FM1_DIAG_AXI_WR_INV };
static inline uint32_t fm1_diag_reg(uint32_t which)
{
    switch (which) {
    case FM1_DIAG_ICFG63: return FM1_ICFG(63u);                              /* vectors 56..63: enable, priority */
    case FM1_DIAG_CACHE_CON: return *(volatile uint32_t *)0x1EEE008u;        /* b14 cache idle (fm1_flash.h) */
    case FM1_DIAG_SFC_CON: return *(volatile uint32_t *)0x40200u;            /* b31 busy, [11:8] read mode; 0: XIP off */
    /* the debug block (SDK csfr.h JL_TypeDef_corex2, read-only words d8, da, db, dc, dd) */
    case FM1_DIAG_C0_WR_ERR: return *(volatile uint32_t *)0x1EEE360u;        /* C0_WR_LIMIT_ERR_NUM */
    case FM1_DIAG_PRP_WR_ERR: return *(volatile uint32_t *)0x1EEE368u;       /* PRP_WR_LIMIT_ERR_NUM */
    case FM1_DIAG_PRP_WR_ID: return *(volatile uint32_t *)0x1EEE36Cu;        /* PRP_WR_LIMIT_ID */
    case FM1_DIAG_AXI_RD_INV: return *(volatile uint32_t *)0x1EEE370u;       /* AXI_RD_INV_ID */
    case FM1_DIAG_AXI_WR_INV: return *(volatile uint32_t *)0x1EEE374u;       /* AXI_WR_INV_ID */
    default: return 0;
    }
}

static inline uint32_t fm1_interrupted_pc(void)
{
    uint32_t pc;
    __asm__ volatile("%0 = reti" : "=r"(pc));
    return pc;
}

/* as fm1_guard_enable's stack part, with the window given: both SSP and USP */
static inline void fm1_guard_stack_window(uint32_t lo, uint32_t hi)
{
    fm1__dbg_unlock();
    FM1_EMU_CON &= ~(1u << 3);
    FM1_EMU_SSP_L = lo;
    FM1_EMU_SSP_H = hi;
    FM1_EMU_USP_L = lo;
    FM1_EMU_USP_H = hi;
    FM1_EMU_CON |= 1u << 3;
    fm1__dbg_lock();
}
static inline void fm1_irq_unmask(uint32_t n) { FM1_ICFG(n) |= 1u << ((n & 7u) * 4u); }       /* (prio kept) */
static inline uint32_t fm1_irq_is_masked(uint32_t n) { return !(FM1_ICFG(n) & (1u << ((n & 7u) * 4u))); }
#else

#define FM1B_SYS_DIV   (*(volatile const uint32_t *)0x10008u)
#define FM1B_CLK_CON2  (*(volatile const uint32_t *)0x10014u)
#define FM1B_PLL_CON0  (*(volatile const uint32_t *)0x119A0u)
#define FM1B_PLL2_CON0 (*(volatile const uint32_t *)0x119A8u)
#define FM1B_PLL2_CON1 (*(volatile const uint32_t *)0x119ACu)
#define FM1B_HUSB_CON0 (*(volatile const uint32_t *)0x16A00u)
#define FM1B_SFC_BAUD  (*(volatile const uint32_t *)0x40204u)

/* the 24 MHz tick counter (TIMER4, fm1_time.h), always inlined: the RAM-run delays during the radio calibration
 * must not call into XIP */
static inline __attribute__((always_inline)) uint32_t fm1_ble_ticks(void) { return *(volatile uint32_t *)0x10804u; }

/* one nop, for the counted delay loops (the compiler must not drop or merge them) */
static inline __attribute__((always_inline)) void fm1_ble_nop(void) { __asm__ volatile("nop"); }

enum { FM1_CLK_SYS, FM1_CLK_HSB, FM1_CLK_LSB, FM1_CLK_SFC };

static uint32_t fm1_clk_hz(uint32_t which)
{
    static const uint16_t TAP[5] = {192, 137, 320, 480, 107};
    static const uint8_t D1[4] = {1, 3, 5, 7}, D2[4] = {1, 2, 4, 8};
    uint32_t c2 = FM1B_CLK_CON2, div = FM1B_SYS_DIV, src = c2 & 15u, sys_khz, hsb, lsb;
    uint32_t osc_khz = ((FM1B_PLL_CON0 >> 26) & 3u) == 2u ? 40000u : 24000u;
    if (src < 5u) {
        sys_khz = TAP[src] * 1000u / D1[(c2 >> 4) & 3u] / D2[(c2 >> 6) & 3u];
    } else if (src < 8u) {
        uint32_t pll2 = osc_khz / (((FM1B_PLL2_CON0 >> 2) & 31u) + 2u) * ((FM1B_PLL2_CON1 & 0xFFFu) + 2u);
        sys_khz = 2u * pll2 / (4u - (src - 5u));
    } else if (src < 10u) {
        sys_khz = ((((FM1B_HUSB_CON0 >> 18) & 0x3FFu) + 2u) >> (src == 9u)) * 1000u;
    } else {
        sys_khz = 480000u;
    }
    hsb = sys_khz / (((div >> 16) & 3u) + 1u);
    lsb = hsb / (((div >> 8) & 7u) + 1u);
    switch (which) {
    case FM1_CLK_SYS: return sys_khz * 1000u;
    case FM1_CLK_HSB: return hsb * 1000u;
    case FM1_CLK_LSB: return lsb * 1000u;
    default: return hsb / ((FM1B_SFC_BAUD & 0xFFu) + 1u) * 1000u;
    }
}

/* the headphone encoder's software interrupt (fm1_ctx.S isr_hp_swi, fm1_swi_pend): SOFT7, priority 1, below the BT
 * interrupts (2, ble_port.c request_irq), the audio DMA (3) and TIMER5 (4), above the main loop and the BT tasks */
enum { FM1_BLE_SWI = 127, FM1_BLE_SWI_PRIO = 1 };
void isr_hp_swi(void);

static volatile uint32_t fm1_ble_irq_depth;
/* Target equivalent of the SDK asm/irq.h local_irq_save/restore. A queue
 * producer may run inside another critical section or in the radio ISR. */
static inline uint32_t fm1_ble_irq_save(void)
{
    uint32_t flags;
    __asm__ volatile("%0 = icfg\n\tcli" : "=r"(flags) :: "memory");
    return flags;
}
static inline void fm1_ble_irq_restore(uint32_t flags)
{
    __asm__ volatile("csync\n\ticfg = %0" :: "r"(flags) : "memory");
}
static inline int fm1_ble_in_irq(void)
{
    extern char _sstack_lo[];
    uintptr_t sp;
    __asm__ volatile("%0 = sp" : "=r"(sp));
    return sp >= (uintptr_t)_sstack_lo;        /* the IRQ stack is above the core and all cooperative task stacks */
}
#if BLE_CONSOLE
static volatile uint32_t fm1_ble_irq_t0, fm1_ble_irq_max;   /* the outermost off stretch's start; the longest (ticks)
                                                            * (`ble`: irq_off max, read and cleared) */
#endif
static inline __attribute__((always_inline)) void fm1_ble_irq_off(void)
{
    __asm__ volatile("cli" ::: "memory");
#if BLE_CONSOLE
    if (!fm1_ble_irq_depth++)
        fm1_ble_irq_t0 = fm1_ticks();
#else
    fm1_ble_irq_depth++;
#endif
}
static inline __attribute__((always_inline)) void fm1_ble_irq_on(void)
{
    if (fm1_ble_irq_depth && !--fm1_ble_irq_depth) {
#if BLE_CONSOLE
        uint32_t d = fm1_ticks() - fm1_ble_irq_t0;
        if (d > fm1_ble_irq_max)
            fm1_ble_irq_max = d;
#endif
        __asm__ volatile("csync\n\tsti" ::: "memory");
    }
}
#endif
