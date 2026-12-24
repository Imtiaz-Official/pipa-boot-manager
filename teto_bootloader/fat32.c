/*
 * Minimal FAT32 read-only for boot files on an EFI/ESP-style volume.
 * Supports 512/4096-byte sectors, cluster chains, and VFAT long names.
 */
#include "fat32.h"
#include "font_ter232n.h"
#include "minilibc.h"

#define FAT32_EOC     0x0FFFFFF8u
#define FAT32_ATTR_LFN 0x0Fu
#define FAT32_ATTR_DIR 0x10u
#define FAT32_ATTR_VOL 0x08u
#define FAT32_MAX_CLUS 65536u
#define FAT_CACHE_SZ  65536u

static uint8_t clus_buf[FAT32_MAX_CLUS] __attribute__((aligned(4096)));
static uint8_t fat_cache[FAT_CACHE_SZ] __attribute__((aligned(4096)));
static uint64_t fat_cache_off;
static uint32_t fat_cache_len;
static const struct blkdev *fat_cache_part;

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char tolower_ascii(char c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c + 32);
	return c;
}

static int name_eq_ci(const char *a, const char *b)
{
	while (*a && *b) {
		if (tolower_ascii(*a) != tolower_ascii(*b))
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

static void trim_label(char *dst, unsigned cap, const uint8_t *src, unsigned n)
{
	unsigned i, o = 0;

	if (!cap)
		return;
	while (n && (src[n - 1] == ' ' || src[n - 1] == 0))
		n--;
	for (i = 0; i < n && o + 1 < cap; i++) {
		uint8_t c = src[i];
		dst[o++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
	}
	dst[o] = 0;
}

static int read_bytes(const struct blkdev *part, uint64_t off, void *dst, uint32_t len)
{
	return blk_read(part, off, dst, len);
}

int fat32_read_label(const struct blkdev *part, char *label, unsigned cap)
{
	uint8_t bpb[512] __attribute__((aligned(8)));

	if (!part || !label || cap < 2)
		return -1;
	if (read_bytes(part, 0, bpb, sizeof(bpb)))
		return -2;
	if (bpb[510] != 0x55 || bpb[511] != 0xAA)
		return -3;
	if (rd16(bpb + 17) != 0 || rd16(bpb + 22) != 0)
		return -4;
	if (memcmp(bpb + 82, "FAT32", 5) != 0)
		return -5;
	trim_label(label, cap, bpb + 71, 11);
	return 0;
}

int fat32_mount(struct fat32 *fs, const struct blkdev *part)
{
	uint8_t bpb[512] __attribute__((aligned(8)));
	uint32_t tot16, tot32, tot;

	memset(fs, 0, sizeof(*fs));
	if (!part)
		return -1;
	fs->part_store = *part;
	fs->part = &fs->part_store;

	if (read_bytes(fs->part, 0, bpb, sizeof(bpb)))
		return -2;
	if (bpb[510] != 0x55 || bpb[511] != 0xAA)
		return -3;
	if (rd16(bpb + 17) != 0 || rd16(bpb + 22) != 0)
		return -4;
	if (memcmp(bpb + 82, "FAT32", 5) != 0)
		return -5;

	fs->bytes_per_sec = rd16(bpb + 11);
	fs->sec_per_clus = bpb[13];
	fs->reserved_sec = rd16(bpb + 14);
	fs->num_fats = bpb[16];
	fs->fat_sz = rd32(bpb + 36);
	fs->root_clus = rd32(bpb + 44);
	tot16 = rd16(bpb + 19);
	tot32 = rd32(bpb + 32);
	tot = tot16 ? tot16 : tot32;

	if (fs->bytes_per_sec != 512 && fs->bytes_per_sec != 4096)
		return -6;
	if (!fs->sec_per_clus || (fs->sec_per_clus & (fs->sec_per_clus - 1)))
		return -7;
	if (!fs->reserved_sec || !fs->num_fats || !fs->fat_sz || fs->root_clus < 2)
		return -8;
	if (!tot)
		return -9;

	fs->cluster_size = fs->bytes_per_sec * fs->sec_per_clus;
	if (fs->cluster_size > FAT32_MAX_CLUS)
		return -10;

	fs->fat_start_sec = fs->reserved_sec;
	fs->first_data_sec = fs->reserved_sec + fs->num_fats * fs->fat_sz;
	fs->mounted = 1;
	fat_cache_part = 0;
	fat_cache_len = 0;
	return 0;
}

static uint64_t clus_byte(const struct fat32 *fs, uint32_t clus)
{
	uint32_t sec = fs->first_data_sec + (clus - 2u) * fs->sec_per_clus;

	return (uint64_t)sec * fs->bytes_per_sec;
}

static int fat_get(struct fat32 *fs, uint32_t clus, uint32_t *next)
{
	uint64_t fat_off = (uint64_t)fs->fat_start_sec * fs->bytes_per_sec +
			   (uint64_t)clus * 4u;
	uint8_t ent[4];

	if (fat_cache_part != fs->part || fat_off < fat_cache_off ||
	    fat_off + 4u > fat_cache_off + fat_cache_len) {
		uint64_t aligned = fat_off & ~4095ull;
		uint32_t want = FAT_CACHE_SZ;

		if (aligned + want > fs->part->size_bytes)
			want = (uint32_t)(fs->part->size_bytes - aligned);
		want &= ~4095u;
		if (want < 4096u)
			want = 4096u;
		if (read_bytes(fs->part, aligned, fat_cache, want))
			return -1;
		fat_cache_part = fs->part;
		fat_cache_off = aligned;
		fat_cache_len = want;
	}
	if (fat_off < fat_cache_off || fat_off + 4u > fat_cache_off + fat_cache_len) {
		if (read_bytes(fs->part, fat_off, ent, 4))
			return -2;
		*next = rd32(ent) & 0x0FFFFFFFu;
		return 0;
	}
	*next = rd32(fat_cache + (fat_off - fat_cache_off)) & 0x0FFFFFFFu;
	return 0;
}

static int read_cluster(struct fat32 *fs, uint32_t clus, void *dst)
{
	return read_bytes(fs->part, clus_byte(fs, clus), dst, fs->cluster_size);
}

static void short_name(char *dst, unsigned cap, const uint8_t *e)
{
	unsigned o = 0, i;
	char base[9], ext[4];
	unsigned bn = 0, en = 0;

	for (i = 0; i < 8; i++) {
		if (e[i] == ' ')
			break;
		base[bn++] = (e[i] == 0x05) ? (char)0xE5 : (char)e[i];
	}
	base[bn] = 0;
	for (i = 0; i < 3; i++) {
		if (e[8 + i] == ' ')
			break;
		ext[en++] = (char)e[8 + i];
	}
	ext[en] = 0;
	for (i = 0; base[i] && o + 1 < cap; i++)
		dst[o++] = base[i];
	if (en && o + 1 < cap)
		dst[o++] = '.';
	for (i = 0; ext[i] && o + 1 < cap; i++)
		dst[o++] = ext[i];
	dst[o] = 0;
}

static void lfn_take(char *lfn, unsigned cap, const uint8_t *e)
{
	unsigned seq = e[0] & 0x1Fu;
	unsigned base;
	static const unsigned pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
	unsigned i;

	if (!seq || seq > 20)
		return;
	base = (seq - 1u) * 13u;
	for (i = 0; i < 13; i++) {
		uint16_t ch = rd16(e + pos[i]);
		unsigned at = base + i;

		if (at + 1 >= cap)
			break;
		if (ch == 0 || ch == 0xFFFF)
			lfn[at] = 0;
		else
			lfn[at] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '?';
	}
}

typedef int (*dir_cb)(const char *name, uint32_t clus, uint32_t size,
		      uint8_t attr, void *ctx);

static int walk_dir(struct fat32 *fs, uint32_t dir_clus, dir_cb cb, void *ctx)
{
	char lfn[261];
	int have_lfn = 0;
	unsigned hops = 0;

	memset(lfn, 0, sizeof(lfn));
	while (dir_clus >= 2 && dir_clus < FAT32_EOC && hops++ < 65536u) {
		uint32_t off;

		if (read_cluster(fs, dir_clus, clus_buf))
			return -1;
		for (off = 0; off + 32u <= fs->cluster_size; off += 32u) {
			const uint8_t *e = clus_buf + off;
			char name[261];
			uint32_t clus, size;
			uint8_t attr;

			if (e[0] == 0x00)
				return 0;
			if (e[0] == 0xE5) {
				have_lfn = 0;
				continue;
			}
			attr = e[11];
			if (attr == FAT32_ATTR_LFN) {
				if (e[0] & 0x40)
					memset(lfn, 0, sizeof(lfn));
				lfn_take(lfn, sizeof(lfn), e);
				have_lfn = 1;
				continue;
			}
			if (attr & FAT32_ATTR_VOL) {
				have_lfn = 0;
				continue;
			}
			if (have_lfn && lfn[0]) {
				unsigned i = 0;
				while (lfn[i] && i + 1 < sizeof(name)) {
					name[i] = lfn[i];
					i++;
				}
				name[i] = 0;
			} else {
				short_name(name, sizeof(name), e);
			}
			have_lfn = 0;
			clus = ((uint32_t)rd16(e + 20) << 16) | rd16(e + 26);
			size = rd32(e + 28);
			if (cb(name, clus, size, attr, ctx))
				return 1;
		}
		if (fat_get(fs, dir_clus, &dir_clus))
			return -2;
	}
	return 0;
}

struct lookup_ctx {
	const char *want;
	uint32_t clus;
	uint32_t size;
	uint8_t attr;
	int found;
};

static int lookup_cb(const char *name, uint32_t clus, uint32_t size,
		     uint8_t attr, void *v)
{
	struct lookup_ctx *c = v;

	if (!name_eq_ci(name, c->want))
		return 0;
	c->clus = clus;
	c->size = size;
	c->attr = attr;
	c->found = 1;
	return 1;
}

static int fat32_lookup(struct fat32 *fs, const char *path, uint32_t *clus,
			uint32_t *size, uint8_t *attr)
{
	uint32_t cur = fs->root_clus;
	uint32_t sz = 0;
	uint8_t at = FAT32_ATTR_DIR;
	const char *p = path;

	if (!fs->mounted || !path)
		return -1;
	while (*p == '/')
		p++;
	if (!*p) {
		*clus = cur;
		*size = 0;
		*attr = FAT32_ATTR_DIR;
		return 0;
	}

	while (*p) {
		char comp[261];
		unsigned n = 0;
		struct lookup_ctx ctx;
		int rc;

		while (*p && *p != '/' && n + 1 < sizeof(comp))
			comp[n++] = *p++;
		comp[n] = 0;
		while (*p == '/')
			p++;
		if (!n)
			continue;

		memset(&ctx, 0, sizeof(ctx));
		ctx.want = comp;
		rc = walk_dir(fs, cur, lookup_cb, &ctx);
		if (rc < 0)
			return rc;
		if (!ctx.found)
			return -2;
		cur = ctx.clus;
		sz = ctx.size;
		at = ctx.attr;
		if (*p && !(at & FAT32_ATTR_DIR))
			return -3;
	}
	*clus = cur;
	*size = sz;
	*attr = at;
	return 0;
}

int fat32_read_file(struct fat32 *fs, const char *path, void *dst,
		    uint32_t dst_cap, uint32_t *out_size)
{
	uint32_t clus, size, left, off = 0;
	uint8_t attr;
	uint8_t *out = dst;
	unsigned hops = 0;
	int rc;

	if (!fs || !fs->mounted || !dst || !out_size)
		return -1;
	rc = fat32_lookup(fs, path, &clus, &size, &attr);
	if (rc)
		return rc;
	if (attr & FAT32_ATTR_DIR)
		return -5;
	if (size > dst_cap) {
		fb_printf("fat32: %s too big (%u > %u)\n", path, size, dst_cap);
		return -82;
	}
	*out_size = size;
	left = size;
	while (left && clus >= 2 && clus < FAT32_EOC && hops++ < 1000000u) {
		uint32_t chunk = fs->cluster_size;

		if (chunk > left)
			chunk = left;
		if (chunk == fs->cluster_size && !((uintptr_t)(out + off) & 0xfffu)) {
			rc = read_cluster(fs, clus, out + off);
		} else {
			rc = read_cluster(fs, clus, clus_buf);
			if (!rc)
				memcpy(out + off, clus_buf, chunk);
		}
		if (rc)
			return -81;
		off += chunk;
		left -= chunk;
		if (fat_get(fs, clus, &clus))
			return -80;
	}
	if (left)
		return -83;
	return 0;
}

struct ls_ctx {
	unsigned count;
};

static int ls_cb(const char *name, uint32_t clus, uint32_t size,
		 uint8_t attr, void *v)
{
	struct ls_ctx *c = v;

	(void)clus;
	(void)size;
	if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0)))
		return 0;
	fb_printf("  %s%s\n", name, (attr & FAT32_ATTR_DIR) ? "/" : "");
	c->count++;
	return 0;
}

int fat32_ls(struct fat32 *fs, const char *path)
{
	uint32_t clus, size;
	uint8_t attr;
	struct ls_ctx ctx;
	int rc;

	fb_printf("\n=== fat32:%s ===\n", path);
	rc = fat32_lookup(fs, path, &clus, &size, &attr);
	if (rc) {
		fb_printf("(not found rc=%d)\n", rc);
		return rc;
	}
	if (!(attr & FAT32_ATTR_DIR))
		return -5;
	ctx.count = 0;
	walk_dir(fs, clus, ls_cb, &ctx);
	fb_printf("(%u entries)\n", ctx.count);
	return 0;
}
