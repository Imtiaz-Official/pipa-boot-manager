#pragma once
#include "ext4.h"
#include "f2fs.h"

enum fs_kind {
	FS_NONE = 0,
	FS_EXT4 = 1,
	FS_F2FS = 2,
};

struct fs {
	enum fs_kind kind;
	struct ext4 ext4;
	struct f2fs f2fs;
	int mounted;
};

int fs_mount(struct fs *fs, const struct blkdev *part);
int fs_read_file(struct fs *fs, const char *path, void *dst,
		 uint32_t dst_cap, uint32_t *out_size);
int fs_ls(struct fs *fs, const char *path);
