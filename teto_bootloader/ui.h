#pragma once
#include <stdint.h>
#include "boot_cfg.h"

/* Official Xiaomi hardware bootloader palette (2880 x 1800 landscape). */
#define UI_BG           0xFF0A0C10u
#define UI_CARD_BG      0xFF0F131Au
#define UI_CARD_SEL_BG  0xFF1A1311u
#define UI_BORDER       0xFF232B38u
#define UI_ACCENT       0xFFFF6900u

#define UI_TEXT_HI      0xFFFFFFFFu
#define UI_TEXT_MID     0xFFD1D5DBu
#define UI_TEXT_DIM     0xFF9CA3AFu
#define UI_TEXT_MUTED   0xFF6B7280u

#define UI_COL_ANDROID  0xFF34D399u
#define UI_COL_LINUX    0xFFFF6900u
#define UI_COL_FASTBOOT 0xFFF59E0Bu
#define UI_COL_ERR      0xFFEF4444u

void ui_draw_screen(const struct boot_cfg *cfg, int selected,
		    int ufs_ok, int android_ok, int linux_ok,
		    const char *status_badge);
void ui_draw_card(const struct boot_cfg *cfg, int idx, int selected,
		  int android_ok, int linux_ok);
void ui_draw_status_pill(const char *msg, uint32_t text_col,
			 uint32_t border_col, int progress_pct);
void ui_clear_status_area(void);
void ui_draw_error_banner(const char *msg);
