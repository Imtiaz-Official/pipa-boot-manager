/*
 * UFS I/O via ABL's existing transfer list (SM8250 / pipa).
 *
 * Do NOT: UTRLRSR=0, rewrite UTRLBA, HCE toggle, PHY/regulators.
 *
 * One READ(10) or WRITE(10) moves up to UFS_MAX_BLOCKS (1 MiB) straight
 * to or from the buffer. The PRDT has up to 4 entries of 256 KiB (DBC limit).
 */
#include "ufs.h"

#define UFS_BASE 0x01d84000UL

#define REG_CAP     0x00
#define REG_HCS     0x30
#define REG_HCE     0x34
#define REG_UTRLBA  0x50
#define REG_UTRLBAU 0x54
#define REG_UTRLDBR 0x58
#define REG_UTRLRSR 0x60

#define HCS_DEVICE_PRESENT 0x1
#define HCE_ENABLE         0x1
#define UTRLRSR_RUN        0x1

#define UPIU_CMD         0x01
#define UPIU_FLAGS_WRITE 0x20
#define UPIU_FLAGS_READ  0x40
#define SCSI_READ10      0x28
#define SCSI_WRITE10     0x2a
#define SCSI_SYNC_CACHE  0x35
#define SCSI_WRITE_FUA   0x08 /* WRITE(10) CDB byte1: Force Unit Access */
#define UTRD_DIR_NONE    0x11 /* INT + NO_DATA + UFS cmd */
#define UTRD_DIR_WRITE   0x13 /* INT + HOST_TO_DEVICE + UFS cmd */
#define UTRD_DIR_READ    0x15 /* INT + DEVICE_TO_HOST + UFS cmd */
#define UTRD_SIZE        32u
#define UPIU_RSP_OFF     512u

#define UCD_PRDT_OFF    1024u
#define PRD_ENTRY_SIZE  16u
#define PRD_MAX_BYTES   0x40000u /* 256 KiB, max for one PRDT entry */
#define PRD_MAX_ENTRIES ((UFS_MAX_BLOCKS * UFS_BLOCK_SIZE) / PRD_MAX_BYTES)

extern int probe_load32(uintptr_t addr, uint32_t *out);
extern int probe_store32(uintptr_t addr, uint32_t val);

static uint8_t ufs_ucd[UCD_PRDT_OFF + PRD_ENTRY_SIZE * PRD_MAX_ENTRIES]
	__attribute__((aligned(128)));

static uint64_t utrl_pa;
static int slot = -1;
static int ready;

static uint64_t ticks(void)
{
	uint64_t v;
	asm volatile("mrs %0, cntpct_el0" : "=r"(v));
	return v;
}

static uint64_t tick_hz(void)
{
	uint64_t v;
	asm volatile("mrs %0, cntfrq_el0" : "=r"(v));
	return v ? v : 19200000;
}

static int rd(uint32_t off, uint32_t *out)
{
	return probe_load32(UFS_BASE + off, out);
}

static int wr(uint32_t off, uint32_t val)
{
	return probe_store32(UFS_BASE + off, val);
}

static void be32_store(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void be16_store(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void le32_store(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void le64_store(uint8_t *p, uint64_t v)
{
	le32_store(p, (uint32_t)v);
	le32_store(p + 4, (uint32_t)(v >> 32));
}

int ufs_init(void)
{
	uint32_t cap = 0, hcs = 0, hce = 0, rsr = 0;
	uint32_t utrl_lo = 0, utrl_hi = 0, dbr = 0;
	unsigned nutrs;

	ready = 0;
	slot = -1;
	utrl_pa = 0;

	if (rd(REG_CAP, &cap) || rd(REG_HCS, &hcs) || rd(REG_HCE, &hce) ||
	    rd(REG_UTRLRSR, &rsr) ||
	    rd(REG_UTRLBA, &utrl_lo) || rd(REG_UTRLBAU, &utrl_hi) ||
	    rd(REG_UTRLDBR, &dbr))
		return -1;

	if (!(hce & HCE_ENABLE) || !(hcs & HCS_DEVICE_PRESENT))
		return -2;
	if (!(rsr & UTRLRSR_RUN))
		return -3;

	nutrs = (cap & 0x1fu) + 1u;
	utrl_pa = ((uint64_t)utrl_hi << 32) | utrl_lo;
	if (!utrl_pa || utrl_pa < 0x80000000ULL)
		return -4;

	/* last free slot in ABL's transfer list */
	slot = (int)nutrs;
	while (slot > 0) {
		slot--;
		if (((dbr >> (unsigned)slot) & 1u) == 0)
			break;
	}
	if ((dbr >> (unsigned)slot) & 1u) {
		slot = -1;
		return -5;
	}

	ready = 1;
	return 0;
}

static int ufs_rw_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, void *buf,
			 int write)
{
	uint8_t *cmd = ufs_ucd;
	uint8_t *prd = ufs_ucd + UCD_PRDT_OFF;
	uintptr_t data_pa = (uintptr_t)buf;
	uintptr_t ucd_pa = (uintptr_t)ufs_ucd;
	uintptr_t slot_pa;
	uint32_t bytes, left, nprd, dbr = 0, tmp = 0, words[8];
	uint8_t *h = (uint8_t *)words;
	uint64_t t0, lim;
	unsigned i;
	int done;
	uint8_t ocs = 0x0f;

	if (!ready || slot < 0 || !utrl_pa || !buf)
		return -1;
	if (data_pa & 0xfffu)
		return -2;
	if (!nblk || nblk > UFS_MAX_BLOCKS)
		return -7;

	bytes = nblk * UFS_BLOCK_SIZE;
	nprd = (bytes + PRD_MAX_BYTES - 1) / PRD_MAX_BYTES;

	for (i = 0; i < sizeof(ufs_ucd); i++)
		ufs_ucd[i] = 0;

	/* Command UPIU */
	cmd[0] = UPIU_CMD;
	cmd[1] = write ? UPIU_FLAGS_WRITE : UPIU_FLAGS_READ;
	cmd[2] = lun;
	cmd[3] = (uint8_t)slot;
	cmd[4] = 0;
	be32_store(cmd + 12, bytes);
	cmd[16] = write ? SCSI_WRITE10 : SCSI_READ10;
	if (write)
		cmd[17] = SCSI_WRITE_FUA;
	be32_store(cmd + 18, lba);
	be16_store(cmd + 23, (uint16_t)nblk);

	/* PRDT: consecutive chunks of at most 256 KiB */
	left = bytes;
	for (i = 0; i < nprd; i++) {
		uint32_t sz = left > PRD_MAX_BYTES ? PRD_MAX_BYTES : left;
		uint8_t *e = prd + i * PRD_ENTRY_SIZE;

		le64_store(e, (uint64_t)data_pa + (uint64_t)i * PRD_MAX_BYTES);
		le32_store(e + 12, sz - 1);
		left -= sz;
	}

	/* UTRD: DW0 = SCSI cmd + DMA direction; DW2 OCS = invalid */
	for (i = 0; i < sizeof(words); i++)
		h[i] = 0;
	h[3] = write ? UTRD_DIR_WRITE : UTRD_DIR_READ;
	h[8] = 0x0f;
	words[4] = (uint32_t)ucd_pa;
	words[5] = (uint32_t)(ucd_pa >> 32);
	words[6] = 128u | (128u << 16);           /* resp length | resp offset (DW) */
	words[7] = nprd | ((UCD_PRDT_OFF / 4u) << 16); /* PRDT length | PRDT offset (DW) */

	slot_pa = (uintptr_t)(utrl_pa + (uint64_t)slot * UTRD_SIZE);
	for (i = 0; i < 8; i++) {
		if (probe_store32(slot_pa + i * 4, words[i]))
			return -3;
	}

	asm volatile("dsb sy" ::: "memory");
	if (wr(REG_UTRLDBR, 1u << (unsigned)slot))
		return -4;

	t0 = ticks();
	lim = tick_hz() * (write ? 10 : 5);
	done = 0;
	while (ticks() - t0 < lim) {
		if (rd(REG_UTRLDBR, &dbr))
			break;
		if (probe_load32(slot_pa + 8, &tmp))
			break;
		ocs = (uint8_t)(tmp & 0x0f);
		if (((dbr >> (unsigned)slot) & 1u) == 0 || ocs != 0x0f) {
			done = 1;
			break;
		}
	}
	asm volatile("dsb sy" ::: "memory");
	if (probe_load32(slot_pa + 8, &tmp) == 0)
		ocs = (uint8_t)(tmp & 0x0f);

	if (!done)
		return -5;
	if (ocs != 0)
		return -6;
	/* Response UPIU: status at +7; GOOD = 0. OCS OK is not enough. */
	if (ufs_ucd[UPIU_RSP_OFF + 7] != 0)
		return -8;
	return 0;
}

int ufs_read_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, void *buf)
{
	return ufs_rw_blocks(lun, lba, nblk, buf, 0);
}

int ufs_write_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, const void *buf)
{
	return ufs_rw_blocks(lun, lba, nblk, (void *)buf, 1);
}

int ufs_sync_cache(uint8_t lun)
{
	uint8_t *cmd = ufs_ucd;
	uintptr_t ucd_pa = (uintptr_t)ufs_ucd;
	uintptr_t slot_pa;
	uint32_t dbr = 0, tmp = 0, words[8];
	uint8_t *h = (uint8_t *)words;
	uint64_t t0, lim;
	unsigned i;
	int done;
	uint8_t ocs = 0x0f;

	if (!ready || slot < 0 || !utrl_pa)
		return -1;

	for (i = 0; i < sizeof(ufs_ucd); i++)
		ufs_ucd[i] = 0;

	cmd[0] = UPIU_CMD;
	cmd[1] = 0; /* no data */
	cmd[2] = lun;
	cmd[3] = (uint8_t)slot;
	cmd[16] = SCSI_SYNC_CACHE;

	for (i = 0; i < sizeof(words); i++)
		h[i] = 0;
	h[3] = UTRD_DIR_NONE;
	h[8] = 0x0f;
	words[4] = (uint32_t)ucd_pa;
	words[5] = (uint32_t)(ucd_pa >> 32);
	words[6] = 128u | (128u << 16);
	words[7] = 0; /* no PRDT */

	slot_pa = (uintptr_t)(utrl_pa + (uint64_t)slot * UTRD_SIZE);
	for (i = 0; i < 8; i++) {
		if (probe_store32(slot_pa + i * 4, words[i]))
			return -3;
	}

	asm volatile("dsb sy" ::: "memory");
	if (wr(REG_UTRLDBR, 1u << (unsigned)slot))
		return -4;

	t0 = ticks();
	lim = tick_hz() * 10;
	done = 0;
	while (ticks() - t0 < lim) {
		if (rd(REG_UTRLDBR, &dbr))
			break;
		if (probe_load32(slot_pa + 8, &tmp))
			break;
		ocs = (uint8_t)(tmp & 0x0f);
		if (((dbr >> (unsigned)slot) & 1u) == 0 || ocs != 0x0f) {
			done = 1;
			break;
		}
	}
	asm volatile("dsb sy" ::: "memory");
	if (probe_load32(slot_pa + 8, &tmp) == 0)
		ocs = (uint8_t)(tmp & 0x0f);

	if (!done)
		return -5;
	if (ocs != 0)
		return -6;
	if (ufs_ucd[UPIU_RSP_OFF + 7] != 0)
		return -8;
	return 0;
}
