#include "ui.h"
#include "font_ter232n.h"
#include "minilibc.h"
#include "ui_assets.h"

#define MENU_W        1260
#define MENU_X        ((LAND_W - MENU_W) / 2)

#define LOGO_Y        112
#define WORDMARK_Y    238
#define DIVIDER_Y     312

#define STATUS_AREA_Y 1380
#define STATUS_AREA_H 140
#define FOOTER_Y      1592

static int card_height(const struct boot_cfg *cfg)
{
	int n = (int)(cfg ? cfg->n : 1);
	if (n <= 4)
		return 126;
	if (n == 5)
		return 112;
	return 100;
}

static int card_gap(const struct boot_cfg *cfg)
{
	int n = (int)(cfg ? cfg->n : 1);
	return n <= 4 ? 18 : 12;
}

static int menu_origin_y(const struct boot_cfg *cfg)
{
	int n = (int)(cfg ? cfg->n : 1);
	int ch = card_height(cfg);
	int cg = card_gap(cfg);
	int stack_h = n * ch + (n > 1 ? (n - 1) * cg : 0);
	int avail_top = DIVIDER_Y + 96;
	int avail_bot = STATUS_AREA_Y - 108;
	int y = avail_top + ((avail_bot - avail_top) - stack_h) / 2;

	if (y < avail_top)
		y = avail_top;
	return y;
}

static void draw_centered(int y, const struct ui_font *f, const char *s,
			  uint32_t fg, uint32_t bg)
{
	int tw = fb_ltext_width(f, s);
	fb_lputs((LAND_W - tw) / 2, y, f, s, fg, bg);
}

void ui_draw_card(const struct boot_cfg *cfg, int idx, int selected,
		  int android_ok, int linux_ok)
{
	const struct boot_entry *e;
	int ch, cg, y, title_y, sub_y;
	uint32_t bg, border_col, title_col, sub_col;
	const char *sub;

	if (!cfg || idx < 0 || (unsigned)idx >= cfg->n)
		return;

	e = &cfg->e[idx];
	ch = card_height(cfg);
	cg = card_gap(cfg);
	y = menu_origin_y(cfg) + idx * (ch + cg);
	title_y = y + (ch >= 120 ? 23 : (ch >= 110 ? 18 : 14));
	sub_y = title_y + 52;

	bg = selected ? UI_CARD_SEL_BG : UI_CARD_BG;
	border_col = selected ? UI_ACCENT : UI_BORDER;
	title_col = selected ? UI_TEXT_HI : UI_TEXT_MID;
	sub_col = selected ? UI_TEXT_DIM : UI_TEXT_MUTED;

	fb_lcard_round(MENU_X, y, MENU_W, ch, 4, selected ? 2 : 1,
		       UI_BG, bg, border_col);

	if (e->subtitle[0]) {
		sub = e->subtitle;
	} else if (e->type == BOOT_ANDROID) {
		sub = android_ok ? "HyperOS / Android  |  Slot A" : "Android boot_a not found";
	} else if (e->type == BOOT_FASTBOOT) {
		sub = "Enter Qualcomm / ABL Fastboot mode";
	} else if (e->type == BOOT_REBOOT) {
		sub = "Restart Xiaomi Pad 6";
	} else if (e->type == BOOT_POWEROFF) {
		sub = "Power off device completely";
	} else {
		sub = linux_ok ? e->kernel : "Linux kernel or rootfs unavailable";
	}

	if (selected) {
		fb_lputs(MENU_X + 34, title_y, &g_font_title, ">", UI_ACCENT, bg);
		fb_lputs(MENU_X + 80, title_y, &g_font_title, e->title, title_col, bg);
		fb_lputs(MENU_X + 80, sub_y, &g_font_mono, sub, sub_col, bg);
	} else {
		fb_lputs(MENU_X + 42, title_y, &g_font_title, e->title, title_col, bg);
		fb_lputs(MENU_X + 42, sub_y, &g_font_mono, sub, sub_col, bg);
	}
}

void ui_clear_status_area(void)
{
	fb_lfill_rect(0, STATUS_AREA_Y, LAND_W, STATUS_AREA_H, UI_BG);
}

void ui_draw_status_pill(const char *msg, uint32_t text_col,
			 uint32_t border_col, int progress_pct)
{
	ui_clear_status_area();
	if (!msg)
		msg = "";

	draw_centered(progress_pct >= 0 ? STATUS_AREA_Y + 24 : STATUS_AREA_Y + 46,
		      &g_font_mono, msg, text_col, UI_BG);

	if (progress_pct >= 0) {
		int bar_w = 560;
		int bar_h = 4;
		int bar_x = (LAND_W - bar_w) / 2;
		int bar_y = STATUS_AREA_Y + 68;
		int fill;

		if (progress_pct > 100)
			progress_pct = 100;
		fill = (bar_w * progress_pct) / 100;
		fb_lfill_rect(bar_x, bar_y, bar_w, bar_h, UI_BORDER);
		if (fill > 0)
			fb_lfill_rect(bar_x, bar_y, fill, bar_h,
				      border_col ? border_col : UI_ACCENT);
	}
}

void ui_draw_error_banner(const char *msg)
{
	ui_draw_status_pill(msg ? msg : "Boot error", UI_COL_ERR, UI_COL_ERR, -1);
}

void ui_draw_screen(const struct boot_cfg *cfg, int selected,
		    int ufs_ok, int android_ok, int linux_ok,
		    const char *status_badge)
{
	unsigned i;
	const char *badge;
	char status_line[128];
	int origin_y = menu_origin_y(cfg);
	int ch = card_height(cfg);
	int cg = card_gap(cfg);
	int stack_bot = origin_y + (int)(cfg ? cfg->n : 1) * (ch + cg) - cg;

	fb_lfill_rect(0, 0, LAND_W, LAND_H, UI_BG);

	/* Centered official Xiaomi squircle emblem + wordmark (replaces teto graphic). */
	fb_ldraw_argb((LAND_W - XIAOMI_LOGO_W) / 2, LOGO_Y,
		      XIAOMI_LOGO_W, XIAOMI_LOGO_H, xiaomi_logo_argb, UI_BG);
	draw_centered(WORDMARK_Y, &g_font_title, "Xiaomi Pad 6 Bootloader",
		      UI_TEXT_HI, UI_BG);

	/* Signature horizontal accent rule below emblem, matching pipa_utils. */
	fb_lfill_rect(MENU_X, DIVIDER_Y, MENU_W, 2, UI_ACCENT);

	draw_centered(origin_y - 48, &g_font_mono, "SELECT OPERATING SYSTEM",
		      UI_TEXT_MUTED, UI_BG);

	for (i = 0; i < cfg->n; i++)
		ui_draw_card(cfg, (int)i, (int)i == selected, android_ok, linux_ok);

	/* Hardware telemetry line directly beneath menu boxes, matching pipa_utils. */
	badge = status_badge && status_badge[0] ? status_badge : (ufs_ok ? "UFS OK" : "UFS ERR");
	fb_snprintf(status_line, sizeof(status_line),
		    "Xiaomi Pad 6 (pipa)  |  %s  |  %s",
		    ufs_ok ? "UFS OK" : "UFS ERR", badge);
	draw_centered(stack_bot + 38, &g_font_mono, status_line,
		      ufs_ok ? UI_TEXT_MUTED : UI_COL_ERR, UI_BG);

	/* Centered two-line hardware controls footer, matching pipa_utils. */
	draw_centered(FOOTER_Y, &g_font_mono,
		      "VOL+/VOL-  Select     PWR  Boot     Hold PWR 1.5s  Fastboot",
		      UI_TEXT_DIM, UI_BG);
	draw_centered(FOOTER_Y + 40, &g_font_mono,
		      "Pipa Boot Manager  \xc2\xb7  github.com/Imtiaz-Official/pipa-boot-manager",
		      UI_TEXT_MUTED, UI_BG);
}
