#include "font_ter232n.h"
#include "minilibc.h"
#include "ui_assets.h"

static int g_console_quiet;

void fb_set_quiet(int quiet)
{
	g_console_quiet = quiet ? 1 : 0;
}

static int glyph_for(uint32_t cp)
{
	if (cp < 256)
		return font_page00[cp] == 0xFF ? -1 : font_page00[cp];

	unsigned lo = 0;
	unsigned hi = font_map_len;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (font_map[mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < font_map_len && font_map[lo].cp == cp)
		return font_map[lo].glyph;
	return -1;
}

static int utf8_next(const char *s, uint32_t *cp)
{
	const uint8_t *p = (const uint8_t *)s;

	if (p[0] < 0x80) {
		*cp = p[0];
		return 1;
	}
	if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
		return 2;
	}
	if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x0F) << 12) |
		      ((uint32_t)(p[1] & 0x3F) << 6) |
		      (p[2] & 0x3F);
		return 3;
	}
	if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
	    (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
		*cp = ((uint32_t)(p[0] & 0x07) << 18) |
		      ((uint32_t)(p[1] & 0x3F) << 12) |
		      ((uint32_t)(p[2] & 0x3F) << 6) |
		      (p[3] & 0x3F);
		return 4;
	}
	*cp = '?';
	return 1;
}

void fb_putc(int x, int y, int scale, uint32_t cp, uint32_t fg, uint32_t bg)
{
	if (scale < 1)
		scale = 1;

	int gi = glyph_for(cp);
	if (gi < 0)
		gi = glyph_for('?');
	if (gi < 0)
		return;

	volatile uint32_t *fb = (volatile uint32_t *)FB_ADDR;
	const uint8_t *g = font_ter232n[gi];

	for (int row = 0; row < FONT_H; row++) {
		unsigned bits = ((unsigned)g[row * 2] << 8) | g[row * 2 + 1];
		for (int col = 0; col < FONT_W; col++) {
			uint32_t color = (bits & (0x8000u >> col)) ? fg : bg;
			int x0 = x + col * scale;
			int y0 = y + row * scale;
			for (int dy = 0; dy < scale; dy++) {
				int py = y0 + dy;
				if ((unsigned)py >= FB_HEIGHT)
					continue;
				for (int dx = 0; dx < scale; dx++) {
					int px = x0 + dx;
					if ((unsigned)px >= FB_WIDTH)
						continue;
					fb[(unsigned)py * FB_STRIDE + (unsigned)px] = color;
				}
			}
		}
	}
}

void fb_puts(int x, int y, int scale, const char *utf8, uint32_t fg, uint32_t bg)
{
	if (scale < 1)
		scale = 1;

	int x0 = x;
	const char *s = utf8;
	while (*s) {
		if (*s == '\n') {
			x = x0;
			y += FONT_H * scale;
			s++;
			continue;
		}
		uint32_t cp;
		s += utf8_next(s, &cp);
		fb_putc(x, y, scale, cp, fg, bg);
		x += FONT_W * scale;
	}
}

/* ---- console cursor ---- */

static int print_x;
static int print_y;
static int print_top;
static uint32_t print_fg = FB_COLOR_RED;
static uint32_t print_bg = FB_COLOR_BLACK;
static const int print_scale = 1;
static const int cell_w = FONT_W; /* scale 1 */
static const int cell_h = FONT_H;

/* 32-byte stores: FB is Normal-NC, so a pixel loop is the slow path. */
static void fb_fill_pixels(uint32_t *dst, unsigned n, uint32_t color)
{
	uint64_t pair = ((uint64_t)color << 32) | color;
	uint64_t *d64;

	while (n && ((uintptr_t)dst & 7u)) {
		*dst++ = color;
		n--;
	}
	d64 = (uint64_t *)dst;
	while (n >= 8) {
		d64[0] = pair;
		d64[1] = pair;
		d64[2] = pair;
		d64[3] = pair;
		d64 += 4;
		n -= 8;
	}
	dst = (uint32_t *)d64;
	while (n--)
		*dst++ = color;
}

static void fb_scroll(int rows, uint32_t bg)
{
	uint8_t *fb = (uint8_t *)FB_ADDR;
	unsigned top, row_bytes, shift, total, keep;

	if (print_top < 0)
		top = 0;
	else if (print_top >= FB_HEIGHT)
		return;
	else
		top = (unsigned)print_top;

	if (rows <= 0 || (unsigned)rows >= FB_HEIGHT - top)
		return;

	row_bytes = FB_STRIDE * 4u;
	shift = (unsigned)rows * row_bytes;
	total = (FB_HEIGHT - top) * row_bytes;
	keep = total - shift;

	/* Only the console from print_top down; leave the menu/logo in place. */
	memmove(fb + top * row_bytes, fb + top * row_bytes + shift, keep);
	fb_fill_pixels((uint32_t *)(fb + top * row_bytes + keep),
		       shift / 4u, bg);
}

void fb_fill_rows(int y0, int y1, uint32_t color)
{
	uint32_t *fb = (uint32_t *)FB_ADDR;

	if (y0 < 0)
		y0 = 0;
	if (y1 > FB_HEIGHT)
		y1 = FB_HEIGHT;
	if (y0 >= y1)
		return;
	fb_fill_pixels(fb + (unsigned)y0 * FB_STRIDE,
		       (unsigned)(y1 - y0) * FB_STRIDE, color);
#if defined(__aarch64__)
	asm volatile("dsb sy" ::: "memory");
#endif
}

int fb_text_width(const char *utf8, int scale)
{
	int count = 0;

	if (scale < 1)
		scale = 1;
	while (*utf8 && *utf8 != '\n') {
		uint32_t cp;
		utf8 += utf8_next(utf8, &cp);
		count++;
	}
	return count * FONT_W * scale;
}

void fb_fill_rect(int x, int y, int w, int h, uint32_t color)
{
	uint32_t *fb = (uint32_t *)FB_ADDR;
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w > FB_WIDTH ? FB_WIDTH : x + w;
	int y1 = y + h > FB_HEIGHT ? FB_HEIGHT : y + h;

	if (x0 >= x1 || y0 >= y1)
		return;

	for (int py = y0; py < y1; py++)
		fb_fill_pixels(fb + (unsigned)py * FB_STRIDE + (unsigned)x0,
			       (unsigned)(x1 - x0), color);
#if defined(__aarch64__)
	asm volatile("dsb sy" ::: "memory");
#endif
}

void fb_draw_rect(int x, int y, int w, int h, int thickness, uint32_t color)
{
	if (thickness < 1 || w <= 0 || h <= 0)
		return;
	fb_fill_rect(x, y, w, thickness, color);
	fb_fill_rect(x, y + h - thickness, w, thickness, color);
	fb_fill_rect(x, y + thickness, thickness, h - 2 * thickness, color);
	fb_fill_rect(x + w - thickness, y + thickness, thickness, h - 2 * thickness, color);
}

static uint32_t rgb565_to_xrgb8888(uint16_t c)
{
	uint32_t r = (c >> 11) & 0x1fu;
	uint32_t g = (c >> 5) & 0x3fu;
	uint32_t b = c & 0x1fu;

	r = (r << 3) | (r >> 2);
	g = (g << 2) | (g >> 4);
	b = (b << 3) | (b >> 2);
	return 0xFF000000u | (r << 16) | (g << 8) | b;
}

void fb_draw_rle565(int x, int y, int w, int h, int scale,
		    const uint16_t *rle, unsigned pairs)
{
	volatile uint32_t *fb = (volatile uint32_t *)FB_ADDR;
	int sx = 0, sy = 0;

	if (scale < 1)
		scale = 1;

	for (unsigned i = 0; i < pairs && sy < h; i++) {
		unsigned cnt = rle[i * 2u];
		uint16_t raw = rle[i * 2u + 1u];

		if (raw == 0) {
			/* Pure black: skip since screen is already cleared to black. */
			unsigned pos = (unsigned)sy * (unsigned)w + (unsigned)sx + cnt;
			sy = (int)(pos / (unsigned)w);
			sx = (int)(pos % (unsigned)w);
			continue;
		}

		uint32_t argb = rgb565_to_xrgb8888(raw);
		while (cnt-- && sy < h) {
			int dx0 = x + sx * scale;
			int dy0 = y + sy * scale;
			for (int dy = 0; dy < scale; dy++) {
				int py = dy0 + dy;
				if ((unsigned)py >= FB_HEIGHT)
					continue;
				volatile uint32_t *row = fb + (unsigned)py * FB_STRIDE;
				for (int dx = 0; dx < scale; dx++) {
					int px = dx0 + dx;
					if ((unsigned)px < FB_WIDTH)
						row[px] = argb;
				}
			}
			if (++sx == w) {
				sx = 0;
				sy++;
			}
		}
	}
#if defined(__aarch64__)
	asm volatile("dsb sy" ::: "memory");
#endif
}

void fb_print_goto(int x, int y)
{
	print_x = x;
	print_y = y;
	print_top = y;
}

int fb_print_y(void)
{
	return print_y;
}

void fb_print_set_color(uint32_t fg, uint32_t bg)
{
	print_fg = fg;
	print_bg = bg;
}

void fb_print(const char *str)
{
	if (g_console_quiet)
		return;
	while (*str) {
		if (*str == '\n') {
			print_y += cell_h;
			print_x = 0;
			str++;
		} else {
			uint32_t cp;
			int n = utf8_next(str, &cp);
			fb_putc(print_x, print_y, print_scale, cp, print_fg, print_bg);
			print_x += cell_w;
			str += n;

			if (print_x + cell_w > FB_WIDTH) {
				print_x = 0;
				print_y += cell_h;
			}
		}

		if (print_y + cell_h > FB_HEIGHT) {
			fb_scroll(cell_h, print_bg);
			print_y -= cell_h;
			if (print_y < print_top)
				print_y = print_top;
		}
	}
#if defined(__aarch64__)
	asm volatile("dsb sy" ::: "memory");
#endif
}

/* Minimal freestanding formatter -> fb_print. Supports %s %c %d %u %x %X %p %%. */
static void append_char(char *buf, unsigned *pos, unsigned cap, char c)
{
	if (*pos + 1 < cap)
		buf[(*pos)++] = c;
}

static void append_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
	if (!s)
		s = "(null)";
	while (*s)
		append_char(buf, pos, cap, *s++);
}

static void append_uint(char *buf, unsigned *pos, unsigned cap,
			uint64_t v, unsigned base, int upper, int width, char pad)
{
	char tmp[32];
	const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	int n = 0;

	if (base < 2 || base > 16)
		base = 10;

	do {
		tmp[n++] = digits[v % base];
		v /= base;
	} while (v && n < (int)sizeof(tmp));

	while (n < width)
		tmp[n++] = pad;

	while (n > 0)
		append_char(buf, pos, cap, tmp[--n]);
}

static void append_int(char *buf, unsigned *pos, unsigned cap, int64_t v,
		       int width, char pad)
{
	if (v < 0) {
		append_char(buf, pos, cap, '-');
		if (width > 0)
			width--;
		append_uint(buf, pos, cap, (uint64_t)(-v), 10, 0, width, pad);
	} else {
		append_uint(buf, pos, cap, (uint64_t)v, 10, 0, width, pad);
	}
}

static void vformat(char *buf, unsigned cap, const char *fmt, va_list ap)
{
	unsigned pos = 0;

	while (*fmt && pos + 1 < cap) {
		if (*fmt != '%') {
			append_char(buf, &pos, cap, *fmt++);
			continue;
		}
		fmt++;

		char pad = ' ';
		int left = 0;
		int width = 0;
		int prec = -1;
		if (*fmt == '-') {
			left = 1;
			fmt++;
		}
		if (*fmt == '0') {
			pad = '0';
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9') {
			width = width * 10 + (*fmt - '0');
			fmt++;
		}
		if (*fmt == '.') {
			fmt++;
			prec = 0;
			while (*fmt >= '0' && *fmt <= '9') {
				prec = prec * 10 + (*fmt - '0');
				fmt++;
			}
		}

		switch (*fmt++) {
		case '%':
			append_char(buf, &pos, cap, '%');
			break;
		case 'c':
			append_char(buf, &pos, cap, (char)va_arg(ap, int));
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);
			int len = 0;
			if (!s)
				s = "(null)";
			while (s[len] && (prec < 0 || len < prec))
				len++;
			if (!left) {
				while (len < width) {
					append_char(buf, &pos, cap, ' ');
					width--;
				}
			}
			for (int i = 0; i < len; i++)
				append_char(buf, &pos, cap, s[i]);
			if (left) {
				while (len < width) {
					append_char(buf, &pos, cap, ' ');
					width--;
				}
			}
			break;
		}
		case 'd':
		case 'i':
			append_int(buf, &pos, cap, va_arg(ap, int), width, pad);
			break;
		case 'u':
			append_uint(buf, &pos, cap, va_arg(ap, unsigned), 10, 0, width, pad);
			break;
		case 'x':
			append_uint(buf, &pos, cap, va_arg(ap, unsigned), 16, 0, width, pad);
			break;
		case 'X':
			append_uint(buf, &pos, cap, va_arg(ap, unsigned), 16, 1, width, pad);
			break;
		case 'p': {
			uintptr_t p = (uintptr_t)va_arg(ap, void *);
			append_str(buf, &pos, cap, "0x");
			append_uint(buf, &pos, cap, p, 16, 0, width ? width : (int)(sizeof(p) * 2), '0');
			break;
		}
		case 'l': {
			/* %ld / %lu / %lx */
			char n = *fmt++;
			if (n == 'd' || n == 'i')
				append_int(buf, &pos, cap, va_arg(ap, long), width, pad);
			else if (n == 'u')
				append_uint(buf, &pos, cap, va_arg(ap, unsigned long), 10, 0, width, pad);
			else if (n == 'x')
				append_uint(buf, &pos, cap, va_arg(ap, unsigned long), 16, 0, width, pad);
			else if (n == 'X')
				append_uint(buf, &pos, cap, va_arg(ap, unsigned long), 16, 1, width, pad);
			else
				append_char(buf, &pos, cap, '?');
			break;
		}
		case 0:
			fmt--;
			break;
		default:
			append_char(buf, &pos, cap, '?');
			break;
		}
	}
	buf[pos] = 0;
}

void fb_snprintf(char *buf, unsigned cap, const char *fmt, ...)
{
	va_list ap;

	if (!buf || !cap)
		return;
	va_start(ap, fmt);
	vformat(buf, cap, fmt, ap);
	va_end(ap);
}

void fb_printf(const char *fmt, ...)
{
	char buf[256];
	va_list ap;

	if (g_console_quiet)
		return;
	va_start(ap, fmt);
	vformat(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	fb_print(buf);
}

/* ---- Landscape (2880 x 1800) rotated & antialiased drawing primitives ---- */

static inline void put_lpx(int lx, int ly, uint32_t col)
{
	volatile uint32_t *fb = (volatile uint32_t *)FB_ADDR;
	int px = (FB_WIDTH - 1) - ly;
	int py = lx;
	fb[(unsigned)py * FB_STRIDE + (unsigned)px] = col;
}

static uint32_t lerp_argb(uint32_t bg, uint32_t fg, unsigned a)
{
	unsigned inv;
	unsigned r, g, b;

	if (a == 0u)
		return bg;
	if (a >= 255u)
		return fg | 0xFF000000u;
	inv = 255u - a;
	r = (((fg >> 16) & 0xFFu) * a + ((bg >> 16) & 0xFFu) * inv + 127u) / 255u;
	g = (((fg >> 8) & 0xFFu) * a + ((bg >> 8) & 0xFFu) * inv + 127u) / 255u;
	b = ((fg & 0xFFu) * a + (bg & 0xFFu) * inv + 127u) / 255u;
	return 0xFF000000u | (r << 16) | (g << 8) | b;
}

void fb_lflush(void)
{
#if defined(__aarch64__)
	asm volatile("dsb sy" ::: "memory");
#endif
}

void fb_lfill_rect(int x, int y, int w, int h, uint32_t color)
{
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w > LAND_W ? LAND_W : x + w;
	int y1 = y + h > LAND_H ? LAND_H : y + h;
	volatile uint32_t *fb = (volatile uint32_t *)FB_ADDR;
	int lx, ly;

	if (x0 >= x1 || y0 >= y1)
		return;

	/* Inner loop along ly maps cleanly to decreasing px in one contiguous FB row. */
	for (lx = x0; lx < x1; lx++) {
		volatile uint32_t *row = fb + (unsigned)lx * FB_STRIDE;
		for (ly = y0; ly < y1; ly++)
			row[(FB_WIDTH - 1) - ly] = color;
	}
	fb_lflush();
}

static unsigned isqrt_u32(unsigned v)
{
	unsigned x = v, y;
	if (!v)
		return 0;
	y = (x + 1u) >> 1;
	while (y < x) {
		x = y;
		y = (x + v / x) >> 1;
	}
	return x;
}

void fb_lfill_round_rect(int x, int y, int w, int h, int radius, uint32_t color)
{
	fb_lcard_round(x, y, w, h, radius, 0, color, color, color);
}

void fb_lcard_round(int x, int y, int w, int h, int radius, int border,
		    uint32_t bg_outer, uint32_t fill, uint32_t border_col)
{
	int lx, ly;
	int x0 = x < 0 ? 0 : x;
	int y0 = y < 0 ? 0 : y;
	int x1 = x + w > LAND_W ? LAND_W : x + w;
	int y1 = y + h > LAND_H ? LAND_H : y + h;
	int r = radius;

	if (w <= 0 || h <= 0 || x0 >= x1 || y0 >= y1)
		return;
	if (r * 2 > w)
		r = w / 2;
	if (r * 2 > h)
		r = h / 2;
	if (r < 0)
		r = 0;

	/* Fill center vertical band quickly without corner distance math */
	if (border <= 0) {
		fb_lfill_rect(x + r, y, w - 2 * r, h, fill);
		fb_lfill_rect(x, y + r, r, h - 2 * r, fill);
		fb_lfill_rect(x + w - r, y + r, r, h - 2 * r, fill);
	} else {
		fb_lfill_rect(x + r, y + border, w - 2 * r, h - 2 * border, fill);
		fb_lfill_rect(x + border, y + r, r - border, h - 2 * r, fill);
		fb_lfill_rect(x + w - r, y + r, r - border, h - 2 * r, fill);
		fb_lfill_rect(x + r, y, w - 2 * r, border, border_col);
		fb_lfill_rect(x + r, y + h - border, w - 2 * r, border, border_col);
		fb_lfill_rect(x, y + r, border, h - 2 * r, border_col);
		fb_lfill_rect(x + w - border, y + r, border, h - 2 * r, border_col);
	}

	/* Four antialiased corners */
	if (r > 0) {
		unsigned r_outer256 = (unsigned)r * 256u;
		unsigned r_inner256 = (r > border) ? (unsigned)(r - border) * 256u : 0u;
		int cy_top = y + r;
		int cy_bot = y + h - r - 1;
		int cx_left = x + r;
		int cx_right = x + w - r - 1;
		int corner;

		for (corner = 0; corner < 4; corner++) {
			int sx0 = (corner & 1) ? (x + w - r) : x;
			int sy0 = (corner & 2) ? (y + h - r) : y;
			int cx = (corner & 1) ? cx_right : cx_left;
			int cy = (corner & 2) ? cy_bot : cy_top;

			for (lx = sx0; lx < sx0 + r; lx++) {
				int dx = lx - cx;
				if (lx < 0 || lx >= LAND_W)
					continue;
				for (ly = sy0; ly < sy0 + r; ly++) {
					int dy = ly - cy;
					unsigned dist256;
					uint32_t c;

					if (ly < 0 || ly >= LAND_H)
						continue;
					dist256 = isqrt_u32((unsigned)(dx * dx + dy * dy) * 65536u);
					if (dist256 >= r_outer256 + 128u) {
						c = bg_outer;
					} else if (border <= 0) {
						if (dist256 <= r_outer256 - 128u)
							c = fill;
						else {
							unsigned a = (r_outer256 + 128u - dist256) * 255u / 256u;
							c = lerp_argb(bg_outer, fill, a);
						}
					} else {
						if (dist256 <= r_inner256 - 128u) {
							c = fill;
						} else if (dist256 < r_inner256 + 128u) {
							unsigned a = (dist256 - (r_inner256 - 128u)) * 255u / 256u;
							c = lerp_argb(fill, border_col, a);
						} else if (dist256 <= r_outer256 - 128u) {
							c = border_col;
						} else {
							unsigned a = (r_outer256 + 128u - dist256) * 255u / 256u;
							c = lerp_argb(bg_outer, border_col, a);
						}
					}
					put_lpx(lx, ly, c);
				}
			}
		}
	}
	fb_lflush();
}

void fb_ldraw_argb(int x, int y, int w, int h, const uint32_t *argb, uint32_t bg)
{
	int ix, iy;

	if (!argb || w <= 0 || h <= 0)
		return;
	for (ix = 0; ix < w; ix++) {
		int lx = x + ix;
		if (lx < 0 || lx >= LAND_W)
			continue;
		for (iy = 0; iy < h; iy++) {
			int ly = y + iy;
			uint32_t src;
			unsigned a;

			if (ly < 0 || ly >= LAND_H)
				continue;
			src = argb[(unsigned)iy * (unsigned)w + (unsigned)ix];
			a = (src >> 24) & 0xFFu;
			if (a)
				put_lpx(lx, ly, lerp_argb(bg, src, a));
		}
	}
	fb_lflush();
}

static const struct ui_glyph *find_ui_glyph(const struct ui_font *f, uint32_t cp)
{
	unsigned i;

	if (!f)
		return 0;
	for (i = 0; i < f->count; i++) {
		if (f->glyphs[i].cp == cp)
			return &f->glyphs[i];
	}
	for (i = 0; i < f->count; i++) {
		if (f->glyphs[i].cp == '?')
			return &f->glyphs[i];
	}
	return 0;
}

int fb_ltext_width(const struct ui_font *f, const char *utf8)
{
	int w = 0;

	if (!f || !utf8)
		return 0;
	while (*utf8 && *utf8 != '\n') {
		uint32_t cp;
		const struct ui_glyph *g;
		utf8 += utf8_next(utf8, &cp);
		g = find_ui_glyph(f, cp);
		if (g)
			w += g->adv;
	}
	return w;
}

void fb_lputs(int x, int y, const struct ui_font *f, const char *utf8,
	      uint32_t fg, uint32_t bg)
{
	int cur_x = x;

	if (!f || !utf8)
		return;
	while (*utf8) {
		uint32_t cp;
		const struct ui_glyph *g;
		int gx, gy;

		if (*utf8 == '\n') {
			cur_x = x;
			y += f->line_h;
			utf8++;
			continue;
		}
		utf8 += utf8_next(utf8, &cp);
		g = find_ui_glyph(f, cp);
		if (!g)
			continue;
		if (g->w && g->h) {
			const uint8_t *bm = f->bitmap + g->offset;
			for (gx = 0; gx < g->w; gx++) {
				int lx = cur_x + g->ox + gx;
				if (lx < 0 || lx >= LAND_W)
					continue;
				for (gy = 0; gy < g->h; gy++) {
					int ly = y + g->oy + gy;
					unsigned a;
					if (ly < 0 || ly >= LAND_H)
						continue;
					a = bm[(unsigned)gy * (unsigned)g->w + (unsigned)gx];
					if (a)
						put_lpx(lx, ly, lerp_argb(bg, fg, a));
				}
			}
		}
		cur_x += g->adv;
	}
	fb_lflush();
}
