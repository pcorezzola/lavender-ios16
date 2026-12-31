/*
 * Fast MIPI RAW10 (5 bytes / 4 pixels) -> BGRA8888 2x2 debayer.
 * Supports GRBG (fmt=0: S5KGM1, S5K5E8) and BGGR (fmt=1: OV13855).
 */
#ifndef LVCAM_RAW_H
#define LVCAM_RAW_H

#include <stdint.h>
#include "lvcam.h"

static inline uint8_t
lvcam_raw10_px8(const uint8_t *row, uint32_t x)
{
	return row[(x >> 2) * 5u + (x & 3u)];
}

static inline void
lvcam_raw10_to_bgra_half(const uint8_t *raw, uint32_t w, uint32_t h,
    uint32_t stride, uint32_t fmt, uint8_t *bgra)
{
	uint32_t out_w = w >> 1;
	uint32_t out_h = h >> 1;
	uint32_t y, x;

	for (y = 0; y < out_h; y++) {
		const uint8_t *r0 = raw + (size_t)(y * 2u) * stride;
		const uint8_t *r1 = r0 + stride;
		uint8_t *dst = bgra + (size_t)y * out_w * 4u;

		for (x = 0; x < out_w; x++) {
			uint32_t sx = x * 2u;
			uint8_t p00 = lvcam_raw10_px8(r0, sx);
			uint8_t p01 = lvcam_raw10_px8(r0, sx + 1u);
			uint8_t p10 = lvcam_raw10_px8(r1, sx);
			uint8_t p11 = lvcam_raw10_px8(r1, sx + 1u);
			uint8_t r, g, b;

			if (fmt == LVCAM_FMT_RAW10_BGGR) {
				/* B  G / G  R */
				b = p00;
				g = (uint8_t)(((unsigned)p01 + (unsigned)p10) >> 1);
				r = p11;
			} else {
				/* G  R / B  G (GRBG) */
				g = (uint8_t)(((unsigned)p00 + (unsigned)p11) >> 1);
				r = p01;
				b = p10;
			}
			dst[x * 4u + 0u] = b;
			dst[x * 4u + 1u] = g;
			dst[x * 4u + 2u] = r;
			dst[x * 4u + 3u] = 0xffu;
		}
	}
}

#endif /* LVCAM_RAW_H */
