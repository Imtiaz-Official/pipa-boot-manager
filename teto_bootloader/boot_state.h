#pragma once
#include <stdint.h>

/* ABL entry snapshot — filled in start.S before we touch MMU/VBAR/SP. */
struct boot_state {
	uint64_t x0_dtb;
	uint64_t sp;
	uint64_t sctlr;
	uint64_t ttbr0;
	uint64_t tcr;
	uint64_t mair;
	uint64_t vbar;
	uint32_t el;
	uint32_t _pad;
};

extern struct boot_state g_boot_state;
