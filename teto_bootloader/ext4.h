#pragma once
#include <stdint.h>
#include "blk.h"

/* Minimal ext4 read-only: super, group descriptors, extents, dir scan. */
struct ext4 {
	struct blkdev part_store;
	const struct blkdev *part;
	uint32_t block_size;
	uint32_t inodes_per_group;
	uint32_t inode_size;
	uint32_t desc_size;
	uint32_t groups;
	int mounted;
};

int ext4_mount(struct ext4 *fs, const struct blkdev *part);
int ext4_read_file(struct ext4 *fs, const char *path, void *dst,
		   uint32_t dst_cap, uint32_t *out_size);
int ext4_ls(struct ext4 *fs, const char *path);
int ext4_find_prefix(struct ext4 *fs, const char *dir, const char *prefix,
		     char *best_name, unsigned cap);
int ext4_find_dir(struct ext4 *fs, const char *dir, char *best_name, unsigned cap);
