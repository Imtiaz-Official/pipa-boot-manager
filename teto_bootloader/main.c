#include "android_boot.h"
#include "blk.h"
#include "boot_cfg.h"
#include "font_ter232n.h"
#include "fs.h"
#include "gpt.h"
#include "keys.h"
#include "linux_boot.h"
#include "minilibc.h"
#include "pipa.h"
#include "ufs.h"
#include "ui.h"
#include "vol.h"

extern int mmu_init(void);

static struct android_boot_parts aboot;
static struct vol cfg_vol;
static struct boot_cfg cfg;
static int ufs_ok;
static int linux_ok;
static int android_ok;
static char status_badge[64];
static char last_probe_note[48];

void exc_report(uint64_t esr, uint64_t far, uint64_t elr)
{
	static int in_report;
	char msg[96];

	if (in_report)
		return;
	in_report = 1;
	fb_snprintf(msg, sizeof(msg),
		    "CPU Exception  esr=%lx  far=%lx  elr=%lx",
		    (unsigned long)esr, (unsigned long)far, (unsigned long)elr);
	ui_draw_error_banner(msg);
}

static void copy_str_safe(char *dst, unsigned cap, const char *src)
{
	unsigned i = 0;

	if (!cap)
		return;
	while (src && src[i] && i + 1 < cap) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = 0;
}

static int file_exists_on(struct vol *v, const char *path)
{
	static uint8_t probe[64] __attribute__((aligned(64)));
	uint32_t sz = 0;
	int rc;

	/* vol_read_file returns -82 when file > cap, meaning file exists! */
	rc = vol_read_file(v, path, probe, sizeof(probe), &sz);
	return (rc == 0 || rc == -82);
}

static int str_contains_ci(const char *hay, const char *needle)
{
	unsigned i, n = 0;

	while (needle[n])
		n++;
	if (!n)
		return 1;
	for (i = 0; hay[i]; i++) {
		unsigned j = 0;
		while (j < n && hay[i + j]) {
			char a = hay[i + j], b = needle[j];
			if (a >= 'A' && a <= 'Z')
				a = (char)(a + 32);
			if (b >= 'A' && b <= 'Z')
				b = (char)(b + 32);
			if (a != b)
				break;
			j++;
		}
		if (j == n)
			return 1;
	}
	return 0;
}

static void detect_os_release(struct vol *v, char *title, unsigned tcap,
			      int *os_kind_out)
{
	static char buf[2048] __attribute__((aligned(64)));
	uint32_t sz = 0;
	unsigned i = 0;

	*os_kind_out = OS_LINUX;
	copy_str_safe(title, tcap, "Linux");

	if (vol_read_file(v, "/etc/os-release", buf, sizeof(buf) - 1, &sz) != 0 || sz == 0)
		return;
	buf[sz] = 0;

	if (str_contains_ci(buf, "ubuntu"))
		*os_kind_out = OS_UBUNTU;
	else if (str_contains_ci(buf, "fedora"))
		*os_kind_out = OS_FEDORA;
	else if (str_contains_ci(buf, "arch"))
		*os_kind_out = OS_ARCH;

	while (i < sz) {
		if (!strncmp(buf + i, "PRETTY_NAME=", 12)) {
			unsigned p = i + 12, o = 0;
			if (buf[p] == '"' || buf[p] == '\'')
				p++;
			while (p < sz && buf[p] && buf[p] != '\n' && buf[p] != '\r' &&
			       buf[p] != '"' && buf[p] != '\'' && o + 1 < tcap)
				title[o++] = buf[p++];
			title[o] = 0;
			return;
		}
		while (i < sz && buf[i] != '\n')
			i++;
		if (i < sz && buf[i] == '\n')
			i++;
	}
}

static int entry_ready(const struct boot_entry *e)
{
	if (e->type == BOOT_ANDROID)
		return android_ok;
	if (e->type == BOOT_LINUX)
		return linux_ok;
	if (e->type == BOOT_FASTBOOT || e->type == BOOT_REBOOT ||
	    e->type == BOOT_POWEROFF)
		return 1;
	return 0;
}

static void append_util_entry(const char *id, const char *title,
			      const char *subtitle, int type, int os_kind)
{
	struct boot_entry *u;

	if (cfg.n >= BOOT_CFG_MAX)
		return;
	u = &cfg.e[cfg.n++];
	memset(u, 0, sizeof(*u));
	copy_str_safe(u->id, sizeof(u->id), id);
	copy_str_safe(u->title, sizeof(u->title), title);
	copy_str_safe(u->subtitle, sizeof(u->subtitle), subtitle);
	u->type = type;
	u->os_kind = os_kind;
}

static void enrich_entries(void)
{
	unsigned i;
	int has_fastboot = 0, has_reboot = 0, has_poweroff = 0;
	char slot_info[BOOT_SUB_MAX];

	slot_info[0] = 0;
	if (android_ok)
		android_get_slot_info(ANDROID_SLOT, slot_info, sizeof(slot_info));

	for (i = 0; i < cfg.n; i++) {
		if (cfg.e[i].type == BOOT_ANDROID) {
			if (!strcmp(cfg.e[i].title, "Android"))
				copy_str_safe(cfg.e[i].title, sizeof(cfg.e[i].title),
					      "HyperOS / Android");
			if (!cfg.e[i].subtitle[0] && slot_info[0])
				copy_str_safe(cfg.e[i].subtitle, sizeof(cfg.e[i].subtitle),
					      slot_info);
		} else if (cfg.e[i].type == BOOT_FASTBOOT) {
			has_fastboot = 1;
		} else if (cfg.e[i].type == BOOT_REBOOT) {
			has_reboot = 1;
		} else if (cfg.e[i].type == BOOT_POWEROFF) {
			has_poweroff = 1;
		}
	}

	if (!has_fastboot)
		append_util_entry("fastboot", "Fastboot Mode",
				  "Reboot into Qualcomm / ABL bootloader",
				  BOOT_FASTBOOT, OS_FASTBOOT);
	if (!has_reboot)
		append_util_entry("reboot", "Reboot",
				  "Restart Xiaomi Pad 6",
				  BOOT_REBOOT, OS_REBOOT);
	if (!has_poweroff)
		append_util_entry("poweroff", "Shut Down",
				  "Power off device completely",
				  BOOT_POWEROFF, OS_POWEROFF);
}

static int try_config(const char *part, const char *path)
{
	static char text[8192] __attribute__((aligned(4096)));
	uint32_t sz = 0;
	int rc;

	rc = vol_mount(&cfg_vol, part);
	if (rc)
		return rc;
	rc = vol_read_file(&cfg_vol, path, text, sizeof(text) - 1, &sz);
	if (rc)
		return rc;
	text[sz] = 0;
	if (boot_cfg_parse(&cfg, text, sz) != 0)
		return -10;
	boot_cfg_apply_defaults(&cfg);
	linux_ok = 1;
	return 0;
}

static int append_autodetected_linux(const char *part, uint8_t *seen_luns,
				     uint64_t *seen_lbas, unsigned *seen_n)
{
	char kname[128], modver[128], rname[128];
	char kpath[BOOT_PATH_MAX], rpath[BOOT_PATH_MAX], dtbpath[BOOT_PATH_MAX];
	char title[BOOT_TITLE_MAX];
	const char *kver = "";
	int os_kind = OS_LINUX;
	struct boot_entry *le;
	unsigned si;

	if (cfg.n >= BOOT_CFG_MAX - 1)
		return -10;

	if (vol_mount(&cfg_vol, part) != 0)
		return -1;

	/* Skip duplicate volume aliases (e.g. PARTLABEL=linux == LABEL=fedora_pipa). */
	for (si = 0; si < *seen_n; si++) {
		if (seen_luns[si] == cfg_vol.part.lun &&
		    seen_lbas[si] == cfg_vol.part.first_lba)
			return -11;
	}
	if (*seen_n < BOOT_CFG_MAX) {
		seen_luns[*seen_n] = cfg_vol.part.lun;
		seen_lbas[*seen_n] = cfg_vol.part.first_lba;
		(*seen_n)++;
	}

	modver[0] = 0;
	if (vol_find_dir(&cfg_vol, "/usr/lib/modules", modver, sizeof(modver)) != 0)
		vol_find_dir(&cfg_vol, "/lib/modules", modver, sizeof(modver));

	/* 1. Find kernel image */
	kname[0] = 0;
	kpath[0] = 0;
	if (vol_find_prefix(&cfg_vol, "/boot", "vmlinuz-", kname, sizeof(kname)) == 0) {
		fb_snprintf(kpath, sizeof(kpath), "/boot/%s", kname);
		kver = kname + 8;
	} else if (file_exists_on(&cfg_vol, "/boot/vmlinuz")) {
		copy_str_safe(kname, sizeof(kname), "vmlinuz");
		copy_str_safe(kpath, sizeof(kpath), "/boot/vmlinuz");
	} else if (file_exists_on(&cfg_vol, "/boot/Image.gz")) {
		copy_str_safe(kname, sizeof(kname), "Image.gz");
		copy_str_safe(kpath, sizeof(kpath), "/boot/Image.gz");
	} else if (file_exists_on(&cfg_vol, "/boot/Image")) {
		copy_str_safe(kname, sizeof(kname), "Image");
		copy_str_safe(kpath, sizeof(kpath), "/boot/Image");
	} else if (modver[0]) {
		char cand[BOOT_PATH_MAX];
		fb_snprintf(cand, sizeof(cand), "/usr/lib/modules/%s/vmlinuz", modver);
		if (file_exists_on(&cfg_vol, cand)) {
			fb_snprintf(kname, sizeof(kname), "vmlinuz-%s", modver);
			copy_str_safe(kpath, sizeof(kpath), cand);
			kver = modver;
		} else {
			fb_snprintf(cand, sizeof(cand), "/lib/modules/%s/vmlinuz", modver);
			if (file_exists_on(&cfg_vol, cand)) {
				fb_snprintf(kname, sizeof(kname), "vmlinuz-%s", modver);
				copy_str_safe(kpath, sizeof(kpath), cand);
				kver = modver;
			}
		}
	}
	if (!kpath[0])
		return -2;

	if (!kver[0] && modver[0])
		kver = modver;

	/* 2. Find matching initrd / initramfs (check /boot and Fedora /usr/lib/modules) */
	rpath[0] = 0;
	if (vol_find_prefix(&cfg_vol, "/boot", "initrd.img-", rname, sizeof(rname)) == 0) {
		fb_snprintf(rpath, sizeof(rpath), "/boot/%s", rname);
	} else if (vol_find_prefix(&cfg_vol, "/boot", "initramfs-", rname, sizeof(rname)) == 0) {
		fb_snprintf(rpath, sizeof(rpath), "/boot/%s", rname);
	} else if (file_exists_on(&cfg_vol, "/boot/initrd.img")) {
		copy_str_safe(rpath, sizeof(rpath), "/boot/initrd.img");
	} else if (file_exists_on(&cfg_vol, "/boot/initramfs.img")) {
		copy_str_safe(rpath, sizeof(rpath), "/boot/initramfs.img");
	} else if (kver[0]) {
		static const char *const rfmt[] = {
			"/usr/lib/modules/%s/initramfs-%s.img",
			"/usr/lib/modules/%s/initramfs.img",
			"/lib/modules/%s/initramfs-%s.img",
			"/lib/modules/%s/initramfs.img",
		};
		unsigned ri;
		for (ri = 0; ri < sizeof(rfmt) / sizeof(rfmt[0]); ri++) {
			char cand[BOOT_PATH_MAX];
			fb_snprintf(cand, sizeof(cand), rfmt[ri], kver, kver);
			if (file_exists_on(&cfg_vol, cand)) {
				copy_str_safe(rpath, sizeof(rpath), cand);
				break;
			}
		}
	}
	if (!rpath[0])
		return -3;

	/* 3. Find DTB across Fedora/Ubuntu/Arch regular file locations */
	dtbpath[0] = 0;
	if (kver[0]) {
		static const char *const dfmt[] = {
			"/usr/lib/modules/%s/devicetree",
			"/usr/lib/modules/%s/dtb",
			"/usr/lib/modules/%s/dtb/qcom/sm8250-xiaomi-pipa.dtb",
			"/lib/modules/%s/devicetree",
			"/lib/modules/%s/dtb",
			"/lib/modules/%s/dtb/qcom/sm8250-xiaomi-pipa.dtb",
		};
		unsigned di;
		for (di = 0; di < sizeof(dfmt) / sizeof(dfmt[0]); di++) {
			char cand[BOOT_PATH_MAX];
			fb_snprintf(cand, sizeof(cand), dfmt[di], kver);
			if (file_exists_on(&cfg_vol, cand)) {
				copy_str_safe(dtbpath, sizeof(dtbpath), cand);
				break;
			}
		}
	}
	if (!dtbpath[0] && file_exists_on(&cfg_vol, "/usr/lib/firmware/pipa/sm8250-xiaomi-pipa.dtb"))
		copy_str_safe(dtbpath, sizeof(dtbpath), "/usr/lib/firmware/pipa/sm8250-xiaomi-pipa.dtb");
	if (!dtbpath[0] && file_exists_on(&cfg_vol, "/boot/sm8250-xiaomi-pipa.dtb"))
		copy_str_safe(dtbpath, sizeof(dtbpath), "/boot/sm8250-xiaomi-pipa.dtb");
	if (!dtbpath[0] && file_exists_on(&cfg_vol, "/boot/dtb"))
		copy_str_safe(dtbpath, sizeof(dtbpath), "/boot/dtb");
	if (!dtbpath[0])
		return -4;

	detect_os_release(&cfg_vol, title, sizeof(title), &os_kind);

	if (cfg.n == 0)
		copy_str_safe(cfg.default_id, sizeof(cfg.default_id), "linux0");

	le = &cfg.e[cfg.n++];
	memset(le, 0, sizeof(*le));
	fb_snprintf(le->id, sizeof(le->id), "linux%u", cfg.n - 1);
	copy_str_safe(le->title, sizeof(le->title), title);
	fb_snprintf(le->subtitle, sizeof(le->subtitle), "%s  ·  %s", kname, part);
	le->type = BOOT_LINUX;
	le->os_kind = os_kind;
	fb_snprintf(le->kernel, sizeof(le->kernel), "%s:%s", part, kpath);
	fb_snprintf(le->initrd, sizeof(le->initrd), "%s:%s", part, rpath);
	fb_snprintf(le->dtb, sizeof(le->dtb), "%s:%s", part, dtbpath);
	if (file_exists_on(&cfg_vol, "/etc/cmdline")) {
		fb_snprintf(le->cmdline, sizeof(le->cmdline), "%s:/etc/cmdline", part);
	} else {
		fb_snprintf(le->cmdline, sizeof(le->cmdline),
			    "root=%s fbcon=rotate:1 cma=384M splash quiet video=DSI-1:panel_orientation=right_side_up rw",
			    part);
	}

	linux_ok = 1;
	return 0;
}

static void load_config(void)
{
	static const char *const cfg_vols[] = {
		"PARTLABEL=linux",
		"LABEL=fedora_pipa",
		"LABEL=ubuntu_pipa",
		"LABEL=arch_rootfs",
		"PARTLABEL=cust",
	};
	static const char *const cfg_paths[] = {
		"/boot/pipa-boot.cfg",
		"/boot/teto/teto.cfg",
		"/teto/teto.cfg",
	};
	uint8_t seen_luns[BOOT_CFG_MAX];
	uint64_t seen_lbas[BOOT_CFG_MAX];
	unsigned seen_n = 0;
	unsigned vi, pi;

	linux_ok = 0;
	last_probe_note[0] = 0;

	for (vi = 0; vi < sizeof(cfg_vols) / sizeof(cfg_vols[0]); vi++) {
		for (pi = 0; pi < sizeof(cfg_paths) / sizeof(cfg_paths[0]); pi++) {
			if (try_config(cfg_vols[vi], cfg_paths[pi]) == 0) {
				enrich_entries();
				return;
			}
		}
	}

	memset(&cfg, 0, sizeof(cfg));
	cfg.timeout_s = 3;

	for (vi = 0; vi < sizeof(cfg_vols) / sizeof(cfg_vols[0]); vi++) {
		int prc = append_autodetected_linux(cfg_vols[vi], seen_luns, seen_lbas, &seen_n);
		if (prc != 0 && prc != -1 && prc != -11 && !last_probe_note[0])
			fb_snprintf(last_probe_note, sizeof(last_probe_note),
				    "%s rc=%d", cfg_vols[vi], prc);
	}

	if (linux_ok) {
		struct boot_entry *ae = &cfg.e[cfg.n++];
		memset(ae, 0, sizeof(*ae));
		copy_str_safe(ae->id, sizeof(ae->id), "android");
		copy_str_safe(ae->title, sizeof(ae->title), "HyperOS / Android");
		ae->type = BOOT_ANDROID;
		ae->os_kind = OS_ANDROID;
		enrich_entries();
		return;
	}

	boot_cfg_fallback(&cfg);
	enrich_entries();
}

static void boot_selected(int selected)
{
	int rc;
	const struct boot_entry *e = &cfg.e[selected];
	char msg[96];

	if (e->type == BOOT_FASTBOOT) {
		ui_draw_status_pill("Rebooting to Fastboot...", UI_TEXT_HI,
				    UI_COL_FASTBOOT, -1);
		keys_reboot_bootloader();
		return;
	}
	if (e->type == BOOT_REBOOT) {
		ui_draw_status_pill("Rebooting device...", UI_TEXT_HI,
				    UI_ACCENT, -1);
		keys_reboot();
		return;
	}
	if (e->type == BOOT_POWEROFF) {
		ui_draw_status_pill("Shutting down...", UI_TEXT_HI,
				    UI_COL_ERR, -1);
		keys_poweroff();
		return;
	}

	fb_snprintf(msg, sizeof(msg), "Booting %s...", e->title);
	ui_draw_status_pill(msg, UI_TEXT_HI,
			    e->type == BOOT_ANDROID ? UI_COL_ANDROID : UI_COL_LINUX, -1);

	if (e->type == BOOT_ANDROID) {
		int sync_rc;

		if (!android_ok) {
			ui_draw_error_banner("Android boot failed: boot_a / vendor_boot_a missing");
			return;
		}
		sync_rc = android_sync_boot_os_from_slot_a();
		if (sync_rc == 1) {
			ui_draw_status_pill("Synced boot header · Restarting...",
					    UI_TEXT_HI, UI_COL_FASTBOOT, -1);
			keys_reboot();
			for (;;)
				asm volatile("wfe");
		}
		if (sync_rc != 0) {
			ui_draw_error_banner("Android blocked: boot_b OS version mismatch");
			return;
		}
		rc = android_boot_go(ANDROID_SLOT);
		fb_snprintf(msg, sizeof(msg), "Android boot failed (rc=%d)", rc);
		ui_draw_error_banner(msg);
		return;
	}

	if (!linux_ok || !entry_ready(e)) {
		ui_draw_error_banner("Linux boot volume or kernel files unavailable");
		return;
	}

	/* Silence console during load; show clear banner on error */
	rc = linux_boot_entry(e);
	fb_snprintf(msg, sizeof(msg), "Linux boot failed (rc=%d)", rc);
	ui_draw_error_banner(msg);
}

static int default_index(void)
{
	unsigned i;

	for (i = 0; i < cfg.n; i++) {
		if (!strcmp(cfg.e[i].id, cfg.default_id))
			return (int)i;
	}
	for (i = 0; i < cfg.n; i++) {
		if (cfg.e[i].type == BOOT_LINUX || cfg.e[i].type == BOOT_ANDROID)
			return (int)i;
	}
	return 0;
}

static void menu_loop(int initial_sel)
{
	int sel = initial_sel;
	int vol_up_prev = 0;
	int vol_dn_prev = 0;
	int pwr_armed = 0;
	int pwr_holding = 0;
	int bar_shown = 0;
	int last_pct = -1;
	int timeout_armed = (cfg.timeout_s > 0 && entry_ready(&cfg.e[sel]));
	uint64_t pwr_down_at = 0;
	uint64_t hz = keys_tick_hz();
	uint64_t timeout_total = (uint64_t)cfg.timeout_s * hz;
	uint64_t start_tick = keys_ticks();
	uint64_t timeout_at = start_tick + timeout_total;
	uint64_t fb_hold_ticks = hz + hz / 2;
	uint64_t bar_delay_ticks = hz / 3;
	unsigned last_secs = 0xFFFFFFFFu;
	int n = (int)cfg.n;

	if (n < 1)
		n = 1;

	if (keys_init() != 0) {
		ui_draw_error_banner("Button input init failed (SPMI keys)");
		for (;;)
			asm volatile("wfe");
	}

	for (;;) {
		int power = 0, vol_down = 0, vol_up = 0;
		uint64_t now = keys_ticks();

		if (keys_read(&power, &vol_down, &vol_up) != 0) {
			keys_pause();
			continue;
		}

		if (!pwr_armed) {
			if (!power)
				pwr_armed = 1;
			vol_up_prev = vol_up;
			vol_dn_prev = vol_down;
			keys_pause();
			continue;
		}

		if (timeout_armed && (vol_up || vol_down || power)) {
			timeout_armed = 0;
			ui_clear_status_area();
		}

		if (timeout_armed) {
			if (now >= timeout_at) {
				timeout_armed = 0;
				boot_selected(sel);
				pwr_armed = 0;
				continue;
			} else {
				uint64_t rem = timeout_at - now;
				unsigned secs = (unsigned)((rem + hz - 1) / hz);
				int pct = (int)((rem * 100u) / (timeout_total ? timeout_total : 1u));
				if (secs != last_secs || (pct - last_pct >= 5 || last_pct - pct >= 5)) {
					char tmsg[96];
					last_secs = secs;
					last_pct = pct;
					fb_snprintf(tmsg, sizeof(tmsg),
						    "Auto-booting %s in %us  ·  Press any button to pause",
						    cfg.e[sel].title, secs);
					ui_draw_status_pill(tmsg, UI_TEXT_MID, UI_COL_LINUX, pct);
				}
			}
		}

		if (vol_up && !vol_up_prev) {
			int prev = sel;
			sel = (sel + n - 1) % n;
			ui_draw_card(&cfg, prev, 0, android_ok, linux_ok);
			ui_draw_card(&cfg, sel, 1, android_ok, linux_ok);
		}
		vol_up_prev = vol_up;

		if (vol_down && !vol_dn_prev) {
			int prev = sel;
			sel = (sel + 1) % n;
			ui_draw_card(&cfg, prev, 0, android_ok, linux_ok);
			ui_draw_card(&cfg, sel, 1, android_ok, linux_ok);
		}
		vol_dn_prev = vol_down;

		if (power) {
			if (!pwr_holding) {
				pwr_holding = 1;
				pwr_down_at = now;
				bar_shown = 0;
				last_pct = -1;
			} else {
				uint64_t elapsed = now - pwr_down_at;

				if (elapsed >= fb_hold_ticks) {
					ui_draw_status_pill("Rebooting to Fastboot...",
							    UI_TEXT_HI, UI_COL_FASTBOOT, 100);
					keys_reboot_bootloader();
					pwr_holding = 0;
					pwr_armed = 0;
					ui_clear_status_area();
				} else if (elapsed >= bar_delay_ticks) {
					int pct = (int)((elapsed * 100u) / fb_hold_ticks);
					if (!bar_shown || pct - last_pct >= 5) {
						last_pct = pct;
						ui_draw_status_pill("Hold Power 1.5s for Fastboot...",
								    UI_TEXT_HI, UI_COL_FASTBOOT, pct);
						bar_shown = 1;
					}
				}
			}
		} else if (pwr_holding) {
			pwr_holding = 0;
			if (bar_shown) {
				bar_shown = 0;
				ui_clear_status_area();
			}
			boot_selected(sel);
			pwr_armed = 0;
		}

		keys_pause();
	}
}

void main(uint64_t dtb_addr)
{
	(void)dtb_addr;
	int rc;

	fb_set_quiet(1);
	fb_lfill_rect(0, 0, LAND_W, LAND_H, UI_BG);

	rc = mmu_init();
	if (rc <= 0) {
		ui_draw_error_banner("MMU initialization failed");
		for (;;)
			asm volatile("wfe");
	}

	if (ufs_init() == 0) {
		int sync_rc;

		ufs_ok = 1;
		sync_rc = android_sync_boot_os_from_slot_a();
		if (sync_rc == 1) {
			uint64_t hz = keys_tick_hz();
			uint64_t t0 = keys_ticks();

			ui_draw_status_pill("Syncing slot B boot header, restarting...",
					    UI_TEXT_HI, UI_COL_FASTBOOT, -1);
			while (keys_ticks() - t0 < hz * 2)
				;
			keys_reboot();
			for (;;)
				asm volatile("wfe");
		}
		if (android_boot_probe(&aboot) == 0)
			android_ok = 1;
	}

	load_config();

	if (!ufs_ok)
		copy_str_safe(status_badge, sizeof(status_badge), "UFS Init Failed");
	else if (android_ok && linux_ok)
		copy_str_safe(status_badge, sizeof(status_badge), "UFS Ready  ·  Android A  ·  Linux B");
	else if (android_ok && last_probe_note[0])
		fb_snprintf(status_badge, sizeof(status_badge), "Android A  ·  %s", last_probe_note);
	else if (android_ok)
		copy_str_safe(status_badge, sizeof(status_badge), "UFS Ready  ·  Android Slot A");
	else if (linux_ok)
		copy_str_safe(status_badge, sizeof(status_badge), "UFS Ready  ·  Linux Slot B");
	else
		copy_str_safe(status_badge, sizeof(status_badge), "UFS Ready  ·  Fastboot Only");

	ui_draw_screen(&cfg, default_index(), ufs_ok, android_ok, linux_ok, status_badge);
	menu_loop(default_index());
}
