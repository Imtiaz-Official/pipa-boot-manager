#include "blk.h"
#include "minilibc.h"

void blk_from_gpt(struct blkdev *d, const struct gpt_part *part)
{
	memset(d, 0, sizeof(*d));
	d->host = *part;
	d->size_bytes = part->size_bytes;
	d->nextent = 1;
	d->ext[0].log_byte = 0;
	d->ext[0].phys_byte = 0;
	d->ext[0].size = part->size_bytes;
}

int blk_read(const struct blkdev *d, uint64_t byte_off, void *dst, uint32_t len)
{
	uint8_t *out = dst;

	if (!d || !dst)
		return -1;
	if (byte_off > d->size_bytes || len > d->size_bytes - byte_off)
		return -2;

	while (len) {
		unsigned i;
		int found = 0;

		for (i = 0; i < d->nextent; i++) {
			const struct blk_extent *e = &d->ext[i];
			uint64_t rel, chunk, phys;

			if (byte_off < e->log_byte ||
			    byte_off >= e->log_byte + e->size)
				continue;
			rel = byte_off - e->log_byte;
			chunk = e->size - rel;
			if (chunk > len)
				chunk = len;
			phys = e->phys_byte + rel;
			if (gpt_read(&d->host, phys, out, (uint32_t)chunk) != 0)
				return -3;
			out += chunk;
			byte_off += chunk;
			len -= (uint32_t)chunk;
			found = 1;
			break;
		}
		if (!found)
			return -4;
	}
	return 0;
}
