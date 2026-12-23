#pragma once
#include <stdint.h>

struct gpt_part {
	uint8_t lun;
	char name[37];
	uint64_t first_lba;
	uint64_t last_lba;
	uint64_t size_bytes;
};

/* Szuka partycji po dokładnej nazwie na konkretnym LUN. */
int gpt_find_lun(uint8_t lun, const char *name, struct gpt_part *out);

/* LUN 0, potem 1..5. */
int gpt_find(const char *name, struct gpt_part *out);

/* Szuka <base>_<slot> (np. "boot_a") na wskazanym LUN. */
int gpt_find_slotted(uint8_t lun, const char *base_name, char slot, struct gpt_part *out);

/* Czyta `len` bajtów spod offsetu `byte_off` wewnątrz partycji `part`. */
int gpt_read(const struct gpt_part *part, uint64_t byte_off, void *dst, uint32_t len);
