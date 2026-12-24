#pragma once
#include <stdint.h>
#include "blk.h"

/* Minimal FAT32 read-only: BPB, FAT chain, VFAT long names. */
struct fat32 {
	struct blkdev part_store;
	const struct blkdev *part;
	uint32_t bytes_per_sec;
	uint32_t sec_per_clus;
	uint32_t cluster_size;
	uint32_t reserved_sec;
	uint32_t num_fats;
	uint32_t fat_sz;
	uint32_t root_clus;
	uint32_t first_data_sec;
	uint32_t fat_start_sec;
	int mounted;
};

int fat32_mount(struct fat32 *fs, const struct blkdev *part);
int fat32_read_file(struct fat32 *fs, const char *path, void *dst,
		    uint32_t dst_cap, uint32_t *out_size);
int fat32_ls(struct fat32 *fs, const char *path);

/* Read the 11-byte BPB volume label (trimmed). */
int fat32_read_label(const struct blkdev *part, char *label, unsigned cap);
