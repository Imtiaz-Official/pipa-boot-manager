#pragma once
#include <stdint.h>
#include "gpt.h"

struct android_boot_parts {
	char active_slot;      /* 'a' lub 'b' */
	char bcb_command[32];  /* np. "boot-recovery" albo "" */

	/* LUN 0: sterowanie bootem (BCB) */
	struct gpt_part misc;

	/* LUN 4: obrazy wczytywane przez bootloader do RAM */
	struct gpt_part boot;         /* wymagane: kernel Image (+ generic ramdisk) */
	struct gpt_part vendor_boot;  /* wymagane: vendor ramdisk + bootconfig */
	struct gpt_part dtbo;         /* overlay — idx z androidboot.dtbo_idx */
	struct gpt_part vbmeta;       /* informacyjnie: AVB na razie pomijane */
	struct gpt_part init_boot;    /* opcjonalne: GKI generic ramdisk (Android 13+) */

	unsigned missing_required;    /* ile brakuje z: boot, vendor_boot */
};

int android_boot_probe(struct android_boot_parts *out);

/*
 * Boot Androida ze slotu ('a'/'b') — bez dumpa live DTB:
 *   DTB     = vendor_boot + dtbo[pipa] (wybór po model/board-id),
 *   /memory + ddr + fstab + cmdline składane w selektorze.
 * Nie wraca przy sukcesie. AVB pomijane.
 */
int android_boot_go(char slot);
