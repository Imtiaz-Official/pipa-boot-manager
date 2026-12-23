#include "boot_cfg.h"
#include "minilibc.h"

static void copy_str(char *dst, unsigned cap, const char *src)
{
	unsigned i = 0;

	if (!cap)
		return;
	while (src[i] && i + 1 < cap) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = 0;
}

static int is_space(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

static const char *skip_space(const char *p)
{
	while (*p && is_space(*p))
		p++;
	return p;
}

static void trim_copy(char *dst, unsigned cap, const char *src, unsigned n)
{
	unsigned i = 0, o = 0;

	while (i < n && is_space(src[i]))
		i++;
	while (i < n && src[i] && src[i] != '\n' && o + 1 < cap) {
		dst[o++] = src[i++];
	}
	while (o && is_space(dst[o - 1]))
		o--;
	dst[o] = 0;
}

static unsigned parse_uint(const char *s)
{
	unsigned v = 0;

	while (*s >= '0' && *s <= '9') {
		v = v * 10u + (unsigned)(*s - '0');
		s++;
	}
	return v;
}

static void set_defaults_linux(struct boot_entry *e)
{
	if (!e->kernel[0])
		copy_str(e->kernel, sizeof(e->kernel), "/teto/arch/Image");
	if (!e->initrd[0])
		copy_str(e->initrd, sizeof(e->initrd), "/teto/arch/initramfs.img");
	if (!e->dtb[0])
		copy_str(e->dtb, sizeof(e->dtb), "/teto/arch/dtb");
	if (!e->cmdline[0])
		copy_str(e->cmdline, sizeof(e->cmdline),
			 "noquiet loglevel=2 console=tty0 earlycon=tty0 keep_bootcon root=PARTLABEL=userdata fbcon=rotate:1 fbcon=font:ter-216n rw");
}

void boot_cfg_fallback(struct boot_cfg *cfg, int have_linux)
{
	memset(cfg, 0, sizeof(*cfg));
	copy_str(cfg->default_id, sizeof(cfg->default_id),
		 have_linux ? "linux" : "android");
	cfg->timeout_s = 0;

	copy_str(cfg->e[0].id, sizeof(cfg->e[0].id), "android");
	copy_str(cfg->e[0].title, sizeof(cfg->e[0].title), "Android");
	cfg->e[0].type = BOOT_ANDROID;
	cfg->n = 1;

	if (have_linux) {
		copy_str(cfg->e[1].id, sizeof(cfg->e[1].id), "linux");
		copy_str(cfg->e[1].title, sizeof(cfg->e[1].title), "Arch Linux");
		cfg->e[1].type = BOOT_LINUX;
		set_defaults_linux(&cfg->e[1]);
		cfg->n = 2;
	}
}

int boot_cfg_parse(struct boot_cfg *cfg, const char *text, unsigned len)
{
	unsigned i = 0;
	struct boot_entry *cur = 0;

	memset(cfg, 0, sizeof(*cfg));
	copy_str(cfg->default_id, sizeof(cfg->default_id), "linux");

	while (i < len) {
		unsigned start = i;
		unsigned n;
		char line[640];
		const char *p;
		char key[24], val[BOOT_CMDLINE_MAX];
		unsigned k = 0, v = 0;

		while (i < len && text[i] != '\n')
			i++;
		n = i - start;
		if (i < len && text[i] == '\n')
			i++;
		trim_copy(line, sizeof(line), text + start, n);
		if (!line[0] || line[0] == '#')
			continue;

		p = skip_space(line);
		while (*p && !is_space(*p) && k + 1 < sizeof(key))
			key[k++] = *p++;
		key[k] = 0;
		p = skip_space(p);
		while (*p && v + 1 < sizeof(val))
			val[v++] = *p++;
		val[v] = 0;
		while (v && is_space(val[v - 1]))
			val[--v] = 0;

		if (!strcmp(key, "default")) {
			copy_str(cfg->default_id, sizeof(cfg->default_id), val);
			cur = 0;
			continue;
		}
		if (!strcmp(key, "timeout")) {
			cfg->timeout_s = parse_uint(val);
			cur = 0;
			continue;
		}
		if (!strcmp(key, "entry")) {
			if (cfg->n >= BOOT_CFG_MAX)
				return -2;
			cur = &cfg->e[cfg->n++];
			memset(cur, 0, sizeof(*cur));
			copy_str(cur->id, sizeof(cur->id), val);
			copy_str(cur->title, sizeof(cur->title), val);
			if (!strcmp(val, "android"))
				cur->type = BOOT_ANDROID;
			else
				cur->type = BOOT_LINUX;
			continue;
		}
		if (!cur)
			continue;
		if (!strcmp(key, "title"))
			copy_str(cur->title, sizeof(cur->title), val);
		else if (!strcmp(key, "kernel"))
			copy_str(cur->kernel, sizeof(cur->kernel), val);
		else if (!strcmp(key, "initrd"))
			copy_str(cur->initrd, sizeof(cur->initrd), val);
		else if (!strcmp(key, "dtb"))
			copy_str(cur->dtb, sizeof(cur->dtb), val);
		else if (!strcmp(key, "cmdline"))
			copy_str(cur->cmdline, sizeof(cur->cmdline), val);
	}

	for (i = 0; i < cfg->n; i++) {
		if (cfg->e[i].type == BOOT_LINUX)
			set_defaults_linux(&cfg->e[i]);
	}
	return cfg->n ? 0 : -1;
}
