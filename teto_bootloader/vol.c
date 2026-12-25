#include "vol.h"
#include "blk.h"
#include "minilibc.h"

static char tolower_ascii(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c + 32);
	return c;
}

static int eq_ci(const char *a, const char *b)
{
	while (*a && *b) {
		if (tolower_ascii(*a) != tolower_ascii(*b))
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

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

static int starts_with(const char *s, const char *pfx)
{
	while (*pfx) {
		if (*s++ != *pfx++)
			return 0;
	}
	return 1;
}

int vol_find(const char *spec, struct gpt_part *out)
{
	const char *name;
	int by_label = 0;

	if (!spec || !spec[0] || !out)
		return -1;

	if (starts_with(spec, "LABEL=")) {
		by_label = 1;
		name = spec + 6;
	} else if (starts_with(spec, "PARTLABEL=")) {
		name = spec + 10;
	} else {
		name = spec;
	}
	if (!name[0])
		return -2;

	if (!by_label)
		return gpt_find(name, out);

	{
		struct gpt_part list[GPT_LIST_MAX];
		unsigned n = 0, i;

		if (gpt_list(list, GPT_LIST_MAX, &n))
			return -3;
		for (i = 0; i < n; i++) {
			struct blkdev blk;
			char label[VOL_LABEL_MAX];

			if (list[i].size_bytes < 65536ull)
				continue;
			blk_from_gpt(&blk, &list[i]);
			if (fs_read_label(&blk, label, sizeof(label)))
				continue;
			if (!label[0])
				continue;
			if (!strcmp(label, name) || eq_ci(label, name)) {
				*out = list[i];
				return 0;
			}
		}
	}
	return -4;
}

int vol_mount(struct vol *v, const char *spec)
{
	if (!v || !spec)
		return -1;
	if (v->mounted && !strcmp(v->spec, spec))
		return 0;

	memset(v, 0, sizeof(*v));
	copy_str(v->spec, sizeof(v->spec), spec);
	if (vol_find(spec, &v->part))
		return -2;
	blk_from_gpt(&v->blk, &v->part);
	if (fs_mount(&v->fs, &v->blk))
		return -3;
	v->mounted = 1;
	return 0;
}

int vol_read_file(struct vol *v, const char *path, void *dst,
		  uint32_t dst_cap, uint32_t *out_size)
{
	if (!v || !v->mounted)
		return -1;
	return fs_read_file(&v->fs, path, dst, dst_cap, out_size);
}

int vol_find_prefix(struct vol *v, const char *dir, const char *prefix,
		    char *best_name, unsigned cap)
{
	if (!v || !v->mounted)
		return -1;
	return fs_find_prefix(&v->fs, dir, prefix, best_name, cap);
}

int vol_find_dir(struct vol *v, const char *dir, char *best_name, unsigned cap)
{
	if (!v || !v->mounted)
		return -1;
	return fs_find_dir(&v->fs, dir, best_name, cap);
}
