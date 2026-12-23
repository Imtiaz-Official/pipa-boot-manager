#pragma once
#include <stdint.h>

#define UFS_BLOCK_SIZE 4096u
/* Max bloków na jedną komendę READ(10): 256 * 4 KiB = 1 MiB (4 wpisy PRDT po 256 KiB). */
#define UFS_MAX_BLOCKS 256u

/*
 * Reuse ABL's UTRL — never stop the list, never rewrite UTRLBA.
 * Call ufs_init() once after MMU is on.
 */
int ufs_init(void);

/*
 * Czyta `nblk` (1..UFS_MAX_BLOCKS) kolejnych bloków 4 KiB jedną komendą,
 * DMA prosto do `buf`. `buf` musi być fizycznie ciągły i wyrównany do 4096
 * (identity-mapped RAM jest ok).
 */
int ufs_read_blocks(uint8_t lun, uint32_t lba, uint32_t nblk, void *buf);

static inline int ufs_read_lba(uint8_t lun, uint32_t lba, void *buf)
{
	return ufs_read_blocks(lun, lba, 1, buf);
}
