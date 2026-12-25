#include "inflate.h"
#include "minilibc.h"

/* Fast RFC 1951 / 1952 DEFLATE & gzip inflate with 8-bit Huffman LUT and table CRC32. */

struct inf_tree {
	uint16_t counts[16];
	uint16_t symbols[288];
	uint16_t fast[256]; /* bits [8:0] = sym, bits [15:12] = code_len (0 = slow path) */
};

struct inf_state {
	const uint8_t *src;
	uint32_t src_len;
	uint32_t pos;
	uint32_t bitbuf;
	unsigned bitcnt;

	uint8_t *dst;
	uint32_t dst_cap;
	uint32_t out;
};

static uint32_t rd32_le(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc_tab[256];
static int crc_tab_ready;

static void init_crc_tab(void)
{
	uint32_t i, b;

	if (crc_tab_ready)
		return;
	for (i = 0; i < 256u; i++) {
		uint32_t c = i;
		for (b = 0; b < 8u; b++)
			c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1u)));
		crc_tab[i] = c;
	}
	crc_tab_ready = 1;
}

static uint32_t crc32_ieee(const uint8_t *data, uint32_t len)
{
	uint32_t crc = 0xFFFFFFFFu;
	uint32_t i = 0;

	init_crc_tab();
	while (i < len && ((uintptr_t)(data + i) & 3u)) {
		crc = crc_tab[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
		i++;
	}
	while (i + 4u <= len) {
		uint32_t w = *(const uint32_t *)(const void *)(data + i);
		crc ^= w;
		crc = crc_tab[crc & 0xFFu] ^ (crc >> 8);
		crc = crc_tab[crc & 0xFFu] ^ (crc >> 8);
		crc = crc_tab[crc & 0xFFu] ^ (crc >> 8);
		crc = crc_tab[crc & 0xFFu] ^ (crc >> 8);
		i += 4u;
	}
	while (i < len) {
		crc = crc_tab[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
		i++;
	}
	return ~crc;
}

static inline void refill_bits(struct inf_state *s)
{
	while (s->bitcnt <= 24u && s->pos < s->src_len) {
		s->bitbuf |= (uint32_t)s->src[s->pos++] << s->bitcnt;
		s->bitcnt += 8u;
	}
}

static int get_bits(struct inf_state *s, unsigned n, uint32_t *val)
{
	while (s->bitcnt < n) {
		if (s->pos >= s->src_len)
			return -1;
		s->bitbuf |= (uint32_t)s->src[s->pos++] << s->bitcnt;
		s->bitcnt += 8u;
	}
	*val = s->bitbuf & ((1u << n) - 1u);
	s->bitbuf >>= n;
	s->bitcnt -= n;
	return 0;
}

static int build_tree(struct inf_tree *t, const uint8_t *lengths, unsigned num_syms)
{
	uint16_t offs[16];
	uint16_t sym_code[288];
	uint8_t sym_len[288];
	unsigned i, sum = 0;

	for (i = 0; i < 16u; i++)
		t->counts[i] = 0;
	for (i = 0; i < 256u; i++)
		t->fast[i] = 0;
	for (i = 0; i < num_syms; i++) {
		if (lengths[i] > 15u)
			return -1;
		t->counts[lengths[i]]++;
		sym_len[i] = lengths[i];
	}
	if (t->counts[0] == num_syms)
		return 0;

	{
		unsigned code = 0;
		for (i = 1u; i < 16u; i++) {
			offs[i] = (uint16_t)sum;
			sum += t->counts[i];
			sym_code[i] = (uint16_t)code;
			code = (code + t->counts[i]) << 1;
		}
	}
	if (sum > 288u)
		return -2;

	for (i = 0; i < num_syms; i++) {
		uint8_t l = lengths[i];
		if (l) {
			uint16_t slot = offs[l]++;
			t->symbols[slot] = (uint16_t)i;
		}
	}

	/* Populate 8-bit reversed LUT for codes with length <= 8. */
	{
		unsigned idx = 0, code = 0, len;
		for (len = 1u; len <= 8u; len++) {
			unsigned cnt = t->counts[len];
			unsigned k;
			for (k = 0; k < cnt; k++) {
				unsigned c = code + k;
				unsigned rev = 0, b, fill;
				for (b = 0; b < len; b++) {
					if (c & (1u << (len - 1u - b)))
						rev |= 1u << b;
				}
				fill = 1u << len;
				for (b = rev; b < 256u; b += fill)
					t->fast[b] = (uint16_t)((len << 12) | t->symbols[idx + k]);
			}
			idx += cnt;
			code = (code + cnt) << 1;
		}
	}
	(void)sym_code;
	(void)sym_len;
	return 0;
}

static inline int decode_sym(struct inf_state *s, const struct inf_tree *t, int *sym)
{
	uint16_t entry;
	int code = 0, first = 0, index = 0;
	unsigned len;

	refill_bits(s);
	entry = t->fast[s->bitbuf & 0xFFu];
	if (entry && (unsigned)(entry >> 12) <= s->bitcnt) {
		unsigned l = entry >> 12;
		s->bitbuf >>= l;
		s->bitcnt -= l;
		*sym = (int)(entry & 0x1FFu);
		return 0;
	}

	for (len = 1u; len <= 15u; len++) {
		uint32_t bit = 0;
		int count;

		if (get_bits(s, 1u, &bit) != 0)
			return -1;
		code |= (int)bit;
		count = t->counts[len];
		if (code - count < first) {
			*sym = t->symbols[index + (code - first)];
			return 0;
		}
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	return -2;
}

static void build_fixed_trees(struct inf_tree *lt, struct inf_tree *dt)
{
	uint8_t lengths[288];
	unsigned i;

	for (i = 0; i < 144u; i++)
		lengths[i] = 8u;
	for (; i < 256u; i++)
		lengths[i] = 9u;
	for (; i < 280u; i++)
		lengths[i] = 7u;
	for (; i < 288u; i++)
		lengths[i] = 8u;
	build_tree(lt, lengths, 288u);

	for (i = 0; i < 32u; i++)
		lengths[i] = 5u;
	build_tree(dt, lengths, 32u);
}

static int decode_dynamic_trees(struct inf_state *s, struct inf_tree *lt,
				struct inf_tree *dt)
{
	static const uint8_t order[19] = {
		16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
	};
	static struct inf_tree ct;
	uint8_t clen[19];
	uint8_t lengths[288 + 32];
	uint32_t hlit = 0, hdist = 0, hclen = 0;
	unsigned i, total;

	if (get_bits(s, 5u, &hlit) != 0 ||
	    get_bits(s, 5u, &hdist) != 0 ||
	    get_bits(s, 4u, &hclen) != 0)
		return -1;
	hlit += 257u;
	hdist += 1u;
	hclen += 4u;
	if (hlit > 286u || hdist > 30u || hclen > 19u)
		return -2;

	memset(clen, 0, sizeof(clen));
	for (i = 0; i < hclen; i++) {
		uint32_t v = 0;
		if (get_bits(s, 3u, &v) != 0)
			return -3;
		clen[order[i]] = (uint8_t)v;
	}
	if (build_tree(&ct, clen, 19u) != 0)
		return -4;

	total = hlit + hdist;
	i = 0;
	while (i < total) {
		int sym = 0;
		uint32_t rep = 0;
		uint8_t val = 0;

		if (decode_sym(s, &ct, &sym) != 0)
			return -5;
		if (sym < 16) {
			lengths[i++] = (uint8_t)sym;
			continue;
		}
		if (sym == 16) {
			if (i == 0 || get_bits(s, 2u, &rep) != 0)
				return -6;
			rep += 3u;
			val = lengths[i - 1u];
		} else if (sym == 17) {
			if (get_bits(s, 3u, &rep) != 0)
				return -7;
			rep += 3u;
		} else if (sym == 18) {
			if (get_bits(s, 7u, &rep) != 0)
				return -8;
			rep += 11u;
		} else {
			return -9;
		}
		if (i + rep > total)
			return -10;
		while (rep--)
			lengths[i++] = val;
	}

	if (build_tree(lt, lengths, hlit) != 0)
		return -11;
	if (build_tree(dt, lengths + hlit, hdist) != 0)
		return -12;
	return 0;
}

static int inflate_block_codes(struct inf_state *s, const struct inf_tree *lt,
			       const struct inf_tree *dt)
{
	static const uint16_t len_base[29] = {
		3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
		35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
	};
	static const uint8_t len_ebits[29] = {
		0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
		3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
	};
	static const uint16_t dist_base[30] = {
		1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
		257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
		8193, 12289, 16385, 24577
	};
	static const uint8_t dist_ebits[30] = {
		0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
		7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
	};

	for (;;) {
		int sym = 0;

		if (decode_sym(s, lt, &sym) != 0)
			return -1;
		if (sym < 256) {
			if (s->out >= s->dst_cap)
				return -2;
			s->dst[s->out++] = (uint8_t)sym;
		} else if (sym == 256) {
			return 0;
		} else {
			int dsym = 0;
			uint32_t extra = 0, len, dist, idx;

			idx = (uint32_t)(sym - 257);
			if (idx >= 29u)
				return -3;
			if (len_ebits[idx] && get_bits(s, len_ebits[idx], &extra) != 0)
				return -4;
			len = len_base[idx] + extra;

			if (decode_sym(s, dt, &dsym) != 0)
				return -5;
			if ((uint32_t)dsym >= 30u)
				return -6;
			extra = 0;
			if (dist_ebits[dsym] && get_bits(s, dist_ebits[dsym], &extra) != 0)
				return -7;
			dist = dist_base[dsym] + extra;
			if (dist == 0 || dist > s->out || s->out + len > s->dst_cap)
				return -8;

			{
				uint8_t *d = s->dst + s->out;
				const uint8_t *src_p = d - dist;
				uint32_t k = 0;
				while (k < len) {
					d[k] = src_p[k];
					k++;
				}
				s->out += len;
			}
		}
	}
}

int gzip_is_gzip(const uint8_t *src, uint32_t len)
{
	return src && len >= 18u && src[0] == 0x1Fu && src[1] == 0x8Bu && src[2] == 0x08u;
}

int gzip_decompress(const uint8_t *src, uint32_t src_len,
		    uint8_t *dst, uint32_t dst_cap, uint32_t *out_len)
{
	static struct inf_tree lt, dt;
	struct inf_state s;
	uint8_t flg;
	uint32_t off;
	uint32_t bfinal = 0;
	uint32_t expected_crc, expected_isize, actual_crc;

	if (!gzip_is_gzip(src, src_len) || !dst || !out_len)
		return -1;

	flg = src[3];
	off = 10u;

	if (flg & 0x04u) {
		uint32_t xlen;
		if (off + 2u > src_len)
			return -2;
		xlen = (uint32_t)src[off] | ((uint32_t)src[off + 1u] << 8);
		off += 2u + xlen;
	}
	if (flg & 0x08u) {
		while (off < src_len && src[off] != 0)
			off++;
		off++;
	}
	if (flg & 0x10u) {
		while (off < src_len && src[off] != 0)
			off++;
		off++;
	}
	if (flg & 0x02u)
		off += 2u;
	if (off >= src_len)
		return -3;

	memset(&s, 0, sizeof(s));
	s.src = src;
	s.src_len = src_len;
	s.pos = off;
	s.dst = dst;
	s.dst_cap = dst_cap;

	do {
		uint32_t btype = 0;

		if (get_bits(&s, 1u, &bfinal) != 0 ||
		    get_bits(&s, 2u, &btype) != 0)
			return -4;

		if (btype == 0u) {
			uint32_t len, nlen;

			if (s.bitcnt >= 8u)
				s.pos -= s.bitcnt / 8u;
			s.bitbuf = 0;
			s.bitcnt = 0;
			if (s.pos + 4u > s.src_len)
				return -5;
			len = (uint32_t)s.src[s.pos] | ((uint32_t)s.src[s.pos + 1u] << 8);
			nlen = (uint32_t)s.src[s.pos + 2u] | ((uint32_t)s.src[s.pos + 3u] << 8);
			s.pos += 4u;
			if ((len ^ 0xFFFFu) != nlen)
				return -6;
			if (s.pos + len > s.src_len || s.out + len > s.dst_cap)
				return -7;
			memcpy(s.dst + s.out, s.src + s.pos, len);
			s.pos += len;
			s.out += len;
		} else if (btype == 1u) {
			int rc;
			build_fixed_trees(&lt, &dt);
			rc = inflate_block_codes(&s, &lt, &dt);
			if (rc != 0)
				return rc - 100;
		} else if (btype == 2u) {
			int rc = decode_dynamic_trees(&s, &lt, &dt);
			if (rc != 0)
				return rc - 200;
			rc = inflate_block_codes(&s, &lt, &dt);
			if (rc != 0)
				return rc - 300;
		} else {
			return -8;
		}
	} while (!bfinal);

	if (s.bitcnt >= 8u) {
		uint32_t back = s.bitcnt / 8u;
		s.pos -= back;
	}
	if (s.pos + 8u > s.src_len)
		return -9;

	expected_crc = rd32_le(s.src + s.pos);
	expected_isize = rd32_le(s.src + s.pos + 4u);
	actual_crc = crc32_ieee(s.dst, s.out);
	if (actual_crc != expected_crc || (s.out & 0xFFFFFFFFu) != expected_isize)
		return -10;

	*out_len = s.out;
	return 0;
}
