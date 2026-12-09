/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI test: 2026 DEADACTIVE */
	.section .text.fm1_ctx_switch,"ax",@progbits
	.globl fm1_ctx_switch
fm1_ctx_switch:                     /* r0 = &save_sp, r1 = to_sp */
	[--sp] = {rets, r15-r4}
	r2 = sp
	[r0 + 0] = r2
	sp = r1
	{pc, r15-r4} = [sp++]

	.section .text.fm1_ctx_start,"ax",@progbits
	.globl fm1_ctx_start
fm1_ctx_start:                      /* r0 = &save_sp, r1 = stack_top, r2 = entry, r3 = arg */
	[--sp] = {rets, r15-r4}
	r4 = sp
	[r0 + 0] = r4
	sp = r1
	r0 = r3
	call r2                         /* entry(arg); a task body never returns */
1:	goto 1b

/* The headphone encoder's software interrupt: SOFT7, vector 127 (fm1_ble_hal.h FM1_BLE_SWI), latch bit 7 of
 * ILAT_SET / ILAT_CLR (0x1EEF1A0 / 0x1EEF1A4). Bit b of the latch is vector 120 + b: the AC79 SDK's own RTOS pends
 * its context switch with ILAT_SET |= 1 << (7 - cnum) on the vector it requests as 127 - cnum, at priority 0, and
 * clears the latch in the handler (system.a port.c prvSetupSoftInterrupt / vPortYield / OS_ClrPending, port_asm.S
 * vSoftwareInterruptISR). Nothing else here uses the latch; this firmware does not link that RTOS.
 * fm1_swi_pend: one store, from any context. A pend while the handler runs is kept: the handler clears the latch
 * before its body. Weak: only a headphone build links the body, and only it attaches the vector (ble_central.c). */
	.section .text.fm1_swi_pend,"ax",@progbits
	.globl fm1_swi_pend
fm1_swi_pend:
	r0 = 32436640                   /* ILAT_SET */
	r1 = 128
	[r0 + 0] = r1
	rts

	.section .text.isr_hp_swi,"ax",@progbits
	.globl isr_hp_swi
	.weak headphone_audio_swi
isr_hp_swi:                         /* as hal/fm1_isr.S FM1_ISR, the latch cleared first */
	[--sp] = {psr, rets, reti}
	[--sp] = {r3-r0}
	r0 = 32436644                   /* ILAT_CLR */
	r1 = 128
	[r0 + 0] = r1
	r0 = reti                       /* the interrupted main-loop PC: the body samples it (ble.c ble_media_ran) */
	call headphone_audio_swi
	{r3-r0} = [sp++]
	{psr, rets, reti} = [sp++]
	csync
	rti
