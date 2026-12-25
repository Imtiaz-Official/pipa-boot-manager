#pragma once
#include <stdint.h>

struct gpt_part {
	uint8_t lun;
	char name[37];
	uint64_t first_lba;
	uint64_t last_lba;
	uint64_t size_bytes;
};

/* Find a partition by exact name on one LUN. */
int gpt_find_lun(uint8_t lun, const char *name, struct gpt_part *out);

/* LUN 0, then 1..5. */
int gpt_find(const char *name, struct gpt_part *out);

#define GPT_LIST_MAX 128u

/* Collect partitions from LUN 0..5. Returns 0 if at least one was found. */
int gpt_list(struct gpt_part *out, unsigned cap, unsigned *n_out);

/* Find <base>_<slot> (for example "boot_a") on the given LUN. */
int gpt_find_slotted(uint8_t lun, const char *base_name, char slot, struct gpt_part *out);

/* Read `len` bytes from byte offset `byte_off` inside `part`. */
int gpt_read(const struct gpt_part *part, uint64_t byte_off, void *dst, uint32_t len);

/*
 * Write exactly one 4 KiB block at the start of the partition.
 * `src` must be 4096-aligned. Other LBAs are left alone.
 */
int gpt_write_first_block(const struct gpt_part *part, const void *src);
