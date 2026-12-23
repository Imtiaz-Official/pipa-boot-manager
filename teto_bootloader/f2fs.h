#pragma once
#include <stdint.h>
#include "blk.h"

/* Minimal F2FS read-only mount over a block view (4 KiB blocks). */
struct f2fs {
	struct blkdev part_store; /* owned copy — never point at caller's stack */
	const struct blkdev *part;
	uint32_t root_ino;
	uint32_t nat_blkaddr;
	uint32_t cp_blkaddr;
	uint32_t blocks_per_seg;
	uint32_t log_blocks_per_seg;
	uint32_t cp_payload;
	uint32_t feature;
	uint32_t cp_flags;
	uint32_t cp_pack_start_sum;
	uint32_t cp_head;          /* physical blk of chosen CP head */
	uint32_t nat_bitmap_bytes;
	uint32_t sit_bitmap_bytes;
	uint8_t *nat_bitmap;       /* points into internal buffer */
	uint16_t nat_journal_n;
	struct {
		uint32_t nid;
		uint32_t ino;
		uint32_t block_addr;
		uint8_t version;
	} nat_journal[64];
	int mounted;
};

int f2fs_mount(struct f2fs *fs, const struct blkdev *part);

/*
 * Resolve absolute path ("/teto/arch") to inode; returns 0 and sets *ino.
 * Directories only along the path (final may be file or dir).
 */
int f2fs_lookup(struct f2fs *fs, const char *path, uint32_t *ino, uint8_t *ft);

/* Print directory listing via fb_printf. path must be a directory. */
int f2fs_ls(struct f2fs *fs, const char *path);

/* Print file contents (text) via fb_printf. Caps at max_bytes (0 = 4 KiB). */
int f2fs_cat(struct f2fs *fs, const char *path, uint32_t max_bytes);

/*
 * Read whole file into dst (must hold the file). Sets *out_size.
 * Returns 0 on success.
 */
int f2fs_read_file(struct f2fs *fs, const char *path, void *dst,
		   uint32_t dst_cap, uint32_t *out_size);
