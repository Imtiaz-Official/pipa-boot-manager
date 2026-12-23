#pragma once
#include "boot_cfg.h"
#include "fs.h"

/*
 * Boot mainline from paths in `entry` on cust.
 * Does not return on success.
 */
int linux_boot_entry(struct fs *fs, const struct boot_entry *entry);
