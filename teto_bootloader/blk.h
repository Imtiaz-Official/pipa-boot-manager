#pragma once
#include <stdint.h>
#include "gpt.h"

#define BLK_MAX_EXTENTS 32u

struct blk_extent {
	uint64_t log_byte;  /* offset inside the logical volume */
	uint64_t phys_byte; /* offset inside `host` (super, or 0 for GPT) */
	uint64_t size;
};

/*
 * Read-only block view: either a GPT partition or a logical volume
 * mapped through LINEAR extents on a host GPT partition (super).
 */
struct blkdev {
	struct gpt_part host;
	uint64_t size_bytes;
	unsigned nextent;
	struct blk_extent ext[BLK_MAX_EXTENTS];
};

void blk_from_gpt(struct blkdev *d, const struct gpt_part *part);
int blk_read(const struct blkdev *d, uint64_t byte_off, void *dst, uint32_t len);
