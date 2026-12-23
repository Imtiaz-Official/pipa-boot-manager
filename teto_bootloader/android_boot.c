/*
 * Udawanie ABL: ładuje Androida ze slotu `slot` i skacze do kernela.
 *
 * DTB składane lokalnie: vendor_boot + dtbo (pipa po model/board-id),
 * potem /memory, ddr_device_type, fstab, cmdline — bez dumpa live FDT.
 */
#include "android_boot.h"
#include "boot_state.h"
#include "font_ter232n.h"
#include "libfdt.h"
#include "minilibc.h"
#include "pipa.h"
#include "ufdt_overlay.h"

void ufdt_heap_reset(void);

/* Panel variants (Xiaomi Pad 6 / pipa). */
#define PANEL_DSI_CSOT \
	"qcom,mdss_dsi_m82_42_02_0b_dual_dphy_video:"
#define PANEL_DSI_TIANMA \
	"qcom,mdss_dsi_m82_36_02_0a_dual_dphy_video:"
#define PANEL_DSI_MAX 96
#define PANEL_WP_MAX  24

#define LUN_USERDATA      LUN_USER
#define LUN_BOOT_FW       LUN_BOOT

#define MISC_BCB_OFFSET   2048u
#define BCB_MAGIC         0x42424100u /* "\0ABB" */

#define BOOT_MAGIC        "ANDROID!"
#define VNDR_MAGIC        "VNDRBOOT"
#define BOOT_PAGE         4096u
#define ARM64_IMAGE_MAGIC 0x644d5241u /* "ARM\x64" @ +56 */

/*
 * Układ pamięci jak w ABL (pipa):
 *   Image a0080000 (tu leży selektor) | scratch a4000000 | tramp a7f00000
 *   DTB a8000000 | ramdisk acbca000 ...
 */
#define LOAD_KERNEL_ADDR  0xa0080000ULL
#define KERNEL_SCRATCH    0xa4000000ULL
#define TRAMPOLINE_ADDR   0xa7f00000ULL
#define TRAMP_MMU_ADDR    0xa7f01000ULL
#define LOAD_DTB_ADDR     0xa8000000ULL
#define LOAD_RAMDISK_ADDR 0xacbca000ULL
#define LOAD_END_LIMIT    0xc0000000ULL
#define DTB_CAP           (4u * 1024u * 1024u) /* bufor roboczy */
#define DTB_FINAL_MAX     (2u * 1024u * 1024u) /* arm64 mapuje DTB max 2 MiB */
#define DTB_RAW_MAX       (4u * 1024u * 1024u)
#define DTBO_MAX          (8u * 1024u * 1024u)
#define OVL_TMP_MAX       (1u * 1024u * 1024u)
#define PACK_TMP_MAX      (4u * 1024u * 1024u)
#define DTBO_SCRATCH      0xa2000000ULL
#define OVL_TMP_ADDR      0xa3700000ULL
#define FDT_SCRATCH       0xa3800000ULL
#define PACK_TMP_ADDR     0xa3c00000ULL /* +4 MiB = KERNEL_SCRATCH */
#define DT_TABLE_MAGIC       0xd7b7ab1eu
#define VENDOR_BOOT_ARGS_OFF 28u
#define VENDOR_BOOT_ARGS_LEN 2048u
#define CMDLINE_MAX          2048u
/* pipa: qcom,board-id = <52 0> (= 0x34) */
#define PIPA_BOARD_ID        52u
#define PIPA_DDR_TYPE        8u /* LPDDR5 — opp-supported-hw */

/* Stałe ABL dla pipa (panel / oled_wp dokładane osobno po detekcji). */
static const char pipa_cmdline_extra[] =
	"androidboot.verifiedbootstate=orange "
	"androidboot.keymaster=1 "
	"androidboot.bootdevice=1d84000.ufshc "
	"androidboot.boot_devices=soc/1d84000.ufshc "
	"androidboot.secureboot=1 "
	"androidboot.hwversion=4.19.0 "
	"androidboot.hwc=GLOBAL "
	"androidboot.hwlevel=MP "
	"androidboot.baseband=apq "
	"androidboot.ori=01 "
	"rootwait ro init=/init "
	"androidboot.force_normal_boot=1 "
	"androidboot.ramdump=disable "
	"androidboot.dp=0x0";

extern void trampoline_code_start(void);
extern void trampoline_code_end(void);
extern uint8_t mmu_table[4096];
extern void mmu_switch_table(uint64_t new_pa);

static void detect_panel_abl(char *dsi, unsigned dsi_cap, char *wp, unsigned wp_cap,
			     const char **name_out);

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
	return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static uint32_t page_align(uint32_t n, uint32_t ps)
{
	return (n + ps - 1u) / ps * ps;
}

/*
 * BCB z `misc`:
 *  - offset 0:    command[32]
 *  - offset 2048: slot_suffix[4] ("_a", "_b") + magic 0x42424100
 */
static void parse_misc(struct android_boot_parts *out)
{
	uint8_t cmd[32];
	uint8_t ab[16];

	out->active_slot = 'a';
	out->bcb_command[0] = 0;

	if (out->misc.size_bytes < MISC_BCB_OFFSET + sizeof(ab))
		return;

	if (gpt_read(&out->misc, 0, cmd, sizeof(cmd)) == 0) {
		unsigned i;
		for (i = 0; i + 1 < sizeof(out->bcb_command) && cmd[i] >= 0x20 && cmd[i] < 0x7f; i++)
			out->bcb_command[i] = (char)cmd[i];
		out->bcb_command[i] = 0;
	}

	if (gpt_read(&out->misc, MISC_BCB_OFFSET, ab, sizeof(ab)) == 0 &&
	    rd32(ab + 4) == BCB_MAGIC) {
		if (ab[0] == '_' && (ab[1] == 'a' || ab[1] == 'b'))
			out->active_slot = (char)ab[1];
		else if (ab[0] == 'a' || ab[0] == 'b')
			out->active_slot = (char)ab[0];
	}
}

int android_boot_probe(struct android_boot_parts *out)
{
	memset(out, 0, sizeof(*out));

	gpt_find_lun(LUN_USERDATA, "misc", &out->misc);
	parse_misc(out);
	/* teto runs from slot B; Android is always slot A. Ignore BCB suffix. */
	out->active_slot = ANDROID_SLOT;

	if (gpt_find_slotted(LUN_BOOT_FW, "boot", ANDROID_SLOT, &out->boot) != 0)
		out->missing_required++;
	if (gpt_find_slotted(LUN_BOOT_FW, "vendor_boot", ANDROID_SLOT, &out->vendor_boot) != 0)
		out->missing_required++;

	gpt_find_slotted(LUN_BOOT_FW, "dtbo", ANDROID_SLOT, &out->dtbo);
	gpt_find_slotted(LUN_BOOT_FW, "vbmeta", ANDROID_SLOT, &out->vbmeta);
	gpt_find_slotted(LUN_BOOT_FW, "init_boot", ANDROID_SLOT, &out->init_boot);

	return (int)out->missing_required;
}

/* Czyta fragment partycji prosto na adres docelowy. */
static int load_range(const struct gpt_part *part, uint64_t off, uint64_t dst,
		      uint32_t len, const char *tag)
{
	int rc = gpt_read(part, off, (void *)(uintptr_t)dst, len);

	fb_printf("load %-10s %6u KB @ %lx %s\n", tag, len / 1024u,
		  (unsigned long)dst, rc ? "FAIL" : "ok");
	if (rc)
		fb_printf("  rc=%d\n", rc);
	return rc;
}

/* Nagłówek boot/init_boot (v3/v4): kernel_size @8, ramdisk_size @12. */
static int read_boot_hdr(const struct gpt_part *p, uint32_t *kernel_size,
			 uint32_t *rd_size)
{
	uint8_t h[BOOT_PAGE];

	if (!p->size_bytes || gpt_read(p, 0, h, sizeof(h)) != 0 ||
	    memcmp(h, BOOT_MAGIC, 8) != 0)
		return -1;
	*kernel_size = rd32(h + 8);
	*rd_size = rd32(h + 12);
	return 0;
}

static uint32_t rd32_be(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/*
 * FDT w dtbo/vendor_boot często NIE jest 8-byte aligned (ovl[9] @ 0x4107c3).
 * libfdt wtedy zwraca FDT_ERR_ALIGNMENT — kopiuj na wyrównany bufor.
 * Czyta header BE bez fdt_check_header (safe na unaligned).
 */
static int fdt_load_aligned(const uint8_t *src, uint32_t src_max,
			    uint8_t *dst, uint32_t dst_max, uint32_t *out_sz)
{
	uint32_t mag, sz;

	if (!src || !dst)
		return -1;
	mag = rd32_be(src);
	if (mag != 0xd00dfeedu)
		return -2;
	sz = rd32_be(src + 4);
	if (sz < 32 || sz > dst_max || (src_max && sz > src_max))
		return -3;
	memcpy(dst, src, sz);
	if (fdt_check_header(dst) != 0)
		return -4;
	if (out_sz)
		*out_sz = sz;
	return 0;
}

/*
 * `base_src` może być unaligned w multi-DTB.
 * Wynik z wolnym miejscem → `dst` (DTB_CAP).
 */
static int apply_one_overlay(void *dst, const uint8_t *base_src, uint32_t base_max,
			     const uint8_t *ovl, uint32_t ovl_max)
{
	uint8_t *otmp = (uint8_t *)(uintptr_t)OVL_TMP_ADDR;
	uint8_t *packed = (uint8_t *)(uintptr_t)PACK_TMP_ADDR;
	void *ovl_ptr;
	uint32_t ovl_sz = 0, base_sz = 0;
	int rc;

	rc = fdt_load_aligned(ovl, ovl_max, otmp, OVL_TMP_MAX, &ovl_sz);
	if (rc) {
		fb_printf("    ovl align/load %d (ptr=%p)\n", rc, ovl);
		return -102;
	}
	rc = fdt_load_aligned(base_src, base_max, packed, PACK_TMP_MAX, &base_sz);
	if (rc) {
		fb_printf("    base align/load %d (ptr=%p)\n", rc, base_src);
		return -103;
	}
	fb_printf("    apply: base=%uKB ovl=%uKB\n",
		  base_sz / 1024u, ovl_sz / 1024u);

	/* ufdt na spakowanym PACK_TMP */
	rc = fdt_pack(packed);
	if (rc == 0) {
		ovl_ptr = otmp;
		ufdt_heap_reset();
		fb_printf("    ufdt...\n");
		rc = ufdt_apply_multioverlay((struct fdt_header *)packed,
					     PACK_TMP_MAX, &ovl_ptr, 1);
		if (rc == 0) {
			rc = fdt_open_into(packed, dst, (int)DTB_CAP);
			if (rc) {
				fb_printf("    ufdt open_into dst %d\n", rc);
				return rc;
			}
			fb_printf("    ufdt OK -> %u KB\n",
				  (unsigned)fdt_totalsize(dst) / 1024u);
			return 0;
		}
		fb_printf("    ufdt fail %d\n", rc);
		/* odtwórz bazę — ovl_ptr/ufdt mogły uszkodzić packed */
		rc = fdt_load_aligned(base_src, base_max, packed, PACK_TMP_MAX, &base_sz);
		if (rc)
			return -103;
	}

	/* libfdt: open_into dst, świeża kopia ovl (apply niszczy overlay) */
	rc = fdt_open_into(packed, dst, (int)DTB_CAP);
	if (rc) {
		fb_printf("    libfdt open_into %d\n", rc);
		return rc;
	}
	rc = fdt_load_aligned(ovl, ovl_max, otmp, OVL_TMP_MAX, &ovl_sz);
	if (rc)
		return -102;
	fb_printf("    libfdt overlay (wait)...\n");
	rc = fdt_overlay_apply(dst, otmp);
	if (rc) {
		fb_printf("    libfdt fail %d (%s)\n", rc, fdt_strerror(rc));
		return rc;
	}
	fb_printf("    libfdt OK -> %u KB\n",
		  (unsigned)fdt_totalsize(dst) / 1024u);
	return 0;
}

/* Policz sklejone DTB — bez fdt_check_header (wpisy bywają unaligned). */
static unsigned count_base_dtbs(const uint8_t *blob, uint32_t blob_size)
{
	uint32_t off = 0;
	unsigned n = 0;

	while (off + 8 <= blob_size) {
		uint32_t mag = rd32_be(blob + off);
		uint32_t sz;

		if (mag != 0xd00dfeedu)
			break;
		sz = rd32_be(blob + off + 4);
		if (sz < 32 || off + sz > blob_size)
			break;
		n++;
		off += sz;
	}
	return n;
}

static const uint8_t *base_dtb_by_index(const uint8_t *blob, uint32_t blob_size,
					unsigned want)
{
	uint32_t off = 0;
	unsigned n = 0;

	while (off + 8 <= blob_size) {
		uint32_t mag = rd32_be(blob + off);
		uint32_t sz;

		if (mag != 0xd00dfeedu)
			break;
		sz = rd32_be(blob + off + 4);
		if (sz < 32 || off + sz > blob_size)
			break;
		if (n == want)
			return blob + off;
		n++;
		off += sz;
	}
	return 0;
}

/*
 * Usuwa tokeny zaczynające się od `key` (np. "androidboot.fstab_suffix=")
 * i dokleja key+val na końcu — last-wins dla init/fs_mgr.
 */
static void cmdline_force(char *cmd, unsigned cap, const char *key, const char *val)
{
	char tmp[CMDLINE_MAX];
	unsigned klen = strlen(key), vlen = strlen(val), o = 0;
	const char *p = cmd;

	if (cap > sizeof(tmp))
		cap = sizeof(tmp);
	while (*p) {
		const char *tok;
		unsigned tlen = 0;

		while (*p == ' ')
			p++;
		if (!*p)
			break;
		tok = p;
		while (*p && *p != ' ')
			p++, tlen++;
		if (tlen >= klen && strncmp(tok, key, klen) == 0)
			continue;
		if (o + 1 + tlen + 1 >= cap)
			break;
		if (o)
			tmp[o++] = ' ';
		memcpy(tmp + o, tok, tlen);
		o += tlen;
	}
	if (o + 1 + klen + vlen + 1 <= cap) {
		if (o)
			tmp[o++] = ' ';
		memcpy(tmp + o, key, klen);
		o += klen;
		memcpy(tmp + o, val, vlen);
		o += vlen;
	}
	tmp[o] = 0;
	memcpy(cmd, tmp, o + 1);
}

static void cmdline_append(char *cmd, unsigned cap, const char *add)
{
	unsigned n, a;

	if (!add || !add[0])
		return;
	n = strlen(cmd);
	a = strlen(add);
	if (!n) {
		if (a + 1 > cap)
			return;
		memcpy(cmd, add, a + 1);
		return;
	}
	if (n + 1 + a + 1 > cap)
		return;
	cmd[n++] = ' ';
	memcpy(cmd + n, add, a + 1);
}

/* Szuka tokenu `key` (=wartość) w cmdline; kopiuje wartość do out. */
static int cmdline_get(const char *cmd, const char *key, char *out, unsigned cap)
{
	unsigned klen = strlen(key);
	const char *p = cmd;

	if (!cmd || !key || !out || cap < 2)
		return 0;
	out[0] = 0;
	while (*p) {
		const char *tok;
		unsigned tlen = 0;

		while (*p == ' ')
			p++;
		if (!*p)
			break;
		tok = p;
		while (*p && *p != ' ')
			p++, tlen++;
		if (tlen > klen && strncmp(tok, key, klen) == 0) {
			unsigned vlen = tlen - klen;

			if (vlen + 1 > cap)
				vlen = cap - 1;
			memcpy(out, tok + klen, vlen);
			out[vlen] = 0;
			return 1;
		}
	}
	return 0;
}

static int bootargs_has(const char *ba, const char *needle)
{
	unsigned nlen, i, j;

	if (!ba || !needle || !needle[0])
		return 0;
	nlen = strlen(needle);
	for (i = 0; ba[i]; i++) {
		for (j = 0; j < nlen; j++) {
			if (!ba[i + j] || ba[i + j] != needle[j])
				break;
		}
		if (j == nlen)
			return 1;
	}
	return 0;
}

/*
 * ABL/XBL wykrywa panel przy continuous splash i dokleja do bootargs FDT
 * (x0). Czytamy to ZANIM nadpiszemy DTB pod Androida.
 *
 * CSOT  = m82_42_02_0b  (display_maker 0x42)
 * Tianma = m82_36_02_0a  (display_maker 0x36)
 *
 * oled_wp jest per-egzemplarz — bierzemy z ABL; jak brak, pomijamy
 * (kernel odczyta z panelu).
 */
static void detect_panel_abl(char *dsi, unsigned dsi_cap, char *wp, unsigned wp_cap,
			     const char **name_out)
{
	const void *abl = (const void *)(uintptr_t)g_boot_state.x0_dtb;
	const char *ba = 0;
	int chosen, blen = 0;
	char tmp[CMDLINE_MAX];
	unsigned i;

	dsi[0] = 0;
	wp[0] = 0;
	if (name_out)
		*name_out = "?";

	if (!abl || fdt_check_header(abl) != 0) {
		fb_printf("panel: ABL FDT invalid, default CSOT\n");
		goto fallback_csot;
	}
	chosen = fdt_path_offset(abl, "/chosen");
	if (chosen < 0) {
		fb_printf("panel: no /chosen in ABL FDT\n");
		goto fallback_csot;
	}
	ba = (const char *)fdt_getprop(abl, chosen, "bootargs", &blen);
	if (!ba || blen < 2) {
		fb_printf("panel: no ABL bootargs\n");
		goto fallback_csot;
	}
	i = 0;
	while (i + 1 < sizeof(tmp) && i + 1 < (unsigned)blen && ba[i])
		tmp[i] = ba[i], i++;
	tmp[i] = 0;

	cmdline_get(tmp, "msm_drm.dsi_display0=", dsi, dsi_cap);
	cmdline_get(tmp, "androidboot.oled_wp=", wp, wp_cap);

	if (dsi[0]) {
		if (bootargs_has(dsi, "m82_36")) {
			if (name_out)
				*name_out = "Tianma";
		} else if (bootargs_has(dsi, "m82_42")) {
			if (name_out)
				*name_out = "CSOT";
		} else if (name_out) {
			*name_out = "other";
		}
		fb_printf("panel: ABL %s dsi=%s", name_out ? *name_out : "?", dsi);
		if (wp[0])
			fb_printf(" wp=%s", wp);
		fb_printf("\n");
		return;
	}

	/* ABL nie podał dsi_display0 — zgadnij po substringu w bootargs. */
	if (bootargs_has(tmp, "m82_36")) {
		unsigned n = strlen(PANEL_DSI_TIANMA);

		if (n + 1 > dsi_cap)
			n = dsi_cap - 1;
		memcpy(dsi, PANEL_DSI_TIANMA, n);
		dsi[n] = 0;
		if (name_out)
			*name_out = "Tianma";
		fb_printf("panel: ABL hint Tianma (m82_36)\n");
		return;
	}
	if (bootargs_has(tmp, "m82_42")) {
		unsigned n = strlen(PANEL_DSI_CSOT);

		if (n + 1 > dsi_cap)
			n = dsi_cap - 1;
		memcpy(dsi, PANEL_DSI_CSOT, n);
		dsi[n] = 0;
		if (name_out)
			*name_out = "CSOT";
		fb_printf("panel: ABL hint CSOT (m82_42)\n");
		return;
	}

	fb_printf("panel: not in ABL bootargs, default CSOT\n");
fallback_csot:
	{
		unsigned n = strlen(PANEL_DSI_CSOT);

		if (n + 1 > dsi_cap)
			n = dsi_cap - 1;
		memcpy(dsi, PANEL_DSI_CSOT, n);
		dsi[n] = 0;
	}
	if (name_out)
		*name_out = "CSOT";
}

static void cmdline_apply_panel(char *cmd, unsigned cap,
				const char *dsi, const char *wp)
{
	if (dsi && dsi[0])
		cmdline_force(cmd, cap, "msm_drm.dsi_display0=", dsi);
	if (wp && wp[0])
		cmdline_force(cmd, cap, "androidboot.oled_wp=", wp);
	else
		fb_printf("panel: oled_wp omitted (kernel reads panel)\n");
}

static int name_has_pipa(const char *s)
{
	unsigned i;

	if (!s)
		return 0;
	for (i = 0; s[i]; i++) {
		if ((s[i] == 'p' || s[i] == 'P') &&
		    (s[i + 1] == 'i' || s[i + 1] == 'I') &&
		    (s[i + 2] == 'p' || s[i + 2] == 'P') &&
		    (s[i + 3] == 'a' || s[i + 3] == 'A'))
			return 1;
	}
	return 0;
}

/* True jeśli overlay wygląda na pipa (model lub board-id). */
static int overlay_is_pipa(const uint8_t *ovl, uint32_t ovl_max)
{
	uint8_t *otmp = (uint8_t *)(uintptr_t)OVL_TMP_ADDR;
	uint32_t sz = 0;
	const char *model;
	const uint32_t *bid;
	int len = 0;

	if (fdt_load_aligned(ovl, ovl_max, otmp, OVL_TMP_MAX, &sz))
		return 0;
	model = (const char *)fdt_getprop(otmp, 0, "model", &len);
	if (name_has_pipa(model))
		return 1;
	bid = (const uint32_t *)fdt_getprop(otmp, 0, "qcom,board-id", &len);
	if (bid && len >= 4 && fdt32_to_cpu(bid[0]) == PIPA_BOARD_ID)
		return 1;
	return 0;
}

/*
 * ABL kopiuje do wynikowego DTB właściwości z korzenia nakładki (model,
 * compatible, qcom,board-id) — samo fdt_overlay/ufdt ich nie rusza, a kernel
 * zmienia zachowanie sterowników (bus/kgsl/kamera) po compatible.
 */
static void copy_overlay_root_props(void *dst, const uint8_t *ovl, uint32_t ovl_max)
{
	static const char *const keys[] = { "model", "compatible", "qcom,board-id" };
	uint8_t *otmp = (uint8_t *)(uintptr_t)OVL_TMP_ADDR;
	uint32_t sz = 0;
	unsigned i;

	if (fdt_load_aligned(ovl, ovl_max, otmp, OVL_TMP_MAX, &sz)) {
		fb_printf("WARN: ovl root props: load fail\n");
		return;
	}
	for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		int len = 0;
		const void *v = fdt_getprop(otmp, 0, keys[i], &len);
		int rc;

		if (!v || len <= 0)
			continue;
		rc = fdt_setprop(dst, 0, keys[i], v, len);
		fb_printf("root %s (%d B) rc=%d\n", keys[i], len, rc);
	}
}

/*
 * DTB = baza z vendor_boot + overlay dtbo[pipa].
 * Zwraca użyty dtbo_idx / dtb_idx przez out_*.
 */
static int build_dtb_from_vendor(void *dst, const struct gpt_part *vendor,
				 uint64_t dtb_off, uint32_t dtb_size,
				 const struct gpt_part *dtbo,
				 uint32_t *out_dtbo_idx, uint32_t *out_dtb_idx)
{
	uint8_t *raw = (uint8_t *)(uintptr_t)FDT_SCRATCH;
	uint8_t *dtbo_img = (uint8_t *)(uintptr_t)DTBO_SCRATCH;
	uint32_t dtbo_load, dtbo_total, ecount, esize, eoff;
	unsigned nbase, bi, idx;
	int pipa_idx = -1;

	if (load_range(vendor, dtb_off, FDT_SCRATCH, dtb_size, "dtb"))
		return -7;
	nbase = count_base_dtbs(raw, dtb_size);
	fb_printf("dtb blob %u KB, %u base(s)\n", dtb_size / 1024u, nbase);
	if (!nbase)
		return -8;
	if (nbase > 8)
		nbase = 8;

	dtbo_load = (uint32_t)dtbo->size_bytes;
	if (dtbo_load > DTBO_MAX)
		dtbo_load = DTBO_MAX;
	if (load_range(dtbo, 0, DTBO_SCRATCH, dtbo_load, "dtbo"))
		return -2;
	if (rd32_be(dtbo_img) != DT_TABLE_MAGIC)
		return -3;
	dtbo_total = rd32_be(dtbo_img + 4);
	if (dtbo_total > dtbo_load)
		dtbo_total = dtbo_load;
	esize = rd32_be(dtbo_img + 12);
	ecount = rd32_be(dtbo_img + 16);
	eoff = rd32_be(dtbo_img + 20);
	fb_printf("dtbo: %u entries, pick pipa\n", ecount);

	for (idx = 0; idx < ecount; idx++) {
		const uint8_t *ent = dtbo_img + eoff + idx * esize;
		uint32_t dsz = rd32_be(ent + 0);
		uint32_t doff = rd32_be(ent + 4);

		if (!dsz || doff + dsz > dtbo_total)
			continue;
		if (overlay_is_pipa(dtbo_img + doff, dsz)) {
			pipa_idx = (int)idx;
			fb_printf("  ovl[%u] = pipa\n", idx);
			break;
		}
	}
	if (pipa_idx < 0) {
		fb_printf("no pipa overlay in dtbo\n");
		return -5;
	}

	{
		const uint8_t *ent = dtbo_img + eoff + (unsigned)pipa_idx * esize;
		uint32_t dsz = rd32_be(ent + 0);
		uint32_t doff = rd32_be(ent + 4);
		const uint8_t *ovl_bytes = dtbo_img + doff;

		for (bi = 0; bi < nbase; bi++) {
			const uint8_t *base = base_dtb_by_index(raw, dtb_size, bi);
			int rc;

			if (!base)
				continue;
			fb_printf("  base#%u %u KB\n", bi,
				  rd32_be(base + 4) / 1024u);
			rc = apply_one_overlay(dst, base, rd32_be(base + 4),
					       ovl_bytes, dsz);
			if (rc) {
				fb_printf("    fail rc=%d\n", rc);
				continue;
			}
			copy_overlay_root_props(dst, ovl_bytes, dsz);
			fb_printf("OK base#%u + ovl[%u] -> %u KB\n", bi,
				  (unsigned)pipa_idx,
				  (unsigned)fdt_totalsize(dst) / 1024u);
			if (out_dtbo_idx)
				*out_dtbo_idx = (uint32_t)pipa_idx;
			if (out_dtb_idx)
				*out_dtb_idx = bi;
			return 0;
		}
	}
	return -22;
}

/* pipa 8 GiB — vendor DTB ma /memory reg=0; ABL to uzupełnia. */
static void patch_memory_pipa(void *dtb)
{
	int m = fdt_path_offset(dtb, "/memory");
	uint32_t reg[8];
	uint32_t ddr;
	int rc;

	if (m < 0) {
		fb_printf("WARN: no /memory\n");
		return;
	}
	reg[0] = cpu_to_fdt32(0);
	reg[1] = cpu_to_fdt32(0x80000000u);
	reg[2] = cpu_to_fdt32(0);
	reg[3] = cpu_to_fdt32(0x3bb00000u);
	reg[4] = cpu_to_fdt32(0);
	reg[5] = cpu_to_fdt32(0xc0000000u);
	reg[6] = cpu_to_fdt32(1);
	reg[7] = cpu_to_fdt32(0xc0000000u);
	rc = fdt_setprop(dtb, m, "reg", reg, sizeof(reg));
	fb_printf("memory reg patch rc=%d\n", rc);
	ddr = cpu_to_fdt32(PIPA_DDR_TYPE);
	rc = fdt_setprop(dtb, m, "ddr_device_type", &ddr, sizeof(ddr));
	fb_printf("ddr_device_type=%u rc=%d\n", PIPA_DDR_TYPE, rc);
}

/*
 * Dynamic partitions (super): first-stage nie może montować fizycznego
 * system/vendor z DT — ABL ustawia status=disabled.
 */
#define FSTAB_PATH "/firmware/android/fstab"

static void fix_android_fstab_dynamic(void *dst)
{
	static const char *const disable[] = {
		"system", "vendor", "product", "system_ext", "odm",
		"odm_dlkm", "vendor_dlkm", "system_dlkm",
	};
	int fs = fdt_path_offset(dst, FSTAB_PATH);
	unsigned i;

	if (fs < 0)
		return;
	for (i = 0; i < sizeof(disable) / sizeof(disable[0]); i++) {
		int dn = fdt_subnode_offset(dst, fs, disable[i]);
		int rc;

		if (dn < 0)
			continue;
		rc = fdt_setprop_string(dst, dn, "status", "disabled");
		fb_printf("fstab/%s: disabled rc=%d\n", disable[i], rc);
	}
	{
		int vb = fdt_path_offset(dst, "/firmware/android/vbmeta");

		if (vb >= 0) {
			int rc = fdt_setprop_string(dst, vb, "parts",
						    "vbmeta,boot,system,vendor,dtbo");
			fb_printf("vbmeta parts rc=%d\n", rc);
		}
	}
}

int android_boot_go(char slot)
{
	struct gpt_part boot, vendor, init_boot;
	uint8_t vhdr[BOOT_PAGE];
	char cmdline[CMDLINE_MAX];
	char panel_dsi[PANEL_DSI_MAX];
	char panel_wp[PANEL_WP_MAX];
	const char *panel_name = "?";

	uint32_t kernel_size = 0, boot_rd_size = 0, init_ksz = 0, init_rd_size = 0;
	uint32_t vpage, vver, vrd_size, vhdr_pages, vrd_pages, vdtb_pages, vdtb_size;
	uint32_t bootconfig_size = 0, bc_off = 0;
	uint32_t gen_off = 0, gen_size = 0, total_rd;
	const struct gpt_part *gen_src = 0;
	uint64_t rd_pos;
	uint32_t dtb_bytes;
	uint64_t image_size, kernel_addr = LOAD_KERNEL_ADDR;
	const uint8_t *khdr;
	void *dtb = (void *)(uintptr_t)LOAD_DTB_ADDR;
	int chosen, rc, blen = 0;

	(void)slot;
	slot = ANDROID_SLOT;

	fb_print_set_color(FB_COLOR_CYAN, FB_COLOR_BLACK);
	fb_printf("\n>>> BOOT ANDROID slot _%c\n", slot);
	fb_print_set_color(FB_COLOR_WHITE, FB_COLOR_BLACK);

	/* Zanim nadpiszemy DTB — ABL mógł położyć FDT pod tym samym adresem. */
	detect_panel_abl(panel_dsi, sizeof(panel_dsi), panel_wp, sizeof(panel_wp),
			 &panel_name);

	memset(&boot, 0, sizeof(boot));
	memset(&vendor, 0, sizeof(vendor));
	memset(&init_boot, 0, sizeof(init_boot));

	if (gpt_find_slotted(LUN_BOOT_FW, "boot", slot, &boot) != 0) {
		fb_printf("no boot_%c\n", slot);
		return -1;
	}
	if (gpt_find_slotted(LUN_BOOT_FW, "vendor_boot", slot, &vendor) != 0) {
		fb_printf("no vendor_boot_%c\n", slot);
		return -2;
	}
	gpt_find_slotted(LUN_BOOT_FW, "init_boot", slot, &init_boot);
	fb_printf("parts: %s + %s + %s\n", boot.name, vendor.name,
		  init_boot.size_bytes ? init_boot.name : "(no init_boot)");

	/* ---- boot.img: rozmiar kernela ---- */
	if (read_boot_hdr(&boot, &kernel_size, &boot_rd_size) != 0) {
		fb_printf("bad boot magic\n");
		return -5;
	}
	if (!kernel_size || kernel_size > 128u * 1024u * 1024u) {
		fb_printf("bad kernel_size %u\n", kernel_size);
		return -6;
	}

	/* ---- generic ramdisk: init_boot (A13+), inaczej boot ---- */
	if (read_boot_hdr(&init_boot, &init_ksz, &init_rd_size) == 0 && init_rd_size) {
		gen_src = &init_boot;
		gen_off = BOOT_PAGE + page_align(init_ksz, BOOT_PAGE);
		gen_size = init_rd_size;
	} else if (boot_rd_size) {
		gen_src = &boot;
		gen_off = BOOT_PAGE + page_align(kernel_size, BOOT_PAGE);
		gen_size = boot_rd_size;
	}

	/* ---- vendor_boot (v3/v4): nagłówek, vendor ramdisk, bootconfig ---- */
	if (gpt_read(&vendor, 0, vhdr, sizeof(vhdr)) != 0 ||
	    memcmp(vhdr, VNDR_MAGIC, 8) != 0) {
		fb_printf("bad vendor_boot magic\n");
		return -3;
	}
	{
		uint32_t hdr_size = rd32(vhdr + 2096);

		vver = rd32(vhdr + 8);
		vpage = rd32(vhdr + 12);
		if (vpage < 2048 || vpage > 65536)
			vpage = BOOT_PAGE;
		vrd_size = rd32(vhdr + 24);
		if (!hdr_size)
			hdr_size = (vver >= 4) ? 2128u : 2112u;
		vhdr_pages = page_align(hdr_size, vpage) / vpage;
		vrd_pages = page_align(vrd_size, vpage) / vpage;
		vdtb_size = rd32(vhdr + 2100);
		vdtb_pages = page_align(vdtb_size, vpage) / vpage;

		if (vver >= 4) {
			uint32_t tbl_pages = page_align(rd32(vhdr + 2112), vpage) / vpage;

			bootconfig_size = rd32(vhdr + 2124);
			bc_off = (vhdr_pages + vrd_pages + vdtb_pages + tbl_pages) * vpage;
		}
	}

	total_rd = vrd_size + gen_size + bootconfig_size;
	fb_printf("sizes: kernel=%u KB | vrd=%u KB gen=%u KB bc=%u B\n",
		  kernel_size / 1024u, vrd_size / 1024u, gen_size / 1024u,
		  bootconfig_size);
	if (LOAD_RAMDISK_ADDR + total_rd > LOAD_END_LIMIT) {
		fb_printf("ramdisk too big\n");
		return -21;
	}

	/* ---- ramdisk: vendor | generic | bootconfig (jak ABL) ---- */
	rd_pos = LOAD_RAMDISK_ADDR;
	if (vrd_size) {
		if (load_range(&vendor, (uint64_t)vhdr_pages * vpage, rd_pos,
			       vrd_size, "vendor_rd"))
			return -10;
		rd_pos += vrd_size;
	}
	if (gen_size) {
		if (load_range(gen_src, gen_off, rd_pos, gen_size, "generic_rd"))
			return -11;
		rd_pos += gen_size;
	}
	if (bootconfig_size) {
		if (load_range(&vendor, bc_off, rd_pos, bootconfig_size, "bootconfig"))
			return -12;
		rd_pos += bootconfig_size;
	}
	total_rd = (uint32_t)(rd_pos - LOAD_RAMDISK_ADDR);

	/* ---- DTB: vendor_boot + dtbo[pipa] + łatki ABL ---- */
	{
		struct gpt_part dtbo;
		uint32_t dtbo_idx = 0, dtb_idx = 0;
		char suf[3] = { '_', slot, 0 };
		char idxbuf[12];
		const char *ba;
		unsigned i;

		memset(&dtbo, 0, sizeof(dtbo));
		gpt_find_slotted(LUN_BOOT_FW, "dtbo", slot, &dtbo);
		if (!vdtb_size || vdtb_size > DTB_RAW_MAX || !dtbo.size_bytes) {
			fb_printf("no vendor dtb/dtbo\n");
			return -8;
		}
		rc = build_dtb_from_vendor(dtb, &vendor,
					   (uint64_t)(vhdr_pages + vrd_pages) * vpage,
					   vdtb_size, &dtbo, &dtbo_idx, &dtb_idx);
		if (rc) {
			fb_printf("vendor+dtbo fail %d\n", rc);
			return -8;
		}
		patch_memory_pipa(dtb);
		fix_android_fstab_dynamic(dtb);

		chosen = fdt_path_offset(dtb, "/chosen");
		if (chosen < 0) {
			fb_printf("no /chosen (%d)\n", chosen);
			return -13;
		}

		/* cmdline = bootargs z DTB + vendor_boot cmdline + pipa/ABL extras */
		cmdline[0] = 0;
		ba = (const char *)fdt_getprop(dtb, chosen, "bootargs", &blen);
		if (ba && blen > 1) {
			i = 0;
			while (i + 1 < sizeof(cmdline) && i + 1 < (unsigned)blen && ba[i])
				cmdline[i] = ba[i], i++;
			cmdline[i] = 0;
		}
		cmdline_append(cmdline, sizeof(cmdline),
			       (const char *)(vhdr + VENDOR_BOOT_ARGS_OFF));
		cmdline_append(cmdline, sizeof(cmdline), pipa_cmdline_extra);
		cmdline_apply_panel(cmdline, sizeof(cmdline), panel_dsi, panel_wp);
		cmdline_force(cmdline, sizeof(cmdline), "androidboot.slot_suffix=",
			      suf);
		cmdline_force(cmdline, sizeof(cmdline), "androidboot.fstab_suffix=",
			      "default");
		/* dtbo_idx / dtb_idx jako tekst */
		idxbuf[0] = 0;
		{
			unsigned v = dtbo_idx, p = 0, q;
			char tmp[12];

			if (!v) {
				idxbuf[0] = '0';
				idxbuf[1] = 0;
			} else {
				while (v && p < sizeof(tmp)) {
					tmp[p++] = (char)('0' + (v % 10u));
					v /= 10u;
				}
				q = 0;
				while (p)
					idxbuf[q++] = tmp[--p];
				idxbuf[q] = 0;
			}
		}
		cmdline_force(cmdline, sizeof(cmdline), "androidboot.dtbo_idx=",
			      idxbuf);
		idxbuf[0] = (char)('0' + (dtb_idx % 10u));
		idxbuf[1] = 0;
		cmdline_force(cmdline, sizeof(cmdline), "androidboot.dtb_idx=",
			      idxbuf);
		fb_printf("composed dtbo_idx=%u dtb_idx=%u\n", dtbo_idx, dtb_idx);
	}

	chosen = fdt_path_offset(dtb, "/chosen");
	if (chosen < 0) {
		fb_printf("no /chosen (%d)\n", chosen);
		return -13;
	}

	rc = fdt_setprop_string(dtb, chosen, "bootargs", cmdline);
	if (rc) {
		fb_printf("FATAL bootargs %d (%s)\n", rc, fdt_strerror(rc));
		return -23;
	}
	rc = fdt_setprop_u64(dtb, chosen, "linux,initrd-start", LOAD_RAMDISK_ADDR);
	if (!rc)
		rc = fdt_setprop_u64(dtb, chosen, "linux,initrd-end",
				     LOAD_RAMDISK_ADDR + total_rd);
	if (rc) {
		fb_printf("FATAL initrd props %d\n", rc);
		return -14;
	}

	rc = fdt_pack(dtb);
	if (rc)
		fb_printf("fdt_pack %d (cont)\n", rc);
	dtb_bytes = (uint32_t)fdt_totalsize(dtb);
	if (dtb_bytes > DTB_FINAL_MAX) {
		fb_printf("dtb too big for arm64 (%u KB)\n", dtb_bytes / 1024u);
		return -24;
	}
	fb_printf("dtb %u KB @ %lx, initrd %lx-%lx\n", dtb_bytes / 1024u,
		  (unsigned long)LOAD_DTB_ADDR, (unsigned long)LOAD_RAMDISK_ADDR,
		  (unsigned long)(LOAD_RAMDISK_ADDR + total_rd));

	/* ---- kernel: scratch -> 0xa0080000 przez trampolinę (jak ABL) ---- */
	if (KERNEL_SCRATCH + kernel_size > TRAMPOLINE_ADDR) {
		fb_printf("kernel too big for scratch\n");
		return -19;
	}
	if (load_range(&boot, BOOT_PAGE, KERNEL_SCRATCH, kernel_size, "kernel"))
		return -16;

	khdr = (const uint8_t *)(uintptr_t)KERNEL_SCRATCH;
	if (rd32(khdr + 56) != ARM64_IMAGE_MAGIC) {
		fb_printf("kernel is not raw arm64 Image (gz?) magic=%x\n",
			  rd32(khdr + 56));
		return -18;
	}
	image_size = rd64(khdr + 16);
	if (!image_size || image_size < kernel_size)
		image_size = kernel_size;
	if (kernel_addr + image_size > TRAMPOLINE_ADDR) {
		fb_printf("kernel image too big (hits trampoline)\n");
		return -19;
	}

	{
		uintptr_t tsz = (uintptr_t)trampoline_code_end -
				(uintptr_t)trampoline_code_start;

		if (tsz == 0 || tsz > 4096u) {
			fb_printf("bad trampoline size %lu\n", (unsigned long)tsz);
			return -20;
		}
		memcpy((void *)(uintptr_t)TRAMPOLINE_ADDR,
		       (const void *)trampoline_code_start, tsz);
		memcpy((void *)(uintptr_t)TRAMP_MMU_ADDR, mmu_table, 4096u);
		mmu_switch_table(TRAMP_MMU_ADDR);
		asm volatile("dsb sy; ic iallu; dsb sy; isb" ::: "memory");
	}

	fb_printf("jump EL%u Image %lx img=%lu KB\n", g_boot_state.el,
		  (unsigned long)kernel_addr, (unsigned long)(image_size / 1024u));

	{
		typedef void (*tramp_fn)(uint64_t dtb, uint64_t entry,
					 uint64_t src, uint64_t dst,
					 uint64_t ksize, uint64_t dtb_sz,
					 uint64_t rd, uint64_t rd_sz);
		tramp_fn tramp = (tramp_fn)(uintptr_t)TRAMPOLINE_ADDR;

		tramp(LOAD_DTB_ADDR, kernel_addr, KERNEL_SCRATCH, kernel_addr,
		      kernel_size, dtb_bytes, LOAD_RAMDISK_ADDR, total_rd);
	}

	fb_printf("trampoline returned?!\n");
	return -99;
}
