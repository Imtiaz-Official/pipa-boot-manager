#pragma once
#include "ext4.h"
#include "f2fs.h"
#include "fat32.h"

enum fs_kind {
	FS_NONE = 0,
	FS_EXT4 = 1,
	FS_F2FS = 2,
	FS_FAT32 = 3,
};

struct fs {
	enum fs_kind kind;
	struct ext4 ext4;
	struct f2fs f2fs;
	struct fat32 fat32;
	int mounted;
};

int fs_mount(struct fs *fs, const struct blkdev *part);
int fs_read_file(struct fs *fs, const char *path, void *dst,
		 uint32_t dst_cap, uint32_t *out_size);
int fs_ls(struct fs *fs, const char *path);
int fs_find_prefix(struct fs *fs, const char *dir, const char *prefix,
		   char *best_name, unsigned cap);
int fs_find_dir(struct fs *fs, const char *dir, char *best_name, unsigned cap);

/* Detect FAT32/F2FS/ext4 and copy the filesystem volume label. */
int fs_read_label(const struct blkdev *part, char *label, unsigned cap);
const char *fs_kind_name(enum fs_kind kind);
