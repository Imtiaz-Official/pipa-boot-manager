/*
 * Minimal ext4 read-only for Xiaomi `cust`.
 * Supports 64-bit descriptors and extent trees. Directories are scanned
 * linearly, which also works when dir_index/htree is enabled.
 */
#include "ext4.h"
#include "font_ter232n.h"
#include "minilibc.h"

#define EXT4_SUPER_OFF     1024u
#define EXT4_MAGIC         0xEF53u
#define EXT4_ROOT_INO      2u
#define EXT4_EXTENT_MAGIC  0xF30Au
#define EXT4_EXTENTS_FL    0x00080000u
#define EXT4_FT_REG_FILE   1u
#define EXT4_FT_DIR        2u
#define EXT4_FT_SYMLINK    7u
#define EXT4_S_IFDIR       0x4000u
#define EXT4_S_IFREG       0x8000u
#define EXT4_S_IFMT        0xF000u

static uint8_t blk_buf[4096] __attribute__((aligned(4096)));
static uint8_t inode_buf[256] __attribute__((aligned(8)));

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_fs_block(struct ext4 *fs, uint64_t blk, void *dst)
{
	return blk_read(fs->part, blk * fs->block_size, dst, fs->block_size);
}

static int read_inode(struct ext4 *fs, uint32_t ino, uint8_t *out)
{
	uint32_t group, index;
	uint64_t gd_off, table;
	uint8_t gd[64] __attribute__((aligned(8)));
	uint64_t inode_off;

	if (!ino)
		return -1;
	group = (ino - 1) / fs->inodes_per_group;
	index = (ino - 1) % fs->inodes_per_group;
	if (group >= fs->groups)
		return -2;

	/* Group descriptor table starts at block 1 (4K) or 2 (1K). */
	gd_off = (fs->block_size == 1024u ? 2ull : 1ull) * fs->block_size +
		 (uint64_t)group * fs->desc_size;
	if (blk_read(fs->part, gd_off, gd, fs->desc_size > 64 ? 64 : fs->desc_size))
		return -3;

	table = rd32(gd + 8);
	if (fs->desc_size >= 64)
		table |= (uint64_t)rd32(gd + 40) << 32;

	inode_off = table * fs->block_size + (uint64_t)index * fs->inode_size;
	if (fs->inode_size > sizeof(inode_buf))
		return -4;
	if (blk_read(fs->part, inode_off, out, fs->inode_size))
		return -5;
	return 0;
}

static uint64_t inode_size(const uint8_t *in)
{
	return (uint64_t)rd32(in + 4) | ((uint64_t)rd32(in + 108) << 32);
}

static int extent_lookup(struct ext4 *fs, const uint8_t *node, uint32_t file_blk,
			 uint64_t *phys_out, uint32_t *contig_out)
{
	uint16_t magic = rd16(node);
	uint16_t entries = rd16(node + 2);
	uint16_t depth = rd16(node + 6);
	unsigned i;

	if (magic != EXT4_EXTENT_MAGIC)
		return -10;

	if (depth == 0) {
		for (i = 0; i < entries; i++) {
			const uint8_t *e = node + 12 + i * 12;
			uint32_t start = rd32(e);
			uint16_t raw_len = rd16(e + 4);
			uint16_t len = raw_len <= 32768u ? raw_len : (uint16_t)(raw_len - 32768u);
			uint64_t phys = rd32(e + 8) | ((uint64_t)rd16(e + 6) << 32);

			if (file_blk >= start && file_blk < start + len) {
				*phys_out = phys + (file_blk - start);
				if (contig_out)
					*contig_out = (start + len) - file_blk;
				return 0;
			}
		}
		return -11;
	}

	for (i = 0; i < entries; i++) {
		const uint8_t *e = node + 12 + i * 12;
		uint32_t start = rd32(e);
		uint32_t next = (i + 1 < entries) ? rd32(node + 12 + (i + 1) * 12)
						  : 0xffffffffu;
		uint64_t leaf = rd32(e + 4) | ((uint64_t)rd16(e + 8) << 32);

		if (file_blk >= start && file_blk < next) {
			if (read_fs_block(fs, leaf, blk_buf))
				return -12;
			return extent_lookup(fs, blk_buf, file_blk, phys_out, contig_out);
		}
	}
	return -13;
}

static int map_block_run(struct ext4 *fs, const uint8_t *inode, uint32_t file_blk,
			 uint64_t *phys_out, uint32_t *contig_out)
{
	uint32_t flags = rd32(inode + 32);

	if (flags & EXT4_EXTENTS_FL)
		return extent_lookup(fs, inode + 40, file_blk, phys_out, contig_out);

	/* Classic direct blocks only — enough for tiny files if extents off. */
	if (file_blk < 12) {
		uint32_t b = rd32(inode + 40 + file_blk * 4);

		if (!b)
			return -14;
		*phys_out = b;
		if (contig_out)
			*contig_out = 1u;
		return 0;
	}
	return -15;
}

static int map_block(struct ext4 *fs, const uint8_t *inode, uint32_t file_blk,
		     uint64_t *phys_out)
{
	return map_block_run(fs, inode, file_blk, phys_out, 0);
}

typedef int (*dir_cb)(const char *name, unsigned nlen, uint32_t ino, uint8_t ft,
		      void *ctx);

static int walk_dir(struct ext4 *fs, const uint8_t *inode, dir_cb cb, void *ctx)
{
	uint64_t size = inode_size(inode);
	uint32_t nblks, bi;

	if ((rd16(inode) & EXT4_S_IFMT) != EXT4_S_IFDIR)
		return -20;

	nblks = (uint32_t)((size + fs->block_size - 1) / fs->block_size);
	for (bi = 0; bi < nblks; bi++) {
		uint64_t phys;
		uint32_t off = 0;

		if (map_block(fs, inode, bi, &phys))
			return -21;
		if (read_fs_block(fs, phys, blk_buf))
			return -22;

		while (off + 8 <= fs->block_size) {
			uint32_t ino = rd32(blk_buf + off);
			uint16_t rec = rd16(blk_buf + off + 4);
			uint8_t nlen = blk_buf[off + 6];
			uint8_t ft = blk_buf[off + 7];
			char name[256];
			int rc;

			if (rec < 8 || off + rec > fs->block_size)
				break;
			if (ino && nlen && (unsigned)nlen + 8u <= rec) {
				memcpy(name, blk_buf + off + 8, nlen);
				name[nlen] = 0;
				rc = cb(name, nlen, ino, ft, ctx);
				if (rc)
					return rc > 0 ? 0 : rc;
			}
			off += rec;
		}
	}
	return -23;
}

struct lookup_ctx {
	const char *want;
	unsigned want_len;
	uint32_t ino;
	uint8_t ft;
	int found;
};

static int lookup_cb(const char *name, unsigned nlen, uint32_t ino, uint8_t ft,
		     void *v)
{
	struct lookup_ctx *c = v;

	if (nlen == c->want_len && memcmp(name, c->want, nlen) == 0) {
		c->ino = ino;
		c->ft = ft;
		c->found = 1;
		return 1;
	}
	return 0;
}

static int ext4_lookup(struct ext4 *fs, const char *path, uint32_t *ino_out,
		       uint8_t *ft_out)
{
	uint8_t inode[256] __attribute__((aligned(8)));
	uint32_t ino = EXT4_ROOT_INO;
	uint8_t ft = EXT4_FT_DIR;
	const char *p = path;
	int rc;

	if (!fs->mounted)
		return -1;
	while (*p == '/')
		p++;
	if (!*p) {
		*ino_out = ino;
		*ft_out = ft;
		return 0;
	}

	while (*p) {
		const char *slash = p;
		struct lookup_ctx ctx;
		unsigned n;

		while (*slash && *slash != '/')
			slash++;
		n = (unsigned)(slash - p);
		if (!n)
			return -2;

		rc = read_inode(fs, ino, inode);
		if (rc)
			return rc;
		ctx.want = p;
		ctx.want_len = n;
		ctx.found = 0;
		rc = walk_dir(fs, inode, lookup_cb, &ctx);
		if (!ctx.found)
			return rc ? rc : -3;
		ino = ctx.ino;
		ft = ctx.ft;
		p = slash;
		while (*p == '/')
			p++;
	}
	*ino_out = ino;
	*ft_out = ft;
	return 0;
}

int ext4_mount(struct ext4 *fs, const struct blkdev *part)
{
	uint8_t sbblk[4096] __attribute__((aligned(4096)));
	const uint8_t *sb;
	uint32_t log_bs, blocks, first_data;

	memset(fs, 0, sizeof(*fs));
	fs->part_store = *part;
	fs->part = &fs->part_store;

	if (blk_read(fs->part, 0, sbblk, 4096))
		return -1;
	sb = sbblk + EXT4_SUPER_OFF;
	if (rd16(sb + 56) != EXT4_MAGIC)
		return -2;

	log_bs = rd32(sb + 24);
	if (log_bs > 2)
		return -3;
	fs->block_size = 1024u << log_bs;
	if (fs->block_size > sizeof(blk_buf))
		return -4;

	fs->inodes_per_group = rd32(sb + 40);
	fs->inode_size = rd16(sb + 88);
	if (fs->inode_size < 128)
		fs->inode_size = 128;
	fs->desc_size = rd16(sb + 254);
	if (fs->desc_size < 32)
		fs->desc_size = 32;

	blocks = rd32(sb + 4);
	first_data = rd32(sb + 20);
	if (!fs->inodes_per_group || !rd32(sb + 32) || blocks <= first_data)
		return -5;
	fs->groups = (blocks - first_data + rd32(sb + 32) - 1) / rd32(sb + 32);
	if (!fs->groups)
		return -6;

	fs->mounted = 1;
	fb_printf("ext4: RO ok bs=%u groups=%u\n", fs->block_size, fs->groups);
	return 0;
}

int ext4_read_file(struct ext4 *fs, const char *path, void *dst,
		   uint32_t dst_cap, uint32_t *out_size)
{
	uint8_t inode[256] __attribute__((aligned(8)));
	uint32_t ino, left, off = 0, bi = 0;
	uint8_t ft;
	uint64_t size;
	uint8_t *out = dst;
	int rc;

	if (!fs->mounted || !dst || !out_size)
		return -1;
	rc = ext4_lookup(fs, path, &ino, &ft);
	if (rc)
		return rc;
	rc = read_inode(fs, ino, inode);
	if (rc)
		return rc;
	if ((rd16(inode) & EXT4_S_IFMT) != EXT4_S_IFREG)
		return -5;
	(void)ft;

	size = inode_size(inode);
	if (size > dst_cap) {
		fb_printf("ext4: %s too big (%lu > %u)\n", path,
			  (unsigned long)size, dst_cap);
		return -82;
	}
	left = (uint32_t)size;
	*out_size = left;

	while (left) {
		uint64_t phys;
		uint32_t contig = 1u;
		uint32_t nblk, chunk;

		rc = map_block_run(fs, inode, bi, &phys, &contig);
		if (rc) {
			fb_printf("ext4: map %s blk=%u rc=%d\n", path, bi, rc);
			return -80;
		}
		if (left >= fs->block_size && fs->block_size == 4096u &&
		    !((uintptr_t)(out + off) & 0xfffu)) {
			nblk = left / fs->block_size;
			if (nblk > contig)
				nblk = contig;
			if (nblk > 256u)
				nblk = 256u;
			chunk = nblk * fs->block_size;
			rc = blk_read(fs->part, phys * fs->block_size, out + off, chunk);
			if (rc)
				return -81;
			off += chunk;
			left -= chunk;
			bi += nblk;
		} else {
			chunk = fs->block_size;
			if (chunk > left)
				chunk = left;
			rc = read_fs_block(fs, phys, blk_buf);
			if (rc)
				return -81;
			memcpy(out + off, blk_buf, chunk);
			off += chunk;
			left -= chunk;
			bi++;
		}
	}
	return 0;
}

struct ls_ctx {
	unsigned count;
};

static int ls_cb(const char *name, unsigned nlen, uint32_t ino, uint8_t ft,
		 void *v)
{
	struct ls_ctx *c = v;

	(void)ino;
	(void)nlen;
	if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0)))
		return 0;
	fb_printf("  %s%s\n", name, ft == EXT4_FT_DIR ? "/" : "");
	c->count++;
	return 0;
}

int ext4_ls(struct ext4 *fs, const char *path)
{
	uint8_t inode[256] __attribute__((aligned(8)));
	uint32_t ino;
	uint8_t ft;
	struct ls_ctx ctx;
	int rc;

	fb_printf("\n=== ext4:%s ===\n", path);
	rc = ext4_lookup(fs, path, &ino, &ft);
	if (rc) {
		fb_printf("(not found rc=%d)\n", rc);
		return rc;
	}
	rc = read_inode(fs, ino, inode);
	if (rc)
		return rc;
	ctx.count = 0;
	walk_dir(fs, inode, ls_cb, &ctx);
	fb_printf("(%u entries)\n", ctx.count);
	return 0;
}

struct prefix_ctx {
	const char *prefix;
	unsigned pfx_len;
	char *best;
	unsigned cap;
	int found;
};

static int prefix_cb(const char *name, unsigned nlen, uint32_t ino, uint8_t ft,
		     void *v)
{
	struct prefix_ctx *c = v;

	(void)ino;
	if (ft == EXT4_FT_DIR || ft == EXT4_FT_SYMLINK || nlen < c->pfx_len)
		return 0;
	if (strncmp(name, c->prefix, c->pfx_len) != 0)
		return 0;
	if (nlen >= c->cap)
		return 0;
	if (!c->found || strcmp(name, c->best) > 0) {
		memcpy(c->best, name, nlen);
		c->best[nlen] = 0;
		c->found = 1;
	}
	return 0;
}

static int dir_cb_newest(const char *name, unsigned nlen, uint32_t ino, uint8_t ft,
			 void *v)
{
	struct prefix_ctx *c = v;

	(void)ino;
	if (ft != EXT4_FT_DIR || nlen == 0 || nlen >= c->cap)
		return 0;
	if (name[0] == '.' && (nlen == 1 || (nlen == 2 && name[1] == '.')))
		return 0;
	if (!c->found || strcmp(name, c->best) > 0) {
		memcpy(c->best, name, nlen);
		c->best[nlen] = 0;
		c->found = 1;
	}
	return 0;
}

int ext4_find_dir(struct ext4 *fs, const char *dir, char *best_name, unsigned cap)
{
	uint8_t inode[256] __attribute__((aligned(8)));
	uint32_t ino;
	uint8_t ft;
	struct prefix_ctx ctx;
	int rc;

	if (!fs || !fs->mounted || !dir || !best_name || cap < 2)
		return -1;
	best_name[0] = 0;
	rc = ext4_lookup(fs, dir, &ino, &ft);
	if (rc)
		return rc;
	rc = read_inode(fs, ino, inode);
	if (rc)
		return rc;
	ctx.prefix = "";
	ctx.pfx_len = 0;
	ctx.best = best_name;
	ctx.cap = cap;
	ctx.found = 0;
	walk_dir(fs, inode, dir_cb_newest, &ctx);
	return ctx.found ? 0 : -2;
}

int ext4_find_prefix(struct ext4 *fs, const char *dir, const char *prefix,
		     char *best_name, unsigned cap)
{
	uint8_t inode[256] __attribute__((aligned(8)));
	uint32_t ino;
	uint8_t ft;
	struct prefix_ctx ctx;
	int rc;

	if (!fs || !fs->mounted || !dir || !prefix || !best_name || cap < 2)
		return -1;
	best_name[0] = 0;
	rc = ext4_lookup(fs, dir, &ino, &ft);
	if (rc)
		return rc;
	rc = read_inode(fs, ino, inode);
	if (rc)
		return rc;
	ctx.prefix = prefix;
	ctx.pfx_len = (unsigned)strlen(prefix);
	ctx.best = best_name;
	ctx.cap = cap;
	ctx.found = 0;
	walk_dir(fs, inode, prefix_cb, &ctx);
	return ctx.found ? 0 : -2;
}
