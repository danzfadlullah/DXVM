#pragma once

#include <vulkan/vulkan.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Transcode BCn compressed blocks to ASTC 4x4 blocks.
 *
 * @param format The source BCn format (e.g., VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC6H_UFLOAT_BLOCK)
 * @param src_blocks Pointer to source BCn blocks
 * @param dst_blocks Pointer to destination ASTC blocks (must be pre-allocated, 16 bytes per block)
 * @param blocks_x Number of blocks in X dimension
 * @param blocks_y Number of blocks in Y dimension
 * @param src_row_stride_in_blocks Row stride of source blocks in blocks
 * @return true on success, false on failure
 */
bool dxvm_transcode_bcn_to_astc(VkFormat format,
                                const void *src_blocks,
                                void *dst_blocks,
                                uint32_t blocks_x,
                                uint32_t blocks_y,
                                uint32_t src_row_stride_in_blocks);

/* Decode one BCn block to 16 tight RGBA8 pixels (pitch 16).
 * Returns false for BC6H formats. */
bool dxvm_bcn_decode_block_rgba8(VkFormat format, const void *src_block, uint8_t *dst_rgba8);

#ifdef __cplusplus
}
#endif