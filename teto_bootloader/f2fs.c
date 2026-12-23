/*
 * Minimal F2FS read-only: superblock, checkpoint, NAT (+ journal), inode,
 * inline/regular dentries. Enough to read files from a GPT partition.
 */
#include "f2fs.h"
#include "blk.h"
#include "font_ter232n.h"
#include "minilibc.h"
#include "ufs.h"

#define F2FS_BLK                 4096u
#define F2FS_SUPER_MAGIC         0xF2F52010u
#define F2FS_SUPER_OFFSET        1024u
#define F2FS_NAME_LEN            255u
#define NAT_ENTRY_SIZE           9u
#define NAT_ENTRY_PER_BLOCK      (F2FS_BLK / NAT_ENTRY_SIZE) /* 455 */
#define ADDRS_PER_INODE          923u
#define ADDRS_PER_BLOCK          1018u
#define NIDS_PER_INODE           5u
#define NODE_FOOTER_SIZE         24u
#define SIZE_OF_I_NID            20u
#define OFFSET_OF_END_OF_I_EXT   360u
#define DEF_INLINE_RESERVED      1u
#define DEFAULT_INLINE_XATTR     50u
#define NR_DENTRY_IN_BLOCK       214u
#define SIZE_OF_DIR_ENTRY        11u
#define F2FS_SLOT_LEN            8u
#define SUM_ENTRIES              512u
#define SUMMARY_SIZE             7u
#define SUM_FOOTER_SIZE          5u
#define SUM_JOURNAL_SIZE \
	(F2FS_BLK - SUM_ENTRIES * SUMMARY_SIZE - SUM_FOOTER_SIZE)
#define NAT_JOURNAL_ENTRY_SIZE   13u
#define NAT_JOURNAL_ENTRIES \
	((SUM_JOURNAL_SIZE - 2u) / NAT_JOURNAL_ENTRY_SIZE)
#define CP_MIN_CHKSUM_OFFSET     0xC0u
#define CP_CHKSUM_OFFSET         (F2FS_BLK - 4u)
#define SIT_NAT_BITMAP_OFF       0xC0u

#define CP_UMOUNT_FLAG           0x00000001u
#define CP_COMPACT_SUM_FLAG      0x00000004u
#define CP_LARGE_NAT_BITMAP_FLAG 0x00000400u

#define F2FS_INLINE_XATTR        0x01u
#define F2FS_INLINE_DATA         0x02u
#define F2FS_INLINE_DENTRY       0x04u
#define F2FS_EXTRA_ATTR          0x20u

#define F2FS_FEATURE_ENCRYPT              0x00000001u
#define F2FS_FEATURE_FLEXIBLE_INLINE_XATTR 0x00000040u
#define FADVISE_ENCRYPT_BIT      0x04u

#define F2FS_FT_UNKNOWN          0u
#define F2FS_FT_REG_FILE         1u
#define F2FS_FT_DIR              2u

#define S_IFMT                   0170000u
#define S_IFDIR                  0040000u

#define NULL_ADDR                0u
#define NEW_ADDR                 0xffffffffu
#define COMPRESS_ADDR            0xfffffffeu

#define OFFSET_OF_I_EXT          348u /* f2fs_extent {fofs,blk,len} */

#define NAT_BITMAP_MAX           (64u * 1024u)

static uint8_t blk_a[F2FS_BLK] __attribute__((aligned(4096)));
static uint8_t blk_b[F2FS_BLK] __attribute__((aligned(4096)));
static uint8_t nat_bitmap_buf[NAT_BITMAP_MAX];

static uint32_t rd16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
	return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

/* IEEE CRC-32 (Linux crc32_le), seed = F2FS_SUPER_MAGIC for f2fs_crc32(). */
static uint32_t crc32_update(uint32_t crc, const void *data, unsigned len)
{
	const uint8_t *p = data;
	unsigned i, b;

	for (i = 0; i < len; i++) {
		crc ^= p[i];
		for (b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int)(crc & 1u));
	}
	return crc;
}

static uint32_t f2fs_crc32(const void *data, unsigned len)
{
	return crc32_update(F2FS_SUPER_MAGIC, data, len);
}

static int read_blk(const struct blkdev *part, uint32_t blk, void *dst)
{
	return blk_read(part, (uint64_t)blk * F2FS_BLK, dst, F2FS_BLK);
}

static int test_bit(uint32_t nr, const uint8_t *addr)
{
	return (addr[nr >> 3] >> (7 - (nr & 7))) & 1;
}

static int name_eq(const char *a, unsigned alen, const uint8_t *b, unsigned blen)
{
	unsigned i;

	if (alen != blen)
		return 0;
	for (i = 0; i < alen; i++)
		if ((uint8_t)a[i] != b[i])
			return 0;
	return 1;
}

/*
 * f2fs_super_block offsets (packed): log_blocksize@16, log_blocks_per_seg@20,
 * cp_blkaddr@76, nat_blkaddr@84, root_ino@96, cp_payload@1664, feature@2180.
 */
static int load_super(struct f2fs *fs, const struct blkdev *part)
{
	const uint8_t *sb;

	if (read_blk(part, 0, blk_a))
		return -10;
	sb = blk_a + F2FS_SUPER_OFFSET;
	if (rd32(sb) != F2FS_SUPER_MAGIC) {
		if (read_blk(part, 1, blk_a))
			return -11;
		sb = blk_a + F2FS_SUPER_OFFSET;
		if (rd32(sb) != F2FS_SUPER_MAGIC)
			return -12;
	}
	if (rd32(sb + 16) != 12)
		return -13;

	fs->log_blocks_per_seg = rd32(sb + 20);
	if (fs->log_blocks_per_seg == 0 || fs->log_blocks_per_seg > 12)
		return -14;
	fs->blocks_per_seg = 1u << fs->log_blocks_per_seg;
	fs->cp_blkaddr = rd32(sb + 76);
	fs->nat_blkaddr = rd32(sb + 84);
	fs->root_ino = rd32(sb + 96);
	fs->cp_payload = rd32(sb + 1664);
	fs->feature = rd32(sb + 2180);
	return 0;
}

static uint32_t cp_chksum(const uint8_t *cp)
{
	uint32_t ofs = rd32(cp + 0xA4);
	uint32_t crc;

	if (ofs < CP_MIN_CHKSUM_OFFSET || ofs > CP_CHKSUM_OFFSET)
		return 0;
	crc = f2fs_crc32(cp, ofs);
	if (ofs < CP_CHKSUM_OFFSET)
		crc = crc32_update(crc, cp + ofs + 4, F2FS_BLK - ofs - 4);
	return crc;
}

static int try_cp_pack(struct f2fs *fs, uint32_t head, uint64_t *ver_out)
{
	uint32_t total, crc_ofs, want, got;
	uint64_t v1, v2;

	if (read_blk(fs->part, head, blk_a))
		return -1;
	crc_ofs = rd32(blk_a + 0xA4);
	if (crc_ofs < CP_MIN_CHKSUM_OFFSET || crc_ofs > CP_CHKSUM_OFFSET)
		return -2;
	want = rd32(blk_a + crc_ofs);
	got = cp_chksum(blk_a);
	if (want != got)
		return -3;
	v1 = rd64(blk_a);
	total = rd32(blk_a + 0x88);
	if (total <= 2 || total > fs->blocks_per_seg)
		return -4;
	if (read_blk(fs->part, head + total - 1, blk_b))
		return -5;
	crc_ofs = rd32(blk_b + 0xA4);
	if (crc_ofs < CP_MIN_CHKSUM_OFFSET || crc_ofs > CP_CHKSUM_OFFSET)
		return -6;
	want = rd32(blk_b + crc_ofs);
	got = cp_chksum(blk_b);
	if (want != got)
		return -7;
	v2 = rd64(blk_b);
	if (v1 != v2)
		return -8;
	*ver_out = v1;
	return 0;
}

static int load_nat_bitmap(struct f2fs *fs, const uint8_t *head)
{
	uint32_t start, span, off, left, dst;

	fs->nat_bitmap_bytes = rd32(head + 0xA0);
	fs->sit_bitmap_bytes = rd32(head + 0x9C);
	if (fs->nat_bitmap_bytes == 0 || fs->nat_bitmap_bytes > NAT_BITMAP_MAX)
		return -20;

	if (fs->cp_flags & CP_LARGE_NAT_BITMAP_FLAG)
		start = SIT_NAT_BITMAP_OFF + 4;
	else if (fs->cp_payload > 0)
		start = SIT_NAT_BITMAP_OFF;
	else
		start = SIT_NAT_BITMAP_OFF + fs->sit_bitmap_bytes;

	span = (1u + fs->cp_payload) * F2FS_BLK;
	if (start >= span || fs->nat_bitmap_bytes > span - start)
		return -21;

	/* Copy bitmap bytes across CP head (+ optional payload blocks). */
	off = start;
	left = fs->nat_bitmap_bytes;
	dst = 0;
	while (left) {
		uint32_t blk_idx = off / F2FS_BLK;
		uint32_t in_off = off % F2FS_BLK;
		uint32_t chunk = F2FS_BLK - in_off;
		const uint8_t *src;

		if (chunk > left)
			chunk = left;
		if (blk_idx == 0) {
			src = head + in_off;
		} else {
			if (blk_idx > fs->cp_payload)
				return -22;
			if (read_blk(fs->part, fs->cp_head + blk_idx, blk_b))
				return -23;
			src = blk_b + in_off;
		}
		memcpy(nat_bitmap_buf + dst, src, chunk);
		dst += chunk;
		off += chunk;
		left -= chunk;
	}
	fs->nat_bitmap = nat_bitmap_buf;
	return 0;
}

static int load_nat_journal(struct f2fs *fs)
{
	uint32_t sum_blk = fs->cp_head + fs->cp_pack_start_sum;
	unsigned base, n, i, room;
	int compact = (fs->cp_flags & CP_COMPACT_SUM_FLAG) != 0;

	if (read_blk(fs->part, sum_blk, blk_b))
		return -30;
	base = compact ? 0u : (SUM_ENTRIES * SUMMARY_SIZE);
	if (base + 2 > F2FS_BLK)
		return -31;
	n = rd16(blk_b + base);
	room = (F2FS_BLK - base - 2) / NAT_JOURNAL_ENTRY_SIZE;
	if (n > NAT_JOURNAL_ENTRIES)
		n = NAT_JOURNAL_ENTRIES;
	if (n > room)
		n = room;
	if (n > 64)
		n = 64;
	fs->nat_journal_n = (uint16_t)n;
	for (i = 0; i < n; i++) {
		const uint8_t *e = blk_b + base + 2 + i * NAT_JOURNAL_ENTRY_SIZE;

		fs->nat_journal[i].nid = rd32(e);
		fs->nat_journal[i].version = e[4];
		fs->nat_journal[i].ino = rd32(e + 5);
		fs->nat_journal[i].block_addr = rd32(e + 9);
	}
	return 0;
}

static uint32_t current_nat_addr(const struct f2fs *fs, uint32_t nid)
{
	uint32_t block_off = nid / NAT_ENTRY_PER_BLOCK;
	uint32_t block_addr = fs->nat_blkaddr + (block_off << 1) -
			      (block_off & (fs->blocks_per_seg - 1));

	if (block_off / 8 < fs->nat_bitmap_bytes &&
	    test_bit(block_off, fs->nat_bitmap))
		block_addr += fs->blocks_per_seg;
	return block_addr;
}

static int nat_lookup(struct f2fs *fs, uint32_t nid, uint32_t *blk_out)
{
	unsigned i;
	uint32_t page, slot, o;

	for (i = 0; i < fs->nat_journal_n; i++) {
		if (fs->nat_journal[i].nid == nid) {
			if (!fs->nat_journal[i].block_addr)
				return -40;
			*blk_out = fs->nat_journal[i].block_addr;
			return 0;
		}
	}
	page = current_nat_addr(fs, nid);
	if (read_blk(fs->part, page, blk_b))
		return -41;
	slot = nid % NAT_ENTRY_PER_BLOCK;
	o = slot * NAT_ENTRY_SIZE;
	*blk_out = rd32(blk_b + o + 5);
	if (!*blk_out)
		return -42;
	return 0;
}

/* node page → footer at end */
static const uint8_t *node_footer(const uint8_t *node)
{
	return node + F2FS_BLK - NODE_FOOTER_SIZE;
}

static int read_inode(struct f2fs *fs, uint32_t ino, uint8_t *node_out)
{
	uint32_t blk;
	int rc = nat_lookup(fs, ino, &blk);

	if (rc)
		return rc;
	if (read_blk(fs->part, blk, node_out))
		return -50;
	if (rd32(node_footer(node_out)) != ino)
		return -51; /* footer.nid */
	if (rd32(node_footer(node_out) + 4) != ino)
		return -52; /* footer.ino — inode page */
	return 0;
}

static int inode_extra_isize(const uint8_t *node)
{
	uint8_t inl = node[3]; /* i_inline */
	unsigned bytes;

	if (!(inl & F2FS_EXTRA_ATTR))
		return 0;
	bytes = rd16(node + OFFSET_OF_END_OF_I_EXT);
	if (bytes < 4 || (bytes & 3) || bytes / 4u >= ADDRS_PER_INODE)
		return 0;
	return (int)(bytes / 4u);
}

static int inode_inline_xattr_addrs(const struct f2fs *fs, const uint8_t *node)
{
	uint8_t inl = node[3];
	int extra, n;

	if (!(inl & F2FS_INLINE_XATTR))
		return 0;
	extra = inode_extra_isize(node);
	if ((fs->feature & F2FS_FEATURE_FLEXIBLE_INLINE_XATTR) && extra > 0) {
		n = (int)rd16(node + OFFSET_OF_END_OF_I_EXT + 2);
		if (n < 0 || n >= (int)ADDRS_PER_INODE)
			return 0;
		return n;
	}
	return (int)DEFAULT_INLINE_XATTR;
}

static int inode_addrs(const struct f2fs *fs, const uint8_t *node)
{
	int n = (int)ADDRS_PER_INODE - inode_extra_isize(node) -
		inode_inline_xattr_addrs(fs, node);

	return n > 0 ? n : 0;
}

static uint32_t inode_addr_at(const uint8_t *node, int extra, uint32_t index)
{
	const uint8_t *p = node + OFFSET_OF_END_OF_I_EXT +
			   (unsigned)extra * 4u + index * 4u;

	return rd32(p);
}

static const uint8_t *inode_inline_data_base(const struct f2fs *fs,
					     const uint8_t *node)
{
	int extra = inode_extra_isize(node);

	(void)fs;
	/* i_addr[extra + DEF_INLINE_RESERVED] */
	return node + OFFSET_OF_END_OF_I_EXT + (unsigned)extra * 4u +
	       DEF_INLINE_RESERVED * 4u;
}

static unsigned inode_inline_data_max(const struct f2fs *fs, const uint8_t *node)
{
	int n = inode_addrs(fs, node) - (int)DEF_INLINE_RESERVED;

	return n > 0 ? (unsigned)n * 4u : 0u;
}

static const uint32_t *inode_i_nid(const uint8_t *node)
{
	return (const uint32_t *)(node + F2FS_BLK - NODE_FOOTER_SIZE -
				  SIZE_OF_I_NID);
}

static uint64_t inode_size(const uint8_t *node)
{
	return rd64(node + 16);
}

static uint16_t inode_mode(const uint8_t *node)
{
	return (uint16_t)rd16(node);
}

static uint8_t inode_advise(const uint8_t *node)
{
	return node[2];
}

static uint8_t inode_inline(const uint8_t *node)
{
	return node[3];
}

static int read_node_page(struct f2fs *fs, uint32_t nid, uint8_t *dst)
{
	uint32_t page;

	if (!nid)
		return -61;
	if (nat_lookup(fs, nid, &page))
		return -62;
	if (read_blk(fs->part, page, dst))
		return -63;
	return 0;
}

/* i_ext: cached contiguous extent — common for freshly written large files. */
static int extent_blkaddr(const uint8_t *inode_node, uint32_t index,
			  uint32_t *addr_out)
{
	uint32_t fofs = rd32(inode_node + OFFSET_OF_I_EXT);
	uint32_t blk = rd32(inode_node + OFFSET_OF_I_EXT + 4);
	uint32_t len = rd32(inode_node + OFFSET_OF_I_EXT + 8);

	if (!len || !blk || blk == NEW_ADDR || blk == COMPRESS_ADDR)
		return 0;
	if (index < fofs || index >= fofs + len)
		return 0;
	*addr_out = blk + (index - fofs);
	return 1;
}

static int get_data_blkaddr(struct f2fs *fs, const uint8_t *inode_node,
			    uint32_t index, uint32_t *addr_out)
{
	int naddr = inode_addrs(fs, inode_node);
	int extra = inode_extra_isize(inode_node);
	const uint8_t *nidp = (const uint8_t *)inode_i_nid(inode_node);
	uint32_t ni, di, dnode_idx, ofs, dnid;
	uint8_t *dn = blk_b;
	int rc;

	if (extent_blkaddr(inode_node, index, addr_out))
		return 0;

	if ((int)index < naddr) {
		*addr_out = inode_addr_at(inode_node, extra, index);
		return 0;
	}
	index -= (uint32_t)naddr;

	/* direct node 0 / 1 */
	if (index < ADDRS_PER_BLOCK) {
		ni = rd32(nidp + 0);
		di = index;
		rc = read_node_page(fs, ni, dn);
		if (rc)
			return rc;
		*addr_out = rd32(dn + di * 4u);
		return 0;
	}
	if (index < 2u * ADDRS_PER_BLOCK) {
		ni = rd32(nidp + 4);
		di = index - ADDRS_PER_BLOCK;
		rc = read_node_page(fs, ni, dn);
		if (rc)
			return rc;
		*addr_out = rd32(dn + di * 4u);
		return 0;
	}
	index -= 2u * ADDRS_PER_BLOCK;

	/* indirect node 0 */
	if (index < ADDRS_PER_BLOCK * ADDRS_PER_BLOCK) {
		dnode_idx = index / ADDRS_PER_BLOCK;
		ofs = index % ADDRS_PER_BLOCK;
		ni = rd32(nidp + 8);
		rc = read_node_page(fs, ni, dn);
		if (rc)
			return rc;
		dnid = rd32(dn + dnode_idx * 4u);
		rc = read_node_page(fs, dnid, dn);
		if (rc)
			return rc;
		*addr_out = rd32(dn + ofs * 4u);
		return 0;
	}
	index -= ADDRS_PER_BLOCK * ADDRS_PER_BLOCK;

	/* indirect node 1 */
	if (index < ADDRS_PER_BLOCK * ADDRS_PER_BLOCK) {
		dnode_idx = index / ADDRS_PER_BLOCK;
		ofs = index % ADDRS_PER_BLOCK;
		ni = rd32(nidp + 12);
		rc = read_node_page(fs, ni, dn);
		if (rc)
			return rc;
		dnid = rd32(dn + dnode_idx * 4u);
		rc = read_node_page(fs, dnid, dn);
		if (rc)
			return rc;
		*addr_out = rd32(dn + ofs * 4u);
		return 0;
	}

	return -60; /* double-indirect not needed for boot files */
}

static int dentry_bit(const uint8_t *bitmap, unsigned bit)
{
	return (bitmap[bit / 8u] >> (bit & 7u)) & 1;
}

/*
 * Regular dentry block: bitmap[27] + reserved[3] + entry[214]*11 + name[214]*8
 * Inline (default): bitmap[23] + reserved[7] + entry[182]*11 + name[182]*8
 */
struct dentry_ptr {
	const uint8_t *bitmap;
	const uint8_t *dentry;
	const uint8_t *filename;
	unsigned max;
};

static void make_dentry_ptr_block(struct dentry_ptr *d, const uint8_t *blk)
{
	d->bitmap = blk;
	d->dentry = blk + 27 + 3;
	d->filename = d->dentry + NR_DENTRY_IN_BLOCK * SIZE_OF_DIR_ENTRY;
	d->max = NR_DENTRY_IN_BLOCK;
}

static void make_dentry_ptr_inline(struct dentry_ptr *d, const uint8_t *base,
				   unsigned bytes)
{
	/* default inline: 23+7+182*11+182*8 = 3488 */
	unsigned entries = 182;

	if (bytes < 40)
		entries = 2;
	else if (bytes < 3488)
		entries = (bytes - 30) / (SIZE_OF_DIR_ENTRY + F2FS_SLOT_LEN);
	d->bitmap = base;
	d->dentry = base + ((entries + 7) / 8) +
		    (bytes >= 3488 ? 7 : (bytes - ((entries + 7) / 8) -
					  entries * (SIZE_OF_DIR_ENTRY + F2FS_SLOT_LEN)));
	/* Prefer the documented default layout when size matches. */
	if (bytes >= 3488) {
		d->bitmap = base;
		d->dentry = base + 23 + 7;
		d->filename = d->dentry + 182 * SIZE_OF_DIR_ENTRY;
		d->max = 182;
	} else {
		unsigned bsz = (entries + 7) / 8;
		unsigned rsv = bytes - bsz - entries * (SIZE_OF_DIR_ENTRY + F2FS_SLOT_LEN);

		d->bitmap = base;
		d->dentry = base + bsz + rsv;
		d->filename = d->dentry + entries * SIZE_OF_DIR_ENTRY;
		d->max = entries;
	}
}

typedef int (*dentry_cb)(const char *name, unsigned nlen, uint32_t ino,
			 uint8_t ftype, void *ctx);

static int walk_dentries(const struct dentry_ptr *d, dentry_cb cb, void *ctx)
{
	unsigned bit = 0;

	while (bit < d->max) {
		const uint8_t *de;
		unsigned nlen, slots, i;
		char name[F2FS_NAME_LEN + 1];
		uint32_t ino;
		uint8_t ft;
		int rc;

		if (!dentry_bit(d->bitmap, bit)) {
			bit++;
			continue;
		}
		de = d->dentry + bit * SIZE_OF_DIR_ENTRY;
		nlen = rd16(de + 8);
		ft = de[10];
		ino = rd32(de + 4);
		if (!nlen || nlen > F2FS_NAME_LEN) {
			bit++;
			continue;
		}
		slots = (nlen + F2FS_SLOT_LEN - 1) / F2FS_SLOT_LEN;
		if (bit + slots > d->max)
			break;
		for (i = 0; i < nlen; i++)
			name[i] = (char)d->filename[bit * F2FS_SLOT_LEN + i];
		name[nlen] = 0;
		rc = cb(name, nlen, ino, ft, ctx);
		if (rc)
			return rc;
		bit += slots;
	}
	return 0;
}

static int foreach_dir_dentry(struct f2fs *fs, const uint8_t *inode_node,
			      dentry_cb cb, void *ctx)
{
	uint8_t inl = inode_inline(inode_node);
	uint64_t size = inode_size(inode_node);
	struct dentry_ptr dp;
	uint32_t nblks, bi;
	int rc;

	if (inode_advise(inode_node) & FADVISE_ENCRYPT_BIT)
		return -70; /* encrypted — names unreadable */

	if (inl & F2FS_INLINE_DENTRY) {
		const uint8_t *base = inode_inline_data_base(fs, inode_node);
		unsigned max_inline = inode_inline_data_max(fs, inode_node);

		if (size > max_inline)
			size = max_inline;
		make_dentry_ptr_inline(&dp, base, (unsigned)size);
		return walk_dentries(&dp, cb, ctx);
	}

	nblks = (uint32_t)((size + F2FS_BLK - 1) / F2FS_BLK);
	for (bi = 0; bi < nblks; bi++) {
		uint32_t ba;

		rc = get_data_blkaddr(fs, inode_node, bi, &ba);
		if (rc)
			return rc;
		if (ba == NULL_ADDR || ba == NEW_ADDR)
			continue;
		if (read_blk(fs->part, ba, blk_a))
			return -71;
		make_dentry_ptr_block(&dp, blk_a);
		rc = walk_dentries(&dp, cb, ctx);
		if (rc)
			return rc;
	}
	return 0;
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

	if (name_eq(c->want, c->want_len, (const uint8_t *)name, nlen)) {
		c->ino = ino;
		c->ft = ft;
		c->found = 1;
		return 1; /* stop */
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
	fb_printf("  %s%s\n", name, ft == F2FS_FT_DIR ? "/" : "");
	c->count++;
	return 0;
}

int f2fs_mount(struct f2fs *fs, const struct blkdev *part)
{
	uint64_t v1 = 0, v2 = 0;
	uint32_t head1, head2;
	int r1, r2;
	const uint8_t *head;

	memset(fs, 0, sizeof(*fs));
	fs->part_store = *part;
	fs->part = &fs->part_store;

	r1 = load_super(fs, fs->part);
	if (r1) {
		fb_printf("f2fs: super fail %d\n", r1);
		return r1;
	}

	head1 = fs->cp_blkaddr;
	head2 = fs->cp_blkaddr + fs->blocks_per_seg;
	r1 = try_cp_pack(fs, head1, &v1);
	r2 = try_cp_pack(fs, head2, &v2);
	if (r1 && r2) {
		fb_printf("f2fs: no valid CP (%d/%d)\n", r1, r2);
		return -100;
	}
	if (!r1 && (r2 || v1 >= v2))
		fs->cp_head = head1;
	else
		fs->cp_head = head2;

	if (read_blk(fs->part, fs->cp_head, blk_a))
		return -101;
	head = blk_a;
	fs->cp_flags = rd32(head + 0x84);
	fs->cp_pack_start_sum = rd32(head + 0x8C);

	r1 = load_nat_bitmap(fs, head);
	if (r1) {
		fb_printf("f2fs: nat bitmap %d\n", r1);
		return r1;
	}
	r1 = load_nat_journal(fs);
	if (r1) {
		fb_printf("f2fs: nat journal %d\n", r1);
		return r1;
	}

	fs->mounted = 1;
	fb_printf("f2fs: RO ok root=%u%s%s\n", fs->root_ino,
		  (fs->feature & F2FS_FEATURE_ENCRYPT) ? " encrypt" : "",
		  (fs->cp_flags & CP_UMOUNT_FLAG) ? "" : " dirty");
	return 0;
}

int f2fs_lookup(struct f2fs *fs, const char *path, uint32_t *ino_out,
		uint8_t *ft_out)
{
	uint8_t node[F2FS_BLK] __attribute__((aligned(4096)));
	uint32_t ino;
	uint8_t ft = F2FS_FT_DIR;
	const char *p;
	int rc;

	if (!fs->mounted)
		return -1;
	ino = fs->root_ino;
	p = path;
	while (*p == '/')
		p++;
	if (!*p) {
		*ino_out = ino;
		if (ft_out)
			*ft_out = F2FS_FT_DIR;
		return 0;
	}

	for (;;) {
		const char *slash;
		unsigned len;
		struct lookup_ctx ctx;

		slash = p;
		while (*slash && *slash != '/')
			slash++;
		len = (unsigned)(slash - p);
		if (!len)
			break;

		rc = read_inode(fs, ino, node);
		if (rc)
			return rc;
		if ((inode_mode(node) & S_IFMT) != S_IFDIR)
			return -2;

		ctx.want = p;
		ctx.want_len = len;
		ctx.found = 0;
		rc = foreach_dir_dentry(fs, node, lookup_cb, &ctx);
		if (rc == -70)
			return -70;
		if (rc < 0)
			return rc; /* readdir/blkaddr error — not "not found" */
		if (!ctx.found)
			return -3;
		ino = ctx.ino;
		ft = ctx.ft;

		p = slash;
		while (*p == '/')
			p++;
		if (!*p)
			break;
		if (ft != F2FS_FT_DIR)
			return -4;
	}
	*ino_out = ino;
	if (ft_out)
		*ft_out = ft;
	return 0;
}

int f2fs_ls(struct f2fs *fs, const char *path)
{
	uint8_t node[F2FS_BLK] __attribute__((aligned(4096)));
	uint32_t ino;
	uint8_t ft;
	struct ls_ctx ctx;
	int rc;

	fb_print_set_color(FB_COLOR_CYAN, FB_COLOR_BLACK);
	fb_printf("\n=== f2fs:%s ===\n", path);
	fb_print_set_color(FB_COLOR_WHITE, FB_COLOR_BLACK);

	rc = f2fs_lookup(fs, path, &ino, &ft);
	if (rc == -70) {
		fb_printf("(encrypted — need keys)\n");
		return rc;
	}
	if (rc == -3) {
		fb_printf("(not found)\n");
		return rc;
	}
	if (rc) {
		fb_printf("(lookup fail %d)\n", rc);
		return rc;
	}
	if (ft != F2FS_FT_DIR) {
		fb_printf("(not a directory)\n");
		return -5;
	}
	rc = read_inode(fs, ino, node);
	if (rc) {
		fb_printf("(inode fail %d)\n", rc);
		return rc;
	}
	ctx.count = 0;
	rc = foreach_dir_dentry(fs, node, ls_cb, &ctx);
	if (rc == -70) {
		fb_printf("(encrypted dir)\n");
		return rc;
	}
	if (rc) {
		fb_printf("(readdir fail %d)\n", rc);
		return rc;
	}
	if (!ctx.count)
		fb_printf("  (empty)\n");
	else
		fb_printf("(%u entries)\n", ctx.count);
	return 0;
}

static void print_text_chunk(const uint8_t *p, unsigned n)
{
	char line[128];
	unsigned i = 0, o = 0;

	while (i < n) {
		unsigned char c = p[i++];

		if (c == '\n' || o >= sizeof(line) - 1) {
			line[o] = 0;
			fb_printf("%s\n", line);
			o = 0;
			if (c == '\n')
				continue;
		}
		if (c == '\r')
			continue;
		if (c == '\t')
			c = ' ';
		line[o++] = (c >= 32 && c < 127) ? (char)c : '.';
	}
	if (o) {
		line[o] = 0;
		fb_printf("%s\n", line);
	}
}

int f2fs_cat(struct f2fs *fs, const char *path, uint32_t max_bytes)
{
	uint8_t node[F2FS_BLK] __attribute__((aligned(4096)));
	uint32_t ino;
	uint8_t ft;
	uint64_t size;
	uint32_t to_read, left, off;
	int rc;

	if (!max_bytes)
		max_bytes = F2FS_BLK;

	fb_print_set_color(FB_COLOR_CYAN, FB_COLOR_BLACK);
	fb_printf("\n=== f2fs:%s ===\n", path);
	fb_print_set_color(FB_COLOR_WHITE, FB_COLOR_BLACK);

	rc = f2fs_lookup(fs, path, &ino, &ft);
	if (rc == -70) {
		fb_printf("(encrypted — need keys)\n");
		return rc;
	}
	if (rc == -3) {
		fb_printf("(not found)\n");
		return rc;
	}
	if (rc) {
		fb_printf("(lookup fail %d)\n", rc);
		return rc;
	}
	if (ft == F2FS_FT_DIR) {
		fb_printf("(is a directory)\n");
		return -5;
	}

	rc = read_inode(fs, ino, node);
	if (rc) {
		fb_printf("(inode fail %d)\n", rc);
		return rc;
	}
	if (inode_advise(node) & FADVISE_ENCRYPT_BIT) {
		fb_printf("(encrypted file)\n");
		return -70;
	}

	size = inode_size(node);
	to_read = (size > max_bytes) ? max_bytes : (uint32_t)size;
	if (!to_read) {
		fb_printf("(empty)\n");
		return 0;
	}

	if (inode_inline(node) & F2FS_INLINE_DATA) {
		const uint8_t *base = inode_inline_data_base(fs, node);
		unsigned max_inline = inode_inline_data_max(fs, node);

		if (to_read > max_inline)
			to_read = max_inline;
		print_text_chunk(base, to_read);
	} else {
		left = to_read;
		off = 0;
		while (left) {
			uint32_t bi = off / F2FS_BLK;
			uint32_t in_off = off % F2FS_BLK;
			uint32_t chunk = F2FS_BLK - in_off;
			uint32_t ba;

			if (chunk > left)
				chunk = left;
			rc = get_data_blkaddr(fs, node, bi, &ba);
			if (rc) {
				fb_printf("(blkaddr fail %d)\n", rc);
				return rc;
			}
			if (ba == NULL_ADDR || ba == NEW_ADDR || ba == COMPRESS_ADDR) {
				fb_printf("(hole/compress @%u ba=%x)\n", off, ba);
				return -80;
			}
			rc = read_blk(fs->part, ba, blk_a);
			if (rc) {
				fb_printf("(read fail ba=%u rc=%d)\n", ba, rc);
				return -81;
			}
			print_text_chunk(blk_a + in_off, chunk);
			off += chunk;
			left -= chunk;
		}
	}

	if (size > to_read)
		fb_printf("(... truncated, %lu B total)\n",
			  (unsigned long)size);
	return 0;
}

int f2fs_read_file(struct f2fs *fs, const char *path, void *dst,
		   uint32_t dst_cap, uint32_t *out_size)
{
	static uint8_t node[F2FS_BLK] __attribute__((aligned(4096)));
	uint8_t *out = dst;
	uint32_t ino, left, off, nblks, bi;
	uint8_t ft;
	uint64_t size;
	int rc;

	if (!fs->mounted || !dst || !out_size)
		return -1;

	rc = f2fs_lookup(fs, path, &ino, &ft);
	if (rc)
		return rc;
	if (ft == F2FS_FT_DIR)
		return -5;

	rc = read_inode(fs, ino, node);
	if (rc)
		return rc;
	if (inode_advise(node) & FADVISE_ENCRYPT_BIT)
		return -70;

	size = inode_size(node);
	if (size > dst_cap) {
		fb_printf("f2fs: %s too big (%lu > %u)\n", path,
			  (unsigned long)size, dst_cap);
		return -82;
	}
	left = (uint32_t)size;
	*out_size = left;
	if (!left)
		return 0;

	if (inode_inline(node) & F2FS_INLINE_DATA) {
		const uint8_t *base = inode_inline_data_base(fs, node);
		unsigned max_inline = inode_inline_data_max(fs, node);

		if (left > max_inline)
			return -83;
		memcpy(out, base, left);
		return 0;
	}

	nblks = (left + F2FS_BLK - 1) / F2FS_BLK;
	off = 0;
	bi = 0;
	while (bi < nblks) {
		uint32_t ba0, run, i, chunk;

		rc = get_data_blkaddr(fs, node, bi, &ba0);
		if (rc) {
			fb_printf("f2fs: blkaddr %s @%u rc=%d\n", path, bi, rc);
			return rc;
		}
		if (ba0 == NULL_ADDR || ba0 == NEW_ADDR || ba0 == COMPRESS_ADDR) {
			fb_printf("f2fs: hole/compress %s @%u ba=%x\n", path, bi,
				  ba0);
			return -80;
		}

		/* coalesce contiguous physical blocks (max 1 MiB / UFS cmd) */
		run = 1;
		while (bi + run < nblks && run < UFS_MAX_BLOCKS) {
			uint32_t ba;

			rc = get_data_blkaddr(fs, node, bi + run, &ba);
			if (rc || ba != ba0 + run)
				break;
			run++;
		}

		chunk = run * F2FS_BLK;
		if (chunk > left)
			chunk = left;

		if (!((uintptr_t)(out + off) & 0xfffu)) {
			rc = blk_read(fs->part, (uint64_t)ba0 * F2FS_BLK,
				      out + off, chunk);
			if (rc) {
				fb_printf("f2fs: read %s ba=%u n=%u rc=%d\n",
					  path, ba0, run, rc);
				return -81;
			}
		} else {
			for (i = 0; i < run; i++) {
				uint32_t n = F2FS_BLK;
				uint32_t o = off + i * F2FS_BLK;

				if (n > left - i * F2FS_BLK)
					n = left - i * F2FS_BLK;
				rc = read_blk(fs->part, ba0 + i, blk_a);
				if (rc) {
					fb_printf("f2fs: read %s ba=%u rc=%d\n",
						  path, ba0 + i, rc);
					return -81;
				}
				memcpy(out + o, blk_a, n);
			}
		}

		off += chunk;
		left -= chunk;
		bi += run;
		if ((bi & 0xffu) == 0)
			fb_printf(".");
	}
	return 0;
}
