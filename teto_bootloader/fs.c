#include "fs.h"
#include "blk.h"
#include "font_ter232n.h"
#include "minilibc.h"

#define EXT4_MAGIC  0xEF53u
#define F2FS_MAGIC  0xF2F52010u

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int fs_mount(struct fs *fs, const struct blkdev *part)
{
	uint8_t sb[4096] __attribute__((aligned(4096)));

	memset(fs, 0, sizeof(*fs));
	if (blk_read(part, 0, sb, sizeof(sb)))
		return -1;

	if (rd16(sb + 1024 + 56) == EXT4_MAGIC) {
		if (ext4_mount(&fs->ext4, part) == 0) {
			fs->kind = FS_EXT4;
			fs->mounted = 1;
			return 0;
		}
		return -2;
	}
	if (rd32(sb + 1024) == F2FS_MAGIC) {
		if (f2fs_mount(&fs->f2fs, part) == 0) {
			fs->kind = FS_F2FS;
			fs->mounted = 1;
			return 0;
		}
		return -3;
	}
	fb_printf("fs: unknown magic on partition\n");
	return -4;
}

int fs_read_file(struct fs *fs, const char *path, void *dst,
		 uint32_t dst_cap, uint32_t *out_size)
{
	if (!fs || !fs->mounted)
		return -1;
	if (fs->kind == FS_EXT4)
		return ext4_read_file(&fs->ext4, path, dst, dst_cap, out_size);
	if (fs->kind == FS_F2FS)
		return f2fs_read_file(&fs->f2fs, path, dst, dst_cap, out_size);
	return -1;
}

int fs_ls(struct fs *fs, const char *path)
{
	if (!fs || !fs->mounted)
		return -1;
	if (fs->kind == FS_EXT4)
		return ext4_ls(&fs->ext4, path);
	if (fs->kind == FS_F2FS)
		return f2fs_ls(&fs->f2fs, path);
	return -1;
}
