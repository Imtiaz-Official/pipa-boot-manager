#pragma once

#define BOOT_CFG_MAX 8
#define BOOT_PATH_MAX 160
#define BOOT_CMDLINE_MAX 512
#define BOOT_TITLE_MAX 48

enum boot_type {
	BOOT_ANDROID = 1,
	BOOT_LINUX = 2,
};

struct boot_entry {
	char id[24];
	char title[BOOT_TITLE_MAX];
	int type;
	char kernel[BOOT_PATH_MAX];
	char initrd[BOOT_PATH_MAX];
	char dtb[BOOT_PATH_MAX];
	char cmdline[BOOT_CMDLINE_MAX];
};

struct boot_cfg {
	char default_id[24];
	unsigned timeout_s;
	unsigned n;
	struct boot_entry e[BOOT_CFG_MAX];
};

/* Parse teto.cfg text. Returns 0 on success. */
int boot_cfg_parse(struct boot_cfg *cfg, const char *text, unsigned len);

/* Built-in fallback: Android + one Arch entry with default paths. */
void boot_cfg_fallback(struct boot_cfg *cfg, int have_linux);
