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

static int starts_with(const char *s, const char *pfx)
{
	while (*pfx) {
		if (*s++ != *pfx++)
			return 0;
	}
	return 1;
}

int boot_split_spec(const char *in,
		    char *part, unsigned part_cap,
		    char *path, unsigned path_cap)
{
	const char *colon = 0;
	const char *p;
	unsigned n, i;

	if (part_cap)
		part[0] = 0;
	if (path_cap)
		path[0] = 0;
	if (!in)
		return -1;
	if (!starts_with(in, "LABEL=") && !starts_with(in, "PARTLABEL="))
		return -1;
	for (p = in; *p; p++) {
		if (*p == ':') {
			colon = p;
			break;
		}
	}
	if (!colon || colon == in || !colon[1])
		return -1;

	n = (unsigned)(colon - in);
	if (n + 1 > part_cap)
		n = part_cap ? part_cap - 1 : 0;
	for (i = 0; i < n; i++)
		part[i] = in[i];
	if (part_cap)
		part[n] = 0;

	copy_str(path, path_cap, colon + 1);
	if (path[0] && path[0] != '/') {
		char tmp[BOOT_PATH_MAX];

		copy_str(tmp, sizeof(tmp), path);
		if (path_cap > 1) {
			path[0] = '/';
			copy_str(path + 1, path_cap - 1, tmp);
		}
	}
	return (part[0] && path[0]) ? 0 : -1;
}

static int spec_ok(const char *s)
{
	char part[BOOT_PART_MAX];
	char path[BOOT_PATH_MAX];

	return boot_split_spec(s, part, sizeof(part), path, sizeof(path)) == 0;
}

void boot_cfg_fallback(struct boot_cfg *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	copy_str(cfg->default_id, sizeof(cfg->default_id), "android");
	cfg->timeout_s = 0;

	copy_str(cfg->e[0].id, sizeof(cfg->e[0].id), "android");
	copy_str(cfg->e[0].title, sizeof(cfg->e[0].title), "HyperOS / Android");
	cfg->e[0].type = BOOT_ANDROID;
	cfg->e[0].os_kind = OS_ANDROID;
	cfg->n = 1;
}

static int parse_os_kind(const char *val)
{
	if (!strcmp(val, "android") || !strcmp(val, "hyperos"))
		return OS_ANDROID;
	if (!strcmp(val, "ubuntu"))
		return OS_UBUNTU;
	if (!strcmp(val, "fedora"))
		return OS_FEDORA;
	if (!strcmp(val, "arch"))
		return OS_ARCH;
	if (!strcmp(val, "fastboot"))
		return OS_FASTBOOT;
	if (!strcmp(val, "reboot"))
		return OS_REBOOT;
	if (!strcmp(val, "poweroff") || !strcmp(val, "shutdown"))
		return OS_POWEROFF;
	if (!strcmp(val, "linux"))
		return OS_LINUX;
	return OS_AUTO;
}

static int contains_ci(const char *hay, const char *needle)
{
	unsigned i, n = 0;

	while (needle[n])
		n++;
	if (!n)
		return 1;
	for (i = 0; hay[i]; i++) {
		unsigned j = 0;
		while (j < n && hay[i + j]) {
			char a = hay[i + j], b = needle[j];
			if (a >= 'A' && a <= 'Z')
				a = (char)(a + 32);
			if (b >= 'A' && b <= 'Z')
				b = (char)(b + 32);
			if (a != b)
				break;
			j++;
		}
		if (j == n)
			return 1;
	}
	return 0;
}

static int infer_os_kind(const struct boot_entry *e)
{
	if (e->type == BOOT_ANDROID)
		return OS_ANDROID;
	if (e->type == BOOT_FASTBOOT)
		return OS_FASTBOOT;
	if (contains_ci(e->id, "ubuntu") || contains_ci(e->title, "ubuntu") ||
	    contains_ci(e->kernel, "ubuntu"))
		return OS_UBUNTU;
	if (contains_ci(e->id, "fedora") || contains_ci(e->title, "fedora") ||
	    contains_ci(e->kernel, "fedora"))
		return OS_FEDORA;
	if (contains_ci(e->id, "arch") || contains_ci(e->title, "arch") ||
	    contains_ci(e->kernel, "arch"))
		return OS_ARCH;
	return OS_LINUX;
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
			if (!strcmp(val, "android")) {
				cur->type = BOOT_ANDROID;
				cur->os_kind = OS_ANDROID;
			} else if (!strcmp(val, "fastboot")) {
				cur->type = BOOT_FASTBOOT;
				cur->os_kind = OS_FASTBOOT;
			} else if (!strcmp(val, "reboot")) {
				cur->type = BOOT_REBOOT;
				cur->os_kind = OS_REBOOT;
			} else if (!strcmp(val, "poweroff") || !strcmp(val, "shutdown")) {
				cur->type = BOOT_POWEROFF;
				cur->os_kind = OS_POWEROFF;
			} else {
				cur->type = BOOT_LINUX;
				cur->os_kind = OS_AUTO;
			}
			continue;
		}
		if (!cur)
			continue;
		if (!strcmp(key, "title"))
			copy_str(cur->title, sizeof(cur->title), val);
		else if (!strcmp(key, "subtitle"))
			copy_str(cur->subtitle, sizeof(cur->subtitle), val);
		else if (!strcmp(key, "os"))
			cur->os_kind = parse_os_kind(val);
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
		if (cfg->e[i].os_kind == OS_AUTO)
			cfg->e[i].os_kind = infer_os_kind(&cfg->e[i]);
		if (cfg->e[i].type != BOOT_LINUX)
			continue;
		if (!spec_ok(cfg->e[i].kernel) || !spec_ok(cfg->e[i].initrd) ||
		    !spec_ok(cfg->e[i].dtb))
			return -3;
	}
	return cfg->n ? 0 : -1;
}

void boot_cfg_apply_defaults(struct boot_cfg *cfg)
{
	unsigned i;

	if (!cfg)
		return;
	for (i = 0; i < cfg->n; i++) {
		if (cfg->e[i].type == BOOT_LINUX && !cfg->e[i].cmdline[0])
			copy_str(cfg->e[i].cmdline, sizeof(cfg->e[i].cmdline),
				 "noquiet loglevel=2 console=tty0 earlycon=tty0 keep_bootcon root=PARTLABEL=userdata fbcon=rotate:1 fbcon=font:ter-216n rw");
	}
}
