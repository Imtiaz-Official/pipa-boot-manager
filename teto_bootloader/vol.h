#pragma once
#include "fs.h"
#include "gpt.h"

#define VOL_SPEC_MAX 48
#define VOL_LABEL_MAX 64

struct vol {
	char spec[VOL_SPEC_MAX];
	struct gpt_part part;
	struct blkdev blk;
	struct fs fs;
	int mounted;
};

/* LABEL=name or PARTLABEL=name. Bare names are treated as PARTLABEL. */
int vol_find(const char *spec, struct gpt_part *out);
int vol_mount(struct vol *v, const char *spec);
int vol_read_file(struct vol *v, const char *path, void *dst,
		  uint32_t dst_cap, uint32_t *out_size);
int vol_find_prefix(struct vol *v, const char *dir, const char *prefix,
		    char *best_name, unsigned cap);
int vol_find_dir(struct vol *v, const char *dir, char *best_name, unsigned cap);
