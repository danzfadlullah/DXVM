// Copyright (c) 2026 Mesa contributors
// SPDX-License-Identifier: MIT
#ifndef DXVM_BCN_COPY_H
#define DXVM_BCN_COPY_H

#include <stdint.h>
#include <vulkan/vulkan_core.h>

/* Layout of a block-compressed buffer source region used by the BCN->ASTC
 * copy path. The source buffer holds blocks, not texels: an extent is
 * rounded up to 4x4 blocks and the staging buffer needs room for every
 * array layer and 3D depth slice. VkBufferImageCopy::bufferRowLength and
 * bufferImageHeight are specified in texels even for block-compressed
 * formats, so they are converted to blocks with (value + 3) / 4; 0 still
 * means tightly packed and falls back to blocks_x/blocks_y. */
struct dxvm_bcn_copy_layout {
   uint32_t blocks_x, blocks_y;
   uint32_t layers, depth;
   uint32_t row_stride_blocks, image_height_blocks;
   uint32_t block_size;
   uint64_t slice_pitch_bytes, staging_bytes;
};

static inline struct dxvm_bcn_copy_layout
dxvm_bcn_copy_layout(VkExtent3D extent, uint32_t layerCount,
                     uint32_t bufferRowLength, uint32_t bufferImageHeight,
                     uint32_t block_size)
{
   struct dxvm_bcn_copy_layout layout;

   layout.blocks_x = (extent.width + 3) / 4;
   layout.blocks_y = (extent.height + 3) / 4;
   layout.layers = layerCount ? layerCount : 1;
   layout.depth = extent.depth ? extent.depth : 1;
   layout.block_size = block_size;

   layout.row_stride_blocks = bufferRowLength ?
      (bufferRowLength + 3) / 4 : layout.blocks_x;
   layout.image_height_blocks = bufferImageHeight ?
      (bufferImageHeight + 3) / 4 : layout.blocks_y;

   layout.slice_pitch_bytes = (uint64_t)layout.row_stride_blocks *
      layout.image_height_blocks * block_size;
   layout.staging_bytes = (uint64_t)layout.blocks_x * layout.blocks_y *
      16 * layout.layers * layout.depth;

   return layout;
}

static inline uint64_t
dxvm_bcn_slice_offset(const struct dxvm_bcn_copy_layout *layout, uint32_t slice)
{
   return (uint64_t)slice * layout->slice_pitch_bytes;
}

#endif /* DXVM_BCN_COPY_H */
