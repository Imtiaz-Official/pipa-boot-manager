/*
 * Terminus 16x32 (ter-232n) + framebuffer text.
 * fb_putc/fb_puts: absolute pixel placement.
 * fb_print/fb_printf: console cursor with wrap + scroll.
 */
#pragma once
#include <stdint.h>
#include <stdarg.h>

#ifndef FB_ADDR
#define FB_ADDR   0x9c000000UL
#endif
#define FB_WIDTH  1800
#define FB_HEIGHT 2880
#define FB_STRIDE FB_WIDTH

/* Rotated 90deg CW for landscape Xiaomi Pad 6 display (2880 x 1800). */
#define LAND_W FB_HEIGHT
#define LAND_H FB_WIDTH

#define FONT_W 16
#define FONT_H 32

#define FB_COLOR_BLACK   0xFF000000u
#define FB_COLOR_WHITE   0xFFFFFFFFu
#define FB_COLOR_RED     0xFFFF0000u
#define FB_COLOR_GREEN   0xFF00FF00u
#define FB_COLOR_BLUE    0xFF0000FFu
#define FB_COLOR_YELLOW  0xFFFFFF00u
#define FB_COLOR_CYAN    0xFF00FFFFu
#define FB_COLOR_MAGENTA 0xFFFF00FFu
#define FB_COLOR_GRAY    0xFF808080u

extern const uint8_t font_ter232n[256][64];
extern const uint8_t font_page00[256];

struct font_map {
	uint16_t cp;
	uint8_t glyph;
};

extern const struct font_map font_map[];
extern const unsigned font_map_len;

void fb_putc(int x, int y, int scale, uint32_t cp, uint32_t fg, uint32_t bg);
void fb_puts(int x, int y, int scale, const char *utf8, uint32_t fg, uint32_t bg);
int fb_text_width(const char *utf8, int scale);

void fb_fill_rect(int x, int y, int w, int h, uint32_t color);
void fb_draw_rect(int x, int y, int w, int h, int thickness, uint32_t color);
void fb_draw_rle565(int x, int y, int w, int h, int scale,
		    const uint16_t *rle, unsigned pairs);

void fb_print_goto(int x, int y);
int fb_print_y(void);
void fb_print_set_color(uint32_t fg, uint32_t bg);
void fb_set_quiet(int quiet);
void fb_print(const char *str);
void fb_snprintf(char *buf, unsigned cap, const char *fmt, ...);
void fb_printf(const char *fmt, ...);
/* Fast fill of rows [y0, y1). Does not scroll. */
void fb_fill_rows(int y0, int y1, uint32_t color);

/* Landscape antialiased drawing helpers (x in 0..2879, y in 0..1799). */
struct ui_font;
void fb_lfill_rect(int x, int y, int w, int h, uint32_t color);
void fb_lfill_round_rect(int x, int y, int w, int h, int radius, uint32_t color);
void fb_lcard_round(int x, int y, int w, int h, int radius, int border,
		    uint32_t bg_outer, uint32_t fill, uint32_t border_col);
void fb_ldraw_argb(int x, int y, int w, int h, const uint32_t *argb, uint32_t bg);
int fb_ltext_width(const struct ui_font *f, const char *utf8);
void fb_lputs(int x, int y, const struct ui_font *f, const char *utf8,
	      uint32_t fg, uint32_t bg);
void fb_lflush(void);
