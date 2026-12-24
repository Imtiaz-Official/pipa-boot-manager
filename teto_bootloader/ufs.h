#pragma once
#include <stdint.h>

#define UFS_BLOCK_SIZE 4096u
/* Max blocks per READ(10)/WRITE(10): 256 * 4 KiB = 1 MiB (4 PRDT entries of 256 KiB). */
#define UFS_MAX_BLOCKS 256u

/*
 * Reuse ABL's UTRL — never stop the list, never rewrite UTRLBA.
 * Call ufs_init() once after MMU is on.
 */
int ufs_init(void);

/*
 * Read `nblk` (1..UFS_MAX_BLOCKS) consecutive 4 KiB blocks in one command,
 * DMA straight into `buf`. `buf` must be physically contiguous and 4096-aligned
 * (identity-mapped RAM is fine).
 */
int ufs_read_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, void *buf);

/*
 * Write `nblk` 4 KiB blocks. `buf` has the same constraints as a read:
 * contiguous and 4096-aligned. Use only for an intentional single-page RMW.
 */
int ufs_write_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, const void *buf);

/* SYNCHRONIZE CACHE(10): flush the UFS cache to media. */
int ufs_sync_cache(uint8_t lun);

static inline int ufs_read_lba(uint8_t lun, uint32_t lba, void *buf)
{
	return ufs_read_blocks(lun, lba, 1, buf);
}

static inline int ufs_write_lba(uint8_t lun, uint32_t lba, const void *buf)
{
	return ufs_write_blocks(lun, lba, 1, buf);
}
