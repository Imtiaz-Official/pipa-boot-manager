#pragma once
#include <stdint.h>

/*
 * Freestanding RFC 1952 (gzip) / RFC 1951 (DEFLATE) decompressor.
 * Zero heap allocation; suitable for bare-metal ARM64 bootloaders.
 */
int gzip_is_gzip(const uint8_t *src, uint32_t len);
int gzip_decompress(const uint8_t *src, uint32_t src_len,
		    uint8_t *dst, uint32_t dst_cap, uint32_t *out_len);
