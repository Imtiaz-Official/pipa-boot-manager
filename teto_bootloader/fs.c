#include "fs.h"
#include "blk.h"
#include "font_ter232n.h"
#include "minilibc.h"

#define EXT4_MAGIC  0xEF53u
#define F2FS_MAGIC  0xF2F52010u
#define F2FS_VOL_OFF 124u

static uint16_t rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void copy_ascii(char *dst, unsigned cap, const uint8_t *src, unsigned n)
{
	unsigned i, o = 0;

	if (!cap)
		return;
	while (n && (src[n - 1] == ' ' || src[n - 1] == 0))
		n--;
	for (i = 0; i < n && o + 1 < cap; i++) {
		uint8_t c = src[i];
		dst[o++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
	}
	dst[o] = 0;
}

static void copy_utf16le(char *dst, unsigned cap, const uint8_t *src, unsigned chars)
{
	unsigned i, o = 0;

	if (!cap)
		return;
	for (i = 0; i < chars && o + 1 < cap; i++) {
		uint16_t ch = rd16(src + i * 2);
		if (!ch)
			break;
		dst[o++] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : '?';
	}
	dst[o] = 0;
}

const char *fs_kind_name(enum fs_kind kind)
{
	if (kind == FS_EXT4)
		return "ext4";
	if (kind == FS_F2FS)
		return "f2fs";
	if (kind == FS_FAT32)
		return "fat32";
	return "none";
}

int fs_read_label(const struct blkdev *part, char *label, unsigned cap)
{
	uint8_t sb[4096] __attribute__((aligned(4096)));

	if (!part || !label || cap < 2)
		return -1;
	label[0] = 0;
	if (blk_read(part, 0, sb, sizeof(sb)))
		return -2;

	if (rd16(sb + 1024 + 56) == EXT4_MAGIC) {
		copy_ascii(label, cap, sb + 1024 + 120, 16);
		return 0;
	}
	if (rd32(sb + 1024) == F2FS_MAGIC) {
		copy_utf16le(label, cap, sb + 1024 + F2FS_VOL_OFF, 512);
		return 0;
	}
	if (part->size_bytes >= 8192ull &&
	    blk_read(part, 4096, sb, sizeof(sb)) == 0 &&
	    rd32(sb + 1024) == F2FS_MAGIC) {
		copy_utf16le(label, cap, sb + 1024 + F2FS_VOL_OFF, 512);
		return 0;
	}
	return fat32_read_label(part, label, cap);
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
	if (fat32_mount(&fs->fat32, part) == 0) {
		fs->kind = FS_FAT32;
		fs->mounted = 1;
		return 0;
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
	if (fs->kind == FS_FAT32)
		return fat32_read_file(&fs->fat32, path, dst, dst_cap, out_size);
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
	if (fs->kind == FS_FAT32)
		return fat32_ls(&fs->fat32, path);
	return -1;
}

int fs_find_prefix(struct fs *fs, const char *dir, const char *prefix,
		   char *best_name, unsigned cap)
{
	if (!fs || !fs->mounted)
		return -1;
	if (fs->kind == FS_EXT4)
		return ext4_find_prefix(&fs->ext4, dir, prefix, best_name, cap);
	return -2;
}

int fs_find_dir(struct fs *fs, const char *dir, char *best_name, unsigned cap)
{
	if (!fs || !fs->mounted)
		return -1;
	if (fs->kind == FS_EXT4)
		return ext4_find_dir(&fs->ext4, dir, best_name, cap);
	return -2;
}
