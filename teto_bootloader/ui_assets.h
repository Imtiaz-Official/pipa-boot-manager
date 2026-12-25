#pragma once
#include <stdint.h>

struct ui_glyph {
	uint32_t cp;
	uint8_t adv;
	uint8_t w;
	uint8_t h;
	int8_t ox;
	int8_t oy;
	uint32_t offset;
};

struct ui_font {
	const struct ui_glyph *glyphs;
	unsigned count;
	const uint8_t *bitmap;
	int line_h;
	int ascent;
};

extern const struct ui_glyph ui_font_title_glyphs[96];
extern const uint8_t ui_font_title_bitmap[58314];
#define UI_FONT_TITLE_COUNT 96u
#define UI_FONT_TITLE_LINE_H 48
#define UI_FONT_TITLE_ASCENT 41

extern const struct ui_glyph ui_font_sub_glyphs[96];
extern const uint8_t ui_font_sub_bitmap[24691];
#define UI_FONT_SUB_COUNT 96u
#define UI_FONT_SUB_LINE_H 32
#define UI_FONT_SUB_ASCENT 26

extern const struct ui_glyph ui_font_mono_glyphs[96];
extern const uint8_t ui_font_mono_bitmap[20818];
#define UI_FONT_MONO_COUNT 96u
#define UI_FONT_MONO_LINE_H 26
#define UI_FONT_MONO_ASCENT 19

#define XIAOMI_LOGO_W 104
#define XIAOMI_LOGO_H 104
extern const uint32_t xiaomi_logo_argb[10816];

extern const struct ui_font g_font_title;
extern const struct ui_font g_font_sub;
extern const struct ui_font g_font_mono;
