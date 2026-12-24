/*
 * GPT partition lookup and read over UFS (logical block = 4096).
 *
 * A large read DMAs straight to the destination when it is 4 KiB aligned.
 * Otherwise it goes through a 1 MiB bounce buffer plus memcpy.
 */
#include "gpt.h"
#include "minilibc.h"
#include "ufs.h"

#define GPT_MAX_ENTRIES 256u
#define BOUNCE_SIZE     (UFS_MAX_BLOCKS * UFS_BLOCK_SIZE)

static uint8_t bounce[BOUNCE_SIZE] __attribute__((aligned(4096)));

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
	return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static int guid_zero(const uint8_t *g)
{
	for (int i = 0; i < 16; i++) {
		if (g[i])
			return 0;
	}
	return 1;
}

static void name_from_utf16(char *dst, unsigned dst_n, const uint8_t *utf16, unsigned chars)
{
	unsigned i, n = chars;
	if (n >= dst_n)
		n = dst_n - 1;
	for (i = 0; i < n; i++) {
		uint8_t ch = utf16[i * 2];
		if (ch == 0)
			break;
		dst[i] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '?';
	}
	dst[i] = 0;
}

static int name_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static void str_copy(char *dst, unsigned dst_n, const char *src)
{
	unsigned i = 0;
	if (!dst_n)
		return;
	while (src[i] && i + 1 < dst_n) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = 0;
}

int gpt_find_lun(uint8_t lun, const char *name, struct gpt_part *out)
{
	uint64_t entry_lba;
	uint32_t num_entries, entry_size, blks;
	int rc;

	/* GPT header is LBA 1 */
	rc = ufs_read_blocks(lun, 1, 1, bounce);
	if (rc)
		return rc;
	if (memcmp(bounce, "EFI PART", 8) != 0)
		return -10;

	entry_lba = rd64(bounce + 72);
	num_entries = rd32(bounce + 80);
	entry_size = rd32(bounce + 84);

	if (entry_size < 128 || entry_size > UFS_BLOCK_SIZE ||
	    (UFS_BLOCK_SIZE % entry_size) != 0)
		return -11;
	if (num_entries > GPT_MAX_ENTRIES)
		num_entries = GPT_MAX_ENTRIES;
	if (num_entries == 0)
		return -12;

	/* whole entry array in one command (max 256 * 4096 B = 1 MiB) */
	blks = (num_entries * entry_size + UFS_BLOCK_SIZE - 1) / UFS_BLOCK_SIZE;
	rc = ufs_read_blocks(lun, (uint32_t)entry_lba, blks, bounce);
	if (rc)
		return rc;

	for (uint32_t i = 0; i < num_entries; i++) {
		const uint8_t *e = bounce + i * entry_size;
		char pname[37];

		if (guid_zero(e))
			continue;
		name_from_utf16(pname, sizeof(pname), e + 56, 36);
		if (!name_eq(pname, name))
			continue;

		if (out) {
			uint64_t first = rd64(e + 32);
			uint64_t last = rd64(e + 40);
			uint64_t blocks = (last >= first) ? (last - first + 1) : 0;

			out->lun = lun;
			str_copy(out->name, sizeof(out->name), pname);
			out->first_lba = first;
			out->last_lba = last;
			out->size_bytes = blocks * (uint64_t)UFS_BLOCK_SIZE;
		}
		return 0;
	}
	return -13;
}

int gpt_find(const char *name, struct gpt_part *out)
{
	uint8_t lun;

	if (gpt_find_lun(0, name, out) == 0)
		return 0;
	for (lun = 1; lun < 6; lun++) {
		if (gpt_find_lun(lun, name, out) == 0)
			return 0;
	}
	return -13;
}

static int gpt_list_lun(uint8_t lun, struct gpt_part *out, unsigned cap, unsigned *n)
{
	uint64_t entry_lba;
	uint32_t num_entries, entry_size, blks;
	int rc;

	rc = ufs_read_blocks(lun, 1, 1, bounce);
	if (rc)
		return rc;
	if (memcmp(bounce, "EFI PART", 8) != 0)
		return -10;

	entry_lba = rd64(bounce + 72);
	num_entries = rd32(bounce + 80);
	entry_size = rd32(bounce + 84);

	if (entry_size < 128 || entry_size > UFS_BLOCK_SIZE ||
	    (UFS_BLOCK_SIZE % entry_size) != 0)
		return -11;
	if (num_entries > GPT_MAX_ENTRIES)
		num_entries = GPT_MAX_ENTRIES;
	if (num_entries == 0)
		return -12;

	blks = (num_entries * entry_size + UFS_BLOCK_SIZE - 1) / UFS_BLOCK_SIZE;
	rc = ufs_read_blocks(lun, (uint32_t)entry_lba, blks, bounce);
	if (rc)
		return rc;

	for (uint32_t i = 0; i < num_entries && *n < cap; i++) {
		const uint8_t *e = bounce + i * entry_size;
		char pname[37];
		uint64_t first, last, blocks;

		if (guid_zero(e))
			continue;
		name_from_utf16(pname, sizeof(pname), e + 56, 36);
		first = rd64(e + 32);
		last = rd64(e + 40);
		blocks = (last >= first) ? (last - first + 1) : 0;
		if (!blocks)
			continue;

		out[*n].lun = lun;
		str_copy(out[*n].name, sizeof(out[*n].name), pname);
		out[*n].first_lba = first;
		out[*n].last_lba = last;
		out[*n].size_bytes = blocks * (uint64_t)UFS_BLOCK_SIZE;
		(*n)++;
	}
	return 0;
}

int gpt_list(struct gpt_part *out, unsigned cap, unsigned *n_out)
{
	unsigned n = 0;
	uint8_t lun;

	if (!out || !cap || !n_out)
		return -1;
	*n_out = 0;
	for (lun = 0; lun < 6; lun++)
		gpt_list_lun(lun, out, cap, &n);
	*n_out = n;
	return n ? 0 : -13;
}

int gpt_find_slotted(uint8_t lun, const char *base_name, char slot, struct gpt_part *out)
{
	char full[37];
	unsigned i = 0;

	if (slot == 'a' || slot == 'b') {
		while (base_name[i] && i + 3 < sizeof(full)) {
			full[i] = base_name[i];
			i++;
		}
		full[i++] = '_';
		full[i++] = slot;
		full[i] = 0;

		if (gpt_find_lun(lun, full, out) == 0)
			return 0;
	}

	return gpt_find_lun(lun, base_name, out);
}

int gpt_read(const struct gpt_part *part, uint64_t byte_off, void *dst, uint32_t len)
{
	uint8_t *out = (uint8_t *)dst;

	if (!part)
		return -1;
	if (byte_off > part->size_bytes || len > part->size_bytes - byte_off)
		return -2;

	while (len) {
		uint32_t skip = (uint32_t)(byte_off % UFS_BLOCK_SIZE);
		uint64_t abs_lba = part->first_lba + byte_off / UFS_BLOCK_SIZE;
		uint32_t lba, chunk, nblk;
		int rc;

		/* READ(10) uses a 32-bit LBA */
		if (abs_lba > 0xffffffffULL)
			return -6;
		lba = (uint32_t)abs_lba;

		if (!skip && len >= UFS_BLOCK_SIZE && !((uintptr_t)out & 0xfffu)) {
			/* fast path: whole blocks, DMA straight to the destination */
			nblk = len / UFS_BLOCK_SIZE;
			if (nblk > UFS_MAX_BLOCKS)
				nblk = UFS_MAX_BLOCKS;
			rc = ufs_read_blocks(part->lun, lba, nblk, out);
			if (rc)
				return rc;
			chunk = nblk * UFS_BLOCK_SIZE;
		} else {
			/* unaligned start, end, or destination: bounce buffer */
			chunk = BOUNCE_SIZE - skip;
			if (chunk > len)
				chunk = len;
			nblk = (skip + chunk + UFS_BLOCK_SIZE - 1) / UFS_BLOCK_SIZE;
			rc = ufs_read_blocks(part->lun, lba, nblk, bounce);
			if (rc)
				return rc;
			memcpy(out, bounce + skip, chunk);
		}

		out += chunk;
		byte_off += chunk;
		len -= chunk;
	}
	return 0;
}

int gpt_write_first_block(const struct gpt_part *part, const void *src)
{
	int rc;

	if (!part || !src)
		return -1;
	if (part->size_bytes < UFS_BLOCK_SIZE)
		return -2;
	if ((uintptr_t)src & 0xfffu)
		return -3;
	if (part->first_lba > 0xffffffffULL)
		return -6;
	rc = ufs_write_lba(part->lun, (uint32_t)part->first_lba, src);
	if (rc)
		return rc;
	return ufs_sync_cache(part->lun);
}
