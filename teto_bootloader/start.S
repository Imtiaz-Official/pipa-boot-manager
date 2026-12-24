/*
 * Minimal ARM64 Image entry for pipa (SM8250):
 *   - captures ABL boot state (x0/SP/EL/sysregs)
 *   - installs exception vectors with probe_load32/probe_store32 recovery
 *   - sets up 1:1 low-4GB MMU table + safe TTBR0 relocation helper
 *   - provides relocatable kernel jump trampoline
 */
.section ".text.boot", "ax"
.global _start

_start:
	b	real_start
	.word	0
	.quad	0
	.quad	_image_end - _start
	.quad	0xA
	.quad	0
	.quad	0
	.quad	0
	.word	0x644d5241
	.word	0

real_start:
	/* Preserve ABL regs in x19-x26 across stack/BSS setup (BSS would wipe .bss). */
	mov	x19, x0			/* dtb */
	mov	x20, sp			/* ABL SP */
	mrs	x26, CurrentEL
	lsr	x26, x26, #2
	cmp	x26, #2
	b.eq	10f
	cmp	x26, #1
	b.ne	11f
	mrs	x21, sctlr_el1
	mrs	x22, ttbr0_el1
	mrs	x23, tcr_el1
	mrs	x24, mair_el1
	mrs	x25, vbar_el1
	b	12f
10:
	mrs	x21, sctlr_el2
	mrs	x22, ttbr0_el2
	mrs	x23, tcr_el2
	mrs	x24, mair_el2
	mrs	x25, vbar_el2
	b	12f
11:
	mov	x21, xzr
	mov	x22, xzr
	mov	x23, xzr
	mov	x24, xzr
	mov	x25, xzr
12:
	msr	daifset, #0xf
	msr	spsel, #1

	adrp	x0, __stack_top
	add	x0, x0, :lo12:__stack_top
	mov	sp, x0

	adrp	x0, __bss_start
	add	x0, x0, :lo12:__bss_start
	adrp	x1, __bss_end
	add	x1, x1, :lo12:__bss_end
1:
	cmp	x0, x1
	b.hs	2f
	str	xzr, [x0], #8
	b	1b
2:
	/* Commit snapshot now that BSS is clean */
	adrp	x0, g_boot_state
	add	x0, x0, :lo12:g_boot_state
	str	x19, [x0, #0]
	str	x20, [x0, #8]
	str	x21, [x0, #16]
	str	x22, [x0, #24]
	str	x23, [x0, #32]
	str	x24, [x0, #40]
	str	x25, [x0, #48]
	str	w26, [x0, #56]

	/* Install vectors before touching FB / MMIO */
	adrp	x1, vectors
	add	x1, x1, :lo12:vectors
	cmp	x26, #2
	b.eq	4f
	cmp	x26, #3
	b.eq	3f
	msr	vbar_el1, x1
	b	5f
3:
	msr	vbar_el3, x1
	b	5f
4:
	msr	vbar_el2, x1
5:
	isb

	mov	x0, x19
	bl	main
hang:
	wfe
	b	hang

.global probe_load32
probe_load32:
	stp	x29, x30, [sp, #-16]!
	mov	x4, x1
	adrp	x2, 7f
	add	x2, x2, :lo12:7f
	adrp	x3, exc_recover
	add	x3, x3, :lo12:exc_recover
	str	x2, [x3]
	dsb	sy
	ldr	w0, [x0]
	dsb	sy
	str	xzr, [x3]
	str	w0, [x4]
	mov	x0, #0
	ldp	x29, x30, [sp], #16
	ret
7:
	mov	x0, #-1
	ldp	x29, x30, [sp], #16
	ret

.global probe_store32
probe_store32:
	stp	x29, x30, [sp, #-16]!
	adrp	x2, 8f
	add	x2, x2, :lo12:8f
	adrp	x3, exc_recover
	add	x3, x3, :lo12:exc_recover
	str	x2, [x3]
	dsb	sy
	str	w1, [x0]
	dsb	sy
	str	xzr, [x3]
	mov	x0, #0
	ldp	x29, x30, [sp], #16
	ret
8:
	mov	x0, #-1
	ldp	x29, x30, [sp], #16
	ret

/*
 * Identity-map low 4GB: [0,2) Device-nGnRnE, [2,4) Normal NC.
 * Needed before SPMI / UFS MMIO. Returns EL (1/2) or -1.
 */
.global mmu_init
mmu_init:
	stp	x29, x30, [sp, #-16]!
	adrp	x0, mmu_table
	add	x0, x0, :lo12:mmu_table
	mov	x1, x0
	mov	w2, #512
9:
	str	xzr, [x1], #8
	subs	w2, w2, #1
	b.ne	9b

	movz	x2, #0x0421
	movk	x2, #0x0060, lsl #48
	str	x2, [x0]
	movz	x2, #0x0421
	movk	x2, #0x4000, lsl #16
	movk	x2, #0x0060, lsl #48
	str	x2, [x0, #8]
	movz	x2, #0x0625
	movk	x2, #0x8000, lsl #16
	str	x2, [x0, #16]
	movz	x2, #0x0625
	movk	x2, #0xc000, lsl #16
	str	x2, [x0, #24]
	dsb	sy

	movz	x1, #0x4400
	mrs	x3, CurrentEL
	lsr	x3, x3, #2
	cmp	x3, #2
	b.eq	mmu_el2
	cmp	x3, #1
	b.ne	mmu_bad

	msr	mair_el1, x1
	movz	x2, #0x2020
	movk	x2, #0x80a0, lsl #16
	movk	x2, #0x0002, lsl #32
	msr	tcr_el1, x2
	msr	ttbr0_el1, x0
	dsb	sy
	isb
	tlbi	vmalle1
	dsb	sy
	isb
	adrp	x5, mmu_fail_el1
	add	x5, x5, :lo12:mmu_fail_el1
	adrp	x6, exc_recover
	add	x6, x6, :lo12:exc_recover
	str	x5, [x6]
	ic	iallu
	dsb	sy
	isb
	mrs	x4, sctlr_el1
	orr	x4, x4, #1
	orr	x4, x4, #(1 << 12)	/* I-cache on */
	bic	x4, x4, #(1 << 1)	/* A=0: unaligned accesses are allowed (memcpy) */
	bic	x4, x4, #(1 << 2)	/* D-cache off while maps are Normal-NC / Device */
	bic	x4, x4, #(1 << 19)
	msr	sctlr_el1, x4
	isb
	str	xzr, [x6]
	mov	x0, #1
	ldp	x29, x30, [sp], #16
	ret

mmu_el2:
	msr	mair_el2, x1
	movz	x2, #0x2020
	movk	x2, #0x0002, lsl #16
	msr	tcr_el2, x2
	msr	ttbr0_el2, x0
	dsb	sy
	isb
	tlbi	alle2
	dsb	sy
	isb
	adrp	x5, mmu_fail_el2
	add	x5, x5, :lo12:mmu_fail_el2
	adrp	x6, exc_recover
	add	x6, x6, :lo12:exc_recover
	str	x5, [x6]
	ic	ialluis
	dsb	sy
	isb
	mrs	x4, sctlr_el2
	orr	x4, x4, #1
	orr	x4, x4, #(1 << 12)	/* I-cache on */
	bic	x4, x4, #(1 << 1)	/* A=0 */
	bic	x4, x4, #(1 << 2)	/* D-cache off */
	bic	x4, x4, #(1 << 19)
	msr	sctlr_el2, x4
	isb
	str	xzr, [x6]
	mov	x0, #2
	ldp	x29, x30, [sp], #16
	ret

mmu_fail_el1:
	mrs	x4, sctlr_el1
	bic	x4, x4, #1
	msr	sctlr_el1, x4
	isb
	b	mmu_bad
mmu_fail_el2:
	mrs	x4, sctlr_el2
	bic	x4, x4, #1
	msr	sctlr_el2, x4
	isb
mmu_bad:
	mov	x0, #-1
	ldp	x29, x30, [sp], #16
	ret

/*
 * Switch the active TTBR0 to a copy of mmu_table (4 KiB aligned, e.g. 0xa7f01000)
 * so the trampoline memcpy above 0xa0000000 does not overwrite the live page table.
 */
.global mmu_switch_table
mmu_switch_table:
	dsb	sy
	mrs	x1, CurrentEL
	lsr	x1, x1, #2
	cmp	x1, #2
	b.eq	1f
	cmp	x1, #1
	b.ne	2f
	msr	ttbr0_el1, x0
	dsb	sy
	isb
	tlbi	vmalle1
	dsb	sy
	isb
	ret
1:
	msr	ttbr0_el2, x0
	dsb	sy
	isb
	tlbi	alle2
	dsb	sy
	isb
2:
	ret

.section .bss
.align 12
.global mmu_table
mmu_table:
	.space	4096
.align 3
.global exc_recover
exc_recover:
	.quad	0

.section .vectors, "ax"
.align 11
.global vectors
vectors:
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync
	.align	7
	b	exc_sync

exc_sync:
	adrp	x9, exc_recover
	add	x9, x9, :lo12:exc_recover
	ldr	x10, [x9]
	cbz	x10, exc_hang
	str	xzr, [x9]
	mrs	x11, CurrentEL
	lsr	x11, x11, #2
	cmp	x11, #2
	b.eq	10f
	cmp	x11, #3
	b.eq	11f
	msr	elr_el1, x10
	b	12f
10:
	msr	elr_el2, x10
	b	12f
11:
	msr	elr_el3, x10
12:
	eret
exc_hang:
	mrs	x11, CurrentEL
	lsr	x11, x11, #2
	cmp	x11, #2
	b.eq	20f
	mrs	x0, esr_el1
	mrs	x1, far_el1
	mrs	x2, elr_el1
	b	21f
20:
	mrs	x0, esr_el2
	mrs	x1, far_el2
	mrs	x2, elr_el2
21:
	bl	exc_report
exc_spin:
	wfe
	b	exc_spin

/*
 * Relocatable kernel trampoline (copied to TRAMPOLINE_ADDR):
 *   x0=dtb x1=entry x2=src x3=dst x4=ksize x5=dtb_size x6=rd x7=rd_size
 * Runs with MMU ON (TTBR0 already relocated out of dst). Skips memcpy if
 * src == dst. Cleans/invalidates Image, DTB, and ramdisk to PoC, disables
 * MMU + D-cache, invalidates I-cache, and branches to entry.
 */
.global trampoline_code_start
.global trampoline_code_end
.align 4
trampoline_code_start:
	mov	x9, x1			/* entry */
	mov	x10, x3			/* dst */
	mov	x11, x4			/* ksize */
	mov	x12, x0			/* dtb */
	mov	x13, x5			/* dtb_size */
	mov	x14, x6			/* rd */
	mov	x15, x7			/* rd_size */
	mov	x16, x2			/* src */

	/* Clean/invalidate dst before copy (evict stale ABL dirty lines) */
	mov	x0, x10
	add	x1, x10, x11
	bl	tramp_dcache_civac

	/* Copy dst <- src unless Image is already in place */
	cmp	x16, x10
	b.eq	20f
	mov	x2, x16
	mov	x3, x10
	add	x4, x11, #15
	lsr	x4, x4, #4
1:
	cbz	x4, 2f
	ldp	x8, x17, [x2], #16
	stp	x8, x17, [x3], #16
	sub	x4, x4, #1
	b	1b
2:
	mov	x0, x10
	add	x1, x10, x11
	bl	tramp_dcache_civac
20:
	/* Clean/invalidate DTB and optional ramdisk */
	mov	x0, x12
	add	x1, x12, x13
	bl	tramp_dcache_civac
	cbz	x15, 21f
	mov	x0, x14
	add	x1, x14, x15
	bl	tramp_dcache_civac
21:
	/* Disable MMU + D-cache */
	mrs	x8, CurrentEL
	lsr	x8, x8, #2
	cmp	x8, #2
	b.eq	3f
	cmp	x8, #1
	b.ne	4f
	mrs	x8, sctlr_el1
	bic	x8, x8, #1
	bic	x8, x8, #(1 << 2)
	msr	sctlr_el1, x8
	isb
	b	4f
3:
	mrs	x8, sctlr_el2
	bic	x8, x8, #1
	bic	x8, x8, #(1 << 2)
	msr	sctlr_el2, x8
	isb
4:
	dsb	sy
	ic	iallu
	dsb	sy
	isb
	msr	daifset, #0xf
	mov	x0, x12
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	br	x9

/* x0=start x1=end: dc civac by cache line size from CTR_EL0 */
tramp_dcache_civac:
	mrs	x2, ctr_el0
	ubfx	x2, x2, #16, #4
	mov	x3, #4
	lsl	x3, x3, x2
	sub	x4, x3, #1
	bic	x0, x0, x4
	cmp	x0, x1
	b.hs	12f
11:
	dc	civac, x0
	add	x0, x0, x3
	cmp	x0, x1
	b.lo	11b
12:
	dsb	sy
	ret
trampoline_code_end: