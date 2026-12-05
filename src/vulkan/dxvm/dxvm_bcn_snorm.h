// Copyright (c) 2024 Mesa contributors
// SPDX-License-Identifier: MIT
#ifndef DXVM_BCN_SNORM_H
#define DXVM_BCN_SNORM_H

#include <stdint.h>

#ifndef BCDEC_STATIC
#define BCDEC_STATIC
#endif
#include "bcdec.h"

/* Map an 8-bit signed normalized value onto UNORM [0,1], rounding to nearest,
 * so that a shader reconstructing 2*u-1 sees v/127 within one UNORM step.
 * bcdec clamps -128 to -127, so v is always in [-127,127]. */
static inline uint8_t
dxvm_snorm8_to_unorm8(int v)
{
   return (uint8_t)(((v + 127) * 255 + 127) / 254);
}

/* Decode a BC4 (one channel) or BC5 (two channel) block into 4x4 RGBA8.
 * ASTC has no signed normalized formats, so signed texels are mapped onto
 * UNORM [0,1] instead of being reinterpreted as two's complement bytes. */
static inline void
dxvm_decode_bc_block(const void *src_block, uint8_t *dst_pixels,
                     int two_channel, int is_signed)
{
   bcdec__bc4_block(src_block, dst_pixels, 16, 4, is_signed);

   if (two_channel)
      bcdec__bc4_block((const char *)src_block + 8, (char *)dst_pixels + 1, 16, 4, is_signed);

   for (int i = 0; i < 4; i++) {
      for (int j = 0; j < 4; j++) {
         uint8_t *p = dst_pixels + i * 16 + j * 4;
         if (is_signed) {
            p[0] = dxvm_snorm8_to_unorm8((int8_t)p[0]);
            if (two_channel)
               p[1] = dxvm_snorm8_to_unorm8((int8_t)p[1]);
         }
         if (two_channel) {
            p[2] = 0;
         } else {
            p[1] = p[0];
            p[2] = p[0];
         }
         p[3] = 255;
      }
   }
}

#endif /* DXVM_BCN_SNORM_H */