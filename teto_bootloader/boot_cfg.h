#pragma once

#define BOOT_CFG_MAX 10
#define BOOT_PATH_MAX 192
#define BOOT_CMDLINE_MAX 512
#define BOOT_TITLE_MAX 48
#define BOOT_SUB_MAX 72
#define BOOT_PART_MAX 48

enum boot_type {
	BOOT_ANDROID = 1,
	BOOT_LINUX = 2,
	BOOT_FASTBOOT = 3,
	BOOT_REBOOT = 4,
	BOOT_POWEROFF = 5,
};

enum os_kind {
	OS_AUTO = 0,
	OS_ANDROID = 1,
	OS_UBUNTU = 2,
	OS_FEDORA = 3,
	OS_ARCH = 4,
	OS_LINUX = 5,
	OS_FASTBOOT = 6,
	OS_REBOOT = 7,
	OS_POWEROFF = 8,
};

struct boot_entry {
	char id[24];
	char title[BOOT_TITLE_MAX];
	char subtitle[BOOT_SUB_MAX];
	int type;
	int os_kind;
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

/* Built-in fallback: Android only. Linux needs a valid teto.cfg. */
void boot_cfg_fallback(struct boot_cfg *cfg);

/* Fill missing cmdline. Kernel/initrd/dtb must already name a volume. */
void boot_cfg_apply_defaults(struct boot_cfg *cfg);

/*
 * Split "LABEL=foo:/boot/Image" or "PARTLABEL=cust:/teto/Image".
 * Returns 0 on success. A bare path is rejected.
 */
int boot_split_spec(const char *in,
		    char *part, unsigned part_cap,
		    char *path, unsigned path_cap);
