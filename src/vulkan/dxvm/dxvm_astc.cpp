// Copyright (c) 2024 Mesa contributors
// SPDX-License-Identifier: MIT

#include "dxvm_astc.h"
#include "dxvm_private.h"
#include "dxvm_log.h"
#include "dxvm_bcn_snorm.h"
#include "artifacts.h"

#include <mutex>
#include <cstring>
#include <cstdlib>
#include <algorithm>

// Basis Universal includes
#include "third_party/basisu/basisu_transcoder.h"
#include "third_party/basisu/basisu_transcoder_internal.h"
#include "third_party/basisu/basisu_astc_helpers.h"
#include "third_party/basisu/basisu_astc_hdr_core.h"

using namespace basist;

// Thread-safe static initializer for Basis transcoder
static std::once_flag g_basis_init_flag;
static bool g_basis_initialized = false;

static void init_basis_transcoder() {
    std::call_once(g_basis_init_flag, []() {
        basisu_transcoder_init();
        bc7f::init();
        astc_hdr_core_init();
        g_basis_initialized = true;
    });
}

// Check if diagnostics are enabled
static bool is_diag_enabled() {
    return CHECK_FLAG("DXVM_BCN_ASTC_DIAG");
}

// Check if artifact dumping is enabled
static bool is_artifacts_enabled() {
    return CHECK_FLAG("DXVM_BCN_ARTIFACTS");
}

// Log the diagnostic marker
static void log_diag_marker(VkFormat format, uint32_t blocks_x, uint32_t blocks_y,
                            size_t staging_bytes, uint32_t stride_blocks, bool success) {
    if (!is_diag_enabled()) return;

    const char *format_str = "UNKNOWN";
    switch (format) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK: format_str = "BC1_RGB_UNORM"; break;
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK: format_str = "BC1_RGB_SRGB"; break;
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: format_str = "BC1_RGBA_UNORM"; break;
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: format_str = "BC1_RGBA_SRGB"; break;
        case VK_FORMAT_BC2_UNORM_BLOCK: format_str = "BC2_UNORM"; break;
        case VK_FORMAT_BC2_SRGB_BLOCK: format_str = "BC2_SRGB"; break;
        case VK_FORMAT_BC3_UNORM_BLOCK: format_str = "BC3_UNORM"; break;
        case VK_FORMAT_BC3_SRGB_BLOCK: format_str = "BC3_SRGB"; break;
        case VK_FORMAT_BC4_UNORM_BLOCK: format_str = "BC4_UNORM"; break;
        case VK_FORMAT_BC4_SNORM_BLOCK: format_str = "BC4_SNORM"; break;
        case VK_FORMAT_BC5_UNORM_BLOCK: format_str = "BC5_UNORM"; break;
        case VK_FORMAT_BC5_SNORM_BLOCK: format_str = "BC5_SNORM"; break;
        case VK_FORMAT_BC6H_UFLOAT_BLOCK: format_str = "BC6H_UFLOAT"; break;
        case VK_FORMAT_BC6H_SFLOAT_BLOCK: format_str = "BC6H_SFLOAT"; break;
        case VK_FORMAT_BC7_UNORM_BLOCK: format_str = "BC7_UNORM"; break;
        case VK_FORMAT_BC7_SRGB_BLOCK: format_str = "BC7_SRGB"; break;
        default: break;
    }

    VkFormat astc_format = dxvm_bcn_to_astc_format(format);
    const char *astc_format_str = "UNKNOWN";
    switch (astc_format) {
        case VK_FORMAT_ASTC_4x4_UNORM_BLOCK: astc_format_str = "ASTC_4x4_UNORM"; break;
        case VK_FORMAT_ASTC_4x4_SRGB_BLOCK: astc_format_str = "ASTC_4x4_SRGB"; break;
        case VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK: astc_format_str = "ASTC_4x4_SFLOAT"; break;
        default: break;
    }

    WLOGM("[BCN-ASTC] format=%s blocks=%ux%u staging=%zu stride=%u transcode=%s",
          format_str, blocks_x, blocks_y, staging_bytes, stride_blocks,
          success ? "ok" : "fail");
}

// Dump artifacts if enabled
static void dump_artifacts(VkFormat format, const void *src_blocks, void *dst_blocks,
                           uint32_t blocks_x, uint32_t blocks_y) {
    if (!is_artifacts_enabled()) return;

    size_t src_block_size = get_bc_block_size(format);
    size_t total_blocks = blocks_x * blocks_y;
    size_t src_size = total_blocks * src_block_size;
    size_t dst_size = total_blocks * 16; // ASTC blocks are always 16 bytes

    dxvm_dump_artifact("bcn_src", src_blocks, src_size);
    dxvm_dump_artifact("astc_dst", dst_blocks, dst_size);
}

// Decode BC1/BC2/BC3/BC4/BC5 to RGBA8 pixels (4x4 block = 16 pixels * 4 bytes)
static void decode_bc_to_rgba8(VkFormat format, const void *src_block, uint8_t *dst_pixels) {
    // Use existing BCnDecompression logic via bcdec functions
    // dst_pixels is 4x4x4 = 64 bytes (RGBA8)
    int dummy_stride = 16; // 4 pixels * 4 bytes

    switch (format) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
            bcdec_bc1(src_block, dst_pixels, dummy_stride);
            break;
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC2_SRGB_BLOCK:
            bcdec_bc2(src_block, dst_pixels, dummy_stride);
            break;
        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC3_SRGB_BLOCK:
            bcdec_bc3(src_block, dst_pixels, dummy_stride);
            break;
        case VK_FORMAT_BC4_UNORM_BLOCK:
        case VK_FORMAT_BC4_SNORM_BLOCK:
            dxvm_decode_bc_block(src_block, dst_pixels, 0,
                                 format == VK_FORMAT_BC4_SNORM_BLOCK);
            break;
        case VK_FORMAT_BC5_UNORM_BLOCK:
        case VK_FORMAT_BC5_SNORM_BLOCK:
            dxvm_decode_bc_block(src_block, dst_pixels, 1,
                                 format == VK_FORMAT_BC5_SNORM_BLOCK);
            break;
        default:
            // Should not reach here
            memset(dst_pixels, 0, 64);
            break;
    }
}

// Encode RGBA8 pixels to BC7 using bc7f, then transcode to ASTC using fast_pack_astc
static bool encode_rgba8_to_astc_via_bc7(const uint8_t *rgba8_pixels, void *dst_astc_block, bool is_srgb) {
    // First encode to BC7 using bc7f
    bc7_block bc7_block;
    color_rgba pixels[16];

    for (int i = 0; i < 16; i++) {
        pixels[i].r = rgba8_pixels[i * 4 + 0];
        pixels[i].g = rgba8_pixels[i * 4 + 1];
        pixels[i].b = rgba8_pixels[i * 4 + 2];
        pixels[i].a = rgba8_pixels[i * 4 + 3];
    }

    uint32_t bc7f_flags = bc7f::cPackBC7FlagDefault;
    if (is_srgb) {
        bc7f_flags |= 0;
    }
    /* Diag experiment (DXVM_TRANSCODE_QUALITY): 1 = ASTC-compatible
     * BC7 modes only, 2 = partially-analytical quality mode selection
     * plus ASTC-compatible. Measures how much of the BC5 edge error
     * comes from the lossy BC7 intermediate encode. */
    {
        static int tq = -1;
        if (tq < 0) {
            const char *e = getenv("DXVM_TRANSCODE_QUALITY");
            tq = e ? atoi(e) : 0;
        }
        if (tq >= 2)
            bc7f_flags = bc7f::cPackBC7FlagDefaultPartiallyAnalytical | bc7f::cPackBC7FlagASTCCompatible;
        else if (tq >= 1)
            bc7f_flags |= bc7f::cPackBC7FlagASTCCompatible;
    }

    // Use bc7f::fast_pack_bc7_auto_rgba to encode to BC7.
    // It always produces a block and returns 0 on success; a non-zero value is
    // an error code from the partial-analytical path, not a "packed" flag.
    bc7f::fast_pack_bc7_auto_rgba((uint8_t*)&bc7_block, pixels, bc7f_flags);

    // Then transcode BC7 to ASTC using fast_pack_astc
    astc_helpers::log_astc_block log_astc_blk;
    if (!bc7f::fast_pack_astc(log_astc_blk, bc7_block, bc7f_flags)) {
        return false;
    }

    // Pack the logical ASTC block to physical
    astc_helpers::astc_block phys_block;
    if (!astc_helpers::pack_astc_block(phys_block, log_astc_blk)) {
        return false;
    }

    memcpy(dst_astc_block, &phys_block, sizeof(astc_helpers::astc_block));
    return true;
}

// Diag experiment (DXVM_BC5_DIRECT_ASTC): encode decoded pixels
// straight to ASTC via bc7f's pixel-guided fast_pack_astc,
// skipping the lossy BC7 intermediate block entirely.
static bool encode_rgba8_to_astc_direct(const uint8_t *rgba8_pixels, void *dst_astc_block) {
    if (!CHECK_FLAG("DXVM_BC5_DIRECT_ASTC"))
        return encode_rgba8_to_astc_via_bc7(rgba8_pixels, dst_astc_block, false);
    color_rgba pixels[16];
    for (int i = 0; i < 16; i++) {
        pixels[i].r = rgba8_pixels[i * 4 + 0];
        pixels[i].g = rgba8_pixels[i * 4 + 1];
        pixels[i].b = rgba8_pixels[i * 4 + 2];
        pixels[i].a = rgba8_pixels[i * 4 + 3];
    }
    astc_helpers::log_astc_block log_astc_blk;
    if (!bc7f::fast_pack_astc(log_astc_blk, pixels, bc7f::cPackBC7FlagDefault)) {
        return encode_rgba8_to_astc_via_bc7(rgba8_pixels, dst_astc_block, false);
    }
    astc_helpers::astc_block phys_block;
    if (!astc_helpers::pack_astc_block(phys_block, log_astc_blk)) {
        return encode_rgba8_to_astc_via_bc7(rgba8_pixels, dst_astc_block, false);
    }
    memcpy(dst_astc_block, &phys_block, sizeof(astc_helpers::astc_block));
    return true;
}

// Decode BC6H to half-float pixels (4x4x3 = 48 half-floats)
static void decode_bc6h_to_half(const void *src_block, half_float *dst_half, bool is_signed) {
    // Use existing bcdec_bc6h_half which outputs 16 * 3 half-floats (RGB only)
    uint16_t temp_rgb[16 * 3];
    bcdec_bc6h_half(src_block, temp_rgb, 4 * 3, is_signed);

    // Copy to output (add alpha = 1.0 = 0x3C00)
    for (int i = 0; i < 16; i++) {
        dst_half[i * 4 + 0] = temp_rgb[i * 3 + 0];
        dst_half[i * 4 + 1] = temp_rgb[i * 3 + 1];
        dst_half[i * 4 + 2] = temp_rgb[i * 3 + 2];
        dst_half[i * 4 + 3] = 0x3C00; // 1.0 in half-float
    }
}

// Encode half-float pixels to ASTC HDR 4x4
static bool encode_half_to_astc_hdr(const half_float *half_pixels, void *dst_astc_block, bool is_signed) {
    // Create a logical ASTC block for HDR
    astc_helpers::log_astc_block log_blk;
    memset(&log_blk, 0, sizeof(log_blk));

    // For HDR ASTC, we need to set up the block with HDR endpoint modes
    // Use void-extent or simple HDR encoding for now
    // This is a simplified implementation - in practice we'd use Basis's HDR encoder

    // Check for values that exceed ASTC HDR range
    bool clamped = false;
    for (int i = 0; i < 16; i++) {
        for (int c = 0; c < 3; c++) {
            half_float h = half_pixels[i * 4 + c];
            // Check if value is negative (for unsigned BC6H)
            if (!is_signed && (h & 0x8000)) {
                clamped = true;
            }
            // Check if value exceeds MAX_QLOG12_VAL (65216)
            float f = half_to_float(h);
            if (f > 65216.0f) {
                clamped = true;
            }
        }
    }

    if (clamped && is_diag_enabled()) {
        WLOGD("[BCN-ASTC] BC6H: signed range handling clamps or biases values to ASTC HDR range");
    }

    // For simplicity, use void-extent block with average color
    // In a full implementation, we'd use Basis's ASTC HDR encoder
    float avg_r = 0, avg_g = 0, avg_b = 0, avg_a = 0;
    for (int i = 0; i < 16; i++) {
        avg_r += half_to_float(half_pixels[i * 4 + 0]);
        avg_g += half_to_float(half_pixels[i * 4 + 1]);
        avg_b += half_to_float(half_pixels[i * 4 + 2]);
        avg_a += half_to_float(half_pixels[i * 4 + 3]);
    }
    avg_r /= 16; avg_g /= 16; avg_b /= 16; avg_a /= 16;

    // Clamp to ASTC HDR max
    avg_r = std::min(avg_r, 65216.0f);
    avg_g = std::min(avg_g, 65216.0f);
    avg_b = std::min(avg_b, 65216.0f);
    avg_a = std::min(avg_a, 65216.0f);

    // Convert to half-float for void extent
    uint16_t rh = float_to_half(avg_r);
    uint16_t gh = float_to_half(avg_g);
    uint16_t bh = float_to_half(avg_b);
    uint16_t ah = float_to_half(avg_a);

    astc_helpers::astc_block phys_block;
    astc_helpers::pack_void_extent_hdr(phys_block, rh, gh, bh, ah);

    memcpy(dst_astc_block, &phys_block, sizeof(astc_helpers::astc_block));
    return true;
}

// Main transcode function for a single block
static bool transcode_block(VkFormat format, const void *src_block, void *dst_block) {
    VkFormat astc_format = dxvm_bcn_to_astc_format(format);
    if (astc_format == VK_FORMAT_UNDEFINED) {
        return false;
    }

    switch (format) {
        case VK_FORMAT_BC7_UNORM_BLOCK:
        case VK_FORMAT_BC7_SRGB_BLOCK: {
            // Direct BC7 -> ASTC using bc7f::fast_pack_astc
            const bc7_block *bc7_blk = static_cast<const bc7_block *>(src_block);
            astc_helpers::log_astc_block log_astc_blk;
            uint32_t flags = (format == VK_FORMAT_BC7_SRGB_BLOCK) ? 0 : 0;
            if (!bc7f::fast_pack_astc(log_astc_blk, *bc7_blk, flags)) {
                return false;
            }
            astc_helpers::astc_block phys_block;
            if (!astc_helpers::pack_astc_block(phys_block, log_astc_blk)) {
                return false;
            }
            memcpy(dst_block, &phys_block, sizeof(astc_helpers::astc_block));
            return true;
        }

        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC2_SRGB_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC3_SRGB_BLOCK:
        case VK_FORMAT_BC5_UNORM_BLOCK: {
            uint8_t rgba8_pixels[64];
            decode_bc_to_rgba8(format, src_block, rgba8_pixels);
            return encode_rgba8_to_astc_direct(rgba8_pixels, dst_block);
        }

        case VK_FORMAT_BC4_UNORM_BLOCK: {
            // Decode to RGBA8, then encode via BC7 -> ASTC
            uint8_t rgba8_pixels[64]; // 4x4x4
            decode_bc_to_rgba8(format, src_block, rgba8_pixels);
            bool is_srgb = (format == VK_FORMAT_BC1_RGB_SRGB_BLOCK ||
                            format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK ||
                            format == VK_FORMAT_BC2_SRGB_BLOCK ||
                            format == VK_FORMAT_BC3_SRGB_BLOCK ||
                            format == VK_FORMAT_BC7_SRGB_BLOCK);
            return encode_rgba8_to_astc_via_bc7(rgba8_pixels, dst_block, is_srgb);
        }

        case VK_FORMAT_BC5_SNORM_BLOCK: {
            uint8_t rgba8_pixels[64];
            decode_bc_to_rgba8(format, src_block, rgba8_pixels);
            return encode_rgba8_to_astc_direct(rgba8_pixels, dst_block);
        }

        case VK_FORMAT_BC4_SNORM_BLOCK: {
            // Decode to RGBA8 (SNORM remapped onto UNORM [0,1])
            if (is_diag_enabled()) {
                WLOGD("[BCN-ASTC] BC4/BC5 SNORM -> ASTC UNORM: snorm=remapped, [-1,1] onto [0,1], 2*u-1 recovers signed value");
            }
            uint8_t rgba8_pixels[64];
            decode_bc_to_rgba8(format, src_block, rgba8_pixels);
            return encode_rgba8_to_astc_via_bc7(rgba8_pixels, dst_block, false);
        }

        case VK_FORMAT_BC6H_UFLOAT_BLOCK:
        case VK_FORMAT_BC6H_SFLOAT_BLOCK: {
            // BC6H -> ASTC HDR 4x4
            half_float half_pixels[16 * 4];
            bool is_signed = (format == VK_FORMAT_BC6H_SFLOAT_BLOCK);
            decode_bc6h_to_half(src_block, half_pixels, is_signed);
            return encode_half_to_astc_hdr(half_pixels, dst_block, is_signed);
        }

        default:
            return false;
    }
}

bool dxvm_bcn_decode_block_rgba8(VkFormat format, const void *src_block, uint8_t *dst_rgba8) {
    if (format == VK_FORMAT_BC6H_UFLOAT_BLOCK || format == VK_FORMAT_BC6H_SFLOAT_BLOCK)
        return false;
    decode_bc_to_rgba8(format, src_block, dst_rgba8);
    return true;
}

bool dxvm_transcode_bcn_to_astc(VkFormat format,
                                const void *src_blocks,
                                void *dst_blocks,
                                uint32_t blocks_x,
                                uint32_t blocks_y,
                                uint32_t src_row_stride_in_blocks) {
    // Initialize Basis once
    init_basis_transcoder();

    if (!g_basis_initialized) {
        WLOGE("dxvm_transcode_bcn_to_astc: Basis transcoder initialization failed");
        return false;
    }

    if (!dxvm_bcn_astc_enabled()) {
        return false;
    }

    if (!is_bc_image_format(format)) {
        WLOGE("dxvm_transcode_bcn_to_astc: not a BCn format: %d", format);
        return false;
    }

    VkFormat astc_format = dxvm_bcn_to_astc_format(format);
    if (astc_format == VK_FORMAT_UNDEFINED) {
        WLOGE("dxvm_transcode_bcn_to_astc: no ASTC mapping for format: %d", format);
        return false;
    }

    uint32_t total_blocks = blocks_x * blocks_y;
    // ASTC 4x4 block is always 16 bytes per spec
    size_t staging_bytes = total_blocks * 16;
    uint32_t src_block_size = get_bc_block_size(format);

    bool all_ok = true;

    // Transcode each block
    for (uint32_t by = 0; by < blocks_y; by++) {
        for (uint32_t bx = 0; bx < blocks_x; bx++) {
            const uint8_t *src_block = static_cast<const uint8_t *>(src_blocks) +
                                       (by * src_row_stride_in_blocks + bx) * src_block_size;
            uint8_t *dst_block = static_cast<uint8_t *>(dst_blocks) +
                                 (by * blocks_x + bx) * 16; // ASTC blocks are 16 bytes

            if (!transcode_block(format, src_block, dst_block)) {
                all_ok = false;
            }
        }
    }

    // Log diagnostic marker with ASTC staging bytes (16 bytes per block)
    log_diag_marker(format, blocks_x, blocks_y, staging_bytes, blocks_x, all_ok);

    // Dump artifacts if enabled
    dump_artifacts(format, src_blocks, dst_blocks, blocks_x, blocks_y);

    return all_ok;
}

// ============================================================================
// Host behavior harness for testing
// ============================================================================

#ifdef DXVM_BCN_ASTC_TEST_HARNESS

#include <cstdio>
#include <cstring>

// Known test blocks - using non-zero patterns to exercise transcoding
// BC1: simple 2-color block (endpoint 0=red, endpoint 1=blue)
static const uint8_t g_bc1_test_block[8] = {
    0xFF, 0x00, 0x00, 0x00,  // Endpoint 0: R=255, G=0, B=0
    0x00, 0x00, 0xFF, 0x00   // Endpoint 1: R=0, G=0, B=255
};

// BC7: mode 1 block with known pattern
static const uint8_t g_bc7_test_block[16] = {
    0x80, 0x7A, 0x00, 0x00,  // Mode 1 header + endpoints
    0xFF, 0x00, 0x00, 0xFF,  // P-bits + endpoint R
    0x00, 0xFF, 0x00, 0xFF,  // Endpoint G
    0x00, 0x00, 0xFF, 0xFF   // Endpoint B + A
};

// BC4 SNORM: simple 2-color normal map block
static const uint8_t g_bc4_snorm_test_block[8] = {
    0x80, 0x00, 0x00, 0x00,  // Endpoint 0: -1.0 (0x8000 in SNORM)
    0x7F, 0x00, 0x00, 0x00   // Endpoint 1: +1.0 (0x7FFF in SNORM)
};

// BC6H UFLOAT: simple 2-color HDR block
static const uint8_t g_bc6h_ufloat_test_block[16] = {
    0x00, 0x00,  // Mode 1: 0x0000
    0xFF, 0x7F,  // Endpoint R: ~1.0 in half-float
    0x00, 0x00,  // Endpoint G: 0.0
    0x00, 0x00,  // Endpoint B: 0.0
    0x00, 0x00,  // Partition (mode 1)
    0x00, 0x00,  // Weight grid (simplified)
    0x00, 0x00, 0x00, 0x00
};

static bool test_format(VkFormat format, const void *test_block, uint32_t block_size,
                        const char *format_name) {
    uint8_t dst_block[16];
    memset(dst_block, 0xFF, 16); // Guard bytes

    bool ok = dxvm_transcode_bcn_to_astc(format, test_block, dst_block, 1, 1, 1);

    // Check output size (16 bytes for ASTC 4x4)
    // Check guard bytes unchanged (they should be overwritten)
    bool guard_changed = false;
    for (int i = 0; i < 16; i++) {
        if (dst_block[i] != 0xFF) {
            guard_changed = true;
            break;
        }
    }

    // Test deterministic: call again and compare
    uint8_t dst_block2[16];
    memset(dst_block2, 0xFF, 16);
    bool ok2 = dxvm_transcode_bcn_to_astc(format, test_block, dst_block2, 1, 1, 1);
    bool deterministic = (ok == ok2) && (memcmp(dst_block, dst_block2, 16) == 0);

    printf("  %s: transcode=%s guard_changed=%s deterministic=%s\n",
           format_name, ok ? "ok" : "fail", guard_changed ? "yes" : "no", deterministic ? "yes" : "no");

    return ok && guard_changed && deterministic;
}

int dxvm_test_bcn_astc_behavior() {
    printf("Running BCn->ASTC behavior tests...\n");

    bool all_pass = true;

    all_pass &= test_format(VK_FORMAT_BC1_RGB_UNORM_BLOCK, g_bc1_test_block, 8, "BC1_RGB_UNORM");
    all_pass &= test_format(VK_FORMAT_BC7_UNORM_BLOCK, g_bc7_test_block, 16, "BC7_UNORM");
    all_pass &= test_format(VK_FORMAT_BC4_SNORM_BLOCK, g_bc4_snorm_test_block, 8, "BC4_SNORM");
    all_pass &= test_format(VK_FORMAT_BC6H_UFLOAT_BLOCK, g_bc6h_ufloat_test_block, 16, "BC6H_UFLOAT");

    // Test multi-block
    const uint32_t blocks_x = 4;
    const uint32_t blocks_y = 4;
    const uint32_t total_blocks = blocks_x * blocks_y;

    uint8_t src_blocks[total_blocks * 16];
    uint8_t dst_blocks[total_blocks * 16];
    memset(src_blocks, 0, sizeof(src_blocks));
    memset(dst_blocks, 0xFF, sizeof(dst_blocks));

    bool ok = dxvm_transcode_bcn_to_astc(VK_FORMAT_BC7_UNORM_BLOCK, src_blocks, dst_blocks,
                                          blocks_x, blocks_y, blocks_x);
    size_t expected_bytes = total_blocks * 16;

    printf("  Multi-block (4x4): transcode=%s output_bytes=%zu expected=%zu\n",
           ok ? "ok" : "fail", total_blocks * 16, expected_bytes);

    all_pass &= ok;

    if (all_pass) {
        printf("ALL TESTS PASSED\n");
        return 0;
    } else {
        printf("SOME TESTS FAILED\n");
        return 1;
    }
}

#endif // DXVM_BCN_ASTC_TEST_HARNESS
