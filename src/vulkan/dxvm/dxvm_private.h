#pragma once

/* Short release version shown in the physical-device name (DXVK HUD).
 * Keep in sync with the build tag in dxvm_instance.c on version bumps. */
#define DXVM_BRAND_VERSION "0.6.0"
#ifndef __ANDROID__
#include <errno.h>
#include <stdlib.h>
#include <string.h>
static inline const char *getprogname(void) { return program_invocation_short_name; }
#endif

#include <sys/stat.h>

#include "util/simple_mtx.h"
#include "vulkan/runtime/vk_instance.h"
#include "vulkan/runtime/vk_physical_device.h"
#include "vulkan/runtime/vk_device.h"
#include "vulkan/runtime/vk_queue.h"
#include "vulkan/runtime/vk_command_buffer.h"
#include "vulkan/runtime/vk_command_pool.h"
#include "vulkan/runtime/vk_buffer.h"
#include "vulkan/runtime/vk_image.h"
#include "vulkan/runtime/vk_log.h"
#include "vulkan/runtime/vk_render_pass.h"
#include "vulkan/runtime/vk_framebuffer.h"
#include "vulkan/util/vk_dispatch_table.h"
#include "vulkan/wsi/wsi_common.h"

#include "dxvm_objects.h"
#include "dxvm_log.h"
#include "dxvm_trampolines.h"
#include "dxvm_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Bitfield enum of additional driver features that can be used with adrenotools_open_libvulkan
 */
enum {
    ADRENOTOOLS_DRIVER_CUSTOM = 1 << 0,
    ADRENOTOOLS_DRIVER_FILE_REDIRECT = 1 << 1,
    ADRENOTOOLS_DRIVER_GPU_MAPPING_IMPORT = 1 << 2,
};

#define ADRENOTOOLS_GPU_MAPPING_SUCCEEDED_MAGIC 0xDEADBEEF

/**
 * @brief A replacement GPU memory mapping for use with ADRENOTOOLS_DRIVER_GPU_MAPPING_IMPORT
 */
struct adrenotools_gpu_mapping {
    void *host_ptr;
    uint64_t gpu_addr; //!< The GPU address of the mapping to import, if mapping import/init succeeds this will be set to ADRENOTOOLS_GPU_MAPPING_SUCCEEDED_MAGIC
    uint64_t size;
    uint64_t flags;
};
void *adrenotools_open_libvulkan(int dlopenMode, int featureFlags, const char *tmpLibDir, const char *hookLibDir, const char *customDriverDir, const char *customDriverName, const char *fileRedirectDir, void **userMappingHandle);

bool adrenotools_import_user_mem(void *handle, void *hostPtr, uint64_t size);

bool adrenotools_mem_gpu_allocate(void *handle, uint64_t *size);

bool adrenotools_mem_cpu_map(void *handle, void *hostPtr, uint64_t size);

bool adrenotools_validate_gpu_mapping(void *handle);

void adrenotools_set_turbo(bool turbo);

extern const struct vk_instance_extension_table dxvm_instance_extensions;
extern const struct vk_device_extension_table dxvm_device_extensions;
extern const struct vk_device_extension_table dxvm_filter_extensions;

static int FindGraphicsComputeQueueFamilies(struct dxvm_physical_device* physical_device) {
   uint32_t queueFamilyCount = 0;
   dxvm_physical_device_trampolines.GetPhysicalDeviceQueueFamilyProperties((VkPhysicalDevice) physical_device, &queueFamilyCount, NULL);
   VkQueueFamilyProperties queueFamilies[32];
   dxvm_physical_device_trampolines.GetPhysicalDeviceQueueFamilyProperties((VkPhysicalDevice) physical_device, &queueFamilyCount, queueFamilies);

   for (int i = 0; i < queueFamilyCount; i++) {
      if ((queueFamilies[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0 && (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
         return i;
      }
   }
   return -1; // No compute queue family found
}

static bool has_bc1_support(struct dxvm_physical_device* pdevice) {
   return pdevice->bc1_format_properties.optimalTilingFeatures != 0;
}

static bool has_bc4_support(struct dxvm_physical_device* pdevice) {
   return pdevice->bc4_format_properties.optimalTilingFeatures != 0;
}

static bool is_bc_image_format(VkFormat format) {
   switch (format) {
   case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
   case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
   case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
   case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
   case VK_FORMAT_BC2_UNORM_BLOCK:
   case VK_FORMAT_BC2_SRGB_BLOCK:
   case VK_FORMAT_BC3_UNORM_BLOCK:
   case VK_FORMAT_BC3_SRGB_BLOCK:
   case VK_FORMAT_BC4_UNORM_BLOCK:
   case VK_FORMAT_BC4_SNORM_BLOCK:
   case VK_FORMAT_BC5_UNORM_BLOCK:
   case VK_FORMAT_BC5_SNORM_BLOCK:
   case VK_FORMAT_BC6H_UFLOAT_BLOCK:
   case VK_FORMAT_BC6H_SFLOAT_BLOCK:
   case VK_FORMAT_BC7_UNORM_BLOCK:
   case VK_FORMAT_BC7_SRGB_BLOCK:
      return true;
   default:
      return false;
   }
}

static bool is_bc123_image_format(VkFormat format) {
   switch (format) {
   case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
   case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
   case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
   case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
   case VK_FORMAT_BC2_UNORM_BLOCK:
   case VK_FORMAT_BC2_SRGB_BLOCK:
   case VK_FORMAT_BC3_UNORM_BLOCK:
   case VK_FORMAT_BC3_SRGB_BLOCK:
      return true;
   default:
      return false;
   }
}

static bool is_bc4567_image_format(VkFormat format) {
   switch (format) {
   case VK_FORMAT_BC4_UNORM_BLOCK:
   case VK_FORMAT_BC4_SNORM_BLOCK:
   case VK_FORMAT_BC5_UNORM_BLOCK:
   case VK_FORMAT_BC5_SNORM_BLOCK:
   case VK_FORMAT_BC6H_UFLOAT_BLOCK:
   case VK_FORMAT_BC6H_SFLOAT_BLOCK:
   case VK_FORMAT_BC7_UNORM_BLOCK:
   case VK_FORMAT_BC7_SRGB_BLOCK:
      return true;
   default:
      return false;
   }
}


static inline uint32_t get_bc_block_size(VkFormat format) {
   if (!is_bc_image_format(format)) return 4;
    switch (format) {
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:
        case VK_FORMAT_BC4_SNORM_BLOCK:
            return 8;
        default:
            return 16;
    }
}

static VkFormat unwrap_vk_format_physical_device(struct dxvm_physical_device* pdevice, VkFormat in_format) {
    if (!pdevice) {
        WLOGE("unwrap_vk_format: null pdevice");
        return in_format;
    }
    uint32_t disabled_mask = get_disabled_bcn_masks();
    uint32_t format_id = (uint32_t) in_format - VK_FORMAT_BC1_RGB_UNORM_BLOCK;
    if ((disabled_mask & (1 << format_id)) != 0) {
        return in_format;
    }
    // Replace BCn formats with R8G8B8A8_UNORM if they are emulated
    if (is_bc123_image_format(in_format) && pdevice->needs_bc1_emulation) {
        // VK_FORMAT_BC1_RGB_UNORM_BLOCK = 131, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC1_RGB_SRGB_BLOCK = 132, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC1_RGBA_UNORM_BLOCK = 133, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC1_RGBA_SRGB_BLOCK = 134, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC2_UNORM_BLOCK = 135, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC2_SRGB_BLOCK = 136, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC3_UNORM_BLOCK = 137, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC3_SRGB_BLOCK = 138, -> VK_FORMAT_R8G8B8A8_UNORM

        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    if (is_bc4567_image_format(in_format) && pdevice->needs_bc4_emulation) {
        // VK_FORMAT_BC4_UNORM_BLOCK = 139, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC4_SNORM_BLOCK = 140, -> VK_FORMAT_R8G8B8A8_SNORM *
        // VK_FORMAT_BC5_UNORM_BLOCK = 141, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC5_SNORM_BLOCK = 142, -> VK_FORMAT_R8G8B8A8_SNORM *
        // VK_FORMAT_BC6H_UFLOAT_BLOCK = 143, -> VK_FORMAT_R16G16B16A16_SFLOAT *
        // VK_FORMAT_BC6H_SFLOAT_BLOCK = 144, -> VK_FORMAT_R16G16B16A16_SFLOAT *
        // VK_FORMAT_BC7_UNORM_BLOCK = 145, -> VK_FORMAT_R8G8B8A8_UNORM
        // VK_FORMAT_BC7_SRGB_BLOCK = 146, -> VK_FORMAT_R8G8B8A8_UNORM

        // VK_FORMAT_R16G16B16A16_SFLOAT Formats
        if (in_format == VK_FORMAT_BC6H_UFLOAT_BLOCK || in_format == VK_FORMAT_BC6H_SFLOAT_BLOCK) {
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        }
        // VK_FORMAT_R8G8B8A8_SNORM Formats
        if (in_format == VK_FORMAT_BC4_SNORM_BLOCK || in_format == VK_FORMAT_BC5_SNORM_BLOCK) {
            return VK_FORMAT_R8G8B8A8_SNORM;
        }
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    return in_format;
}

static VkFormat unwrap_vk_format(struct dxvm_device* device, VkFormat in_format) {
   if (!device) {
      WLOGE("unwrap_vk_format: null device");
      return in_format;
   }
   // Replace BCn formats with R8G8B8A8_UNORM if they are emulated
   return unwrap_vk_format_physical_device(device->physical, in_format);
}

static VkFormat get_depth_stencil_vk_format(struct dxvm_device* device, VkFormat original_format) {
    switch (device->depth_override_mode) {
    case OVERRIDE_SAFE:
        if (device->supports_d16_unorm_s8_uint &&
            (original_format == VK_FORMAT_D24_UNORM_S8_UINT ||
                original_format == VK_FORMAT_D32_SFLOAT_S8_UINT)) {
            return VK_FORMAT_D16_UNORM_S8_UINT;
        } else if (device->supports_d16_unorm && original_format == VK_FORMAT_D32_SFLOAT) {
            return VK_FORMAT_D16_UNORM;
        }
        break;
    case OVERRIDE_AGGRESSIVE:
        if (device->supports_d16_unorm &&
            (original_format == VK_FORMAT_D32_SFLOAT ||
                original_format == VK_FORMAT_D24_UNORM_S8_UINT ||
                original_format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
                original_format == VK_FORMAT_D16_UNORM_S8_UINT)) {
            return VK_FORMAT_D16_UNORM;
        }
        break;
    case OVERRIDE_DISABLED:
    case OVERRIDE_NONE:
        break;
    }

    return original_format;
}

static inline uint32_t get_bc_target_size(struct dxvm_physical_device* pdevice, VkFormat in_format) {
    VkFormat out_format = unwrap_vk_format_physical_device(pdevice, in_format);
    switch (out_format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SNORM:
        return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return 8;
    default:
        WLOGE("Unknown out_format: %d", out_format);
        return 4;
        break;
    }
}

/* BCn to ASTC format mapping and block helpers */
static inline VkFormat dxvm_bcn_to_astc_format(VkFormat format) {
    switch (format) {
    /* BC1-3 UNORM -> ASTC 4x4 UNORM */
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK:
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
    case VK_FORMAT_BC2_UNORM_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    /* BC1-3 SRGB -> ASTC 4x4 SRGB */
    case VK_FORMAT_BC1_RGB_SRGB_BLOCK:
    case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
    case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    /* BC4/BC5 UNORM -> ASTC 4x4 UNORM */
    case VK_FORMAT_BC4_UNORM_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    /* BC4/BC5 SNORM -> ASTC 4x4 UNORM ([-1,1] remapped onto [0,1]) */
    case VK_FORMAT_BC4_SNORM_BLOCK:
    case VK_FORMAT_BC5_SNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    /* BC6H UFLOAT/SFLOAT -> ASTC 4x4 SFLOAT */
    case VK_FORMAT_BC6H_UFLOAT_BLOCK:
    case VK_FORMAT_BC6H_SFLOAT_BLOCK:
        return VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK;
    /* BC7 UNORM -> ASTC 4x4 UNORM */
    case VK_FORMAT_BC7_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    /* BC7 SRGB -> ASTC 4x4 SRGB */
    case VK_FORMAT_BC7_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

/* Return the other member of an ASTC LDR format's view-compatibility class
 * (linear UNORM vs sRGB). D3D9 enables sRGB sampling with a sampler state
 * (D3DSAMP_SRGBTEXTURE) on a UNORM resource, which DXVK realises as an sRGB
 * *view* of the same image, so an emulated ASTC image must accept both view
 * formats. SFLOAT and formats without an sRGB counterpart return UNDEFINED. */
static inline VkFormat dxvm_astc_srgb_counterpart(VkFormat format) {
    switch (format) {
    case VK_FORMAT_ASTC_4x4_UNORM_BLOCK:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    case VK_FORMAT_ASTC_4x4_SRGB_BLOCK:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

/* Diag (DXVM_BCN_ASTC_DIAG): registry of image views created on BCn->ASTC
 * images, plus a descriptor-write logger used by the update/push paths. */
void dxvm_diag_track_bc_view(VkImageView view, VkFormat fmt, VkImageViewType view_type);
VkFormat dxvm_diag_lookup_bc_view(VkImageView view);
int dxvm_diag_lookup_bc_view_type(VkImageView view);
void dxvm_diag_track_ubo_slot(VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize buffer_offset);
void dxvm_track_ubo_desc(VkDescriptorSet set, uint32_t binding, int descriptor_type,
                         VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range);

/* nullDescriptor emulation for descriptor update templates (dxvm_compat.c). */
VKAPI_ATTR VkResult VKAPI_CALL
dxvm_compat_CreateDescriptorUpdateTemplate(VkDevice device,
                                           const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
                                           const VkAllocationCallbacks *pAllocator,
                                           VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate);
VKAPI_ATTR void VKAPI_CALL
dxvm_compat_DestroyDescriptorUpdateTemplate(VkDevice device,
                                            VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                            const VkAllocationCallbacks *pAllocator);
VKAPI_ATTR void VKAPI_CALL
dxvm_compat_UpdateDescriptorSetWithTemplate(VkDevice device,
                                            VkDescriptorSet descriptorSet,
                                            VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                            const void *pData);
VKAPI_ATTR void VKAPI_CALL
dxvm_compat_CmdPushDescriptorSetWithTemplate(VkCommandBuffer commandBuffer,
                                             VkDescriptorUpdateTemplate descriptorUpdateTemplate,
                                             VkPipelineLayout layout,
                                             uint32_t set,
                                             const void *pData);
VKAPI_ATTR VkResult VKAPI_CALL
dxvm_compat_CreatePipelineLayout(VkDevice device,
                                 const VkPipelineLayoutCreateInfo *pCreateInfo,
                                 const VkAllocationCallbacks *pAllocator,
                                 VkPipelineLayout *pPipelineLayout);
VKAPI_ATTR void VKAPI_CALL
dxvm_compat_DestroyPipelineLayout(VkDevice device, VkPipelineLayout layout,
                                  const VkAllocationCallbacks *pAllocator);

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_CmdBindPipeline(VkCommandBuffer commandBuffer,
                            VkPipelineBindPoint pipelineBindPoint,
                            VkPipeline pipeline);

VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer,
                                      VkPipelineBindPoint pipelineBindPoint,
                                      VkDescriptorSetLayout layout,
                                      uint32_t set,
                                      uint32_t descriptorWriteCount,
                                      const VkWriteDescriptorSet *pDescriptorWrites);
unsigned dxvm_flush_tracked_ubos(VkDevice device, VkDescriptorSet set);
void dxvm_diag_apply_ubo_sentinel(struct dxvm_device *wdev, VkCommandPool pool, struct dxvm_queue *queue);
unsigned dxvm_diag_scan_bc_desc(const VkWriteDescriptorSet *writes,
                              uint32_t descriptorWriteCount, const char *via);
unsigned dxvm_diag_rewrite_bc_storage(VkWriteDescriptorSet *writes,
                              uint32_t descriptorWriteCount);
/* Mesa 27 headers renumber VkDescriptorType (SAMPLER inserted at 0, shifting
 * the standard types by +1). Applications and the downstream driver use the
 * standard numbering (COMBINED=0, SAMPLED=1, STORAGE=2, ..., SAMPLER=6), so
 * app-provided descriptorType values must be converted into this build's
 * symbolic domain for comparisons, and wrapper-constructed values must be
 * converted back to standard numbering before being sent downstream. */
static inline int dxvm_desc_type_from_app(int app_type)
{
   if (app_type >= 0 && app_type <= 9)
      return app_type == 6 ? 0 : app_type + 1;
   return app_type;
}

static inline int dxvm_desc_type_to_app(int mesa_type)
{
   if (mesa_type >= 0 && mesa_type <= 10)
      return mesa_type == 0 ? 6 : mesa_type - 1;
   return mesa_type;
}

static inline uint32_t dxvm_bcn_astc_block_count(uint32_t width, uint32_t height) {
    /* ASTC 4x4 blocks: each block is 4x4 texels */
    return ((width + 3) / 4) * ((height + 3) / 4);
}

typedef enum {
    DXVM_BCN_PATH_FULL = 0,   /* ASTC transcode everywhere (default) */
    DXVM_BCN_PATH_HYBRID = 1, /* ASTC for 2D, RGBA8 for array/3D */
    DXVM_BCN_PATH_PURE = 2,   /* legacy RGBA8/compute decode everywhere */
} dxvm_bcn_path_mode;

/* Single selector for the two BCn emulation paths that exist.
 * DXVM_BCN_PATH=full|pure wins; legacy aliases apply when unset:
 * DXVM_BCN_LEGACY=1 -> pure, DXVM_NO_ARRAY_RGBA=1 -> full.
 * DXVM_BCN_PATH=hybrid is not selected here, so it lands on full. */
static inline dxvm_bcn_path_mode dxvm_bcn_path(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *path = getenv("DXVM_BCN_PATH");
        if (path && strcmp(path, "full") == 0)
            mode = DXVM_BCN_PATH_FULL;
        else if (path && strcmp(path, "pure") == 0)
            mode = DXVM_BCN_PATH_PURE;
        else if (CHECK_FLAG("DXVM_BCN_LEGACY"))
            mode = DXVM_BCN_PATH_PURE;
        else if (CHECK_FLAG("DXVM_NO_ARRAY_RGBA"))
            mode = DXVM_BCN_PATH_FULL;
        else
            mode = DXVM_BCN_PATH_FULL;
    }
    return (dxvm_bcn_path_mode)mode;
}

static inline bool dxvm_bcn_astc_enabled(void) {
    /* Disabled only by the pure legacy path (DXVM_BCN_LEGACY=1 or
     * DXVM_BCN_PATH=pure) */
    return dxvm_bcn_path() != DXVM_BCN_PATH_PURE;
}

typedef struct {
    uint32_t srcFormat;
    uint32_t srcRowLength;
    uint32_t srcImageHeight;
    int32_t imageOffsetX;
    int32_t imageOffsetY;
    uint32_t imageExtentX;
    uint32_t imageExtentY;
    uint32_t srcBufferSize;
    uint32_t unsupportedBitsBc;
    uint32_t watercoloredBitsBc;
    uint32_t watermarkerSize;
} PushConstantData;

typedef struct __attribute__((aligned(16))) ivec2_t_std140 {
    int32_t x;
    int32_t y;
} ivec2_t_std140;

typedef struct __attribute__((aligned(16))) int32_t_std140 {
    int32_t x;
} int32_t_std140;

// This struct will be mapped directly to the GPU buffer.
// The `alignas(16)` on the struct itself ensures it starts on a 16-byte boundary.
typedef struct __attribute__((aligned(16))) Bc7Constants {
   int32_t_std140 weight_table2[16];
   int32_t_std140 weight_table3[16];
   int32_t_std140 weight_table4[16];

   int32_t_std140 partition_table3[64];
   int32_t_std140 partition_table2[64];
   int32_t_std140 anchor_table2[64];
   ivec2_t_std140 anchor_table3[64];
} Bc7Constants;

// Macro to pack 16 2-bit values into a 32-bit integer
#define P3(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) \
    (((a) << 0) | ((b) << 2) | ((c) << 4) | ((d) << 6) | \
    ((e) << 8) | ((f) << 10) | ((g) << 12) | ((h) << 14) | \
    ((i) << 16) | ((j) << 18) | ((k) << 20) | ((l) << 22) | \
    ((m) << 24) | ((n) << 26) | ((o) << 28) | ((p) << 30))

// Macro to pack 16 1-bit values into a 32-bit integer
#define P2(a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p) \
    (((a) << 0) | ((b) << 1) | ((c) << 2) | ((d) << 3) | \
    ((e) << 4) | ((f) << 5) | ((g) << 6) | ((h) << 7) | \
    ((i) << 8) | ((j) << 9) | ((k) << 10) | ((l) << 11) | \
    ((m) << 12) | ((n) << 13) | ((o) << 14) | ((p) << 15))

#pragma GCC diagnostic ignored "-Wmissing-braces"
// --- Weight Tables ---
static const int32_t_std140 BC7_WEIGHT_TABLE2_DATA[16] = {0, 21, 43, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static const int32_t_std140 BC7_WEIGHT_TABLE3_DATA[16] = {0, 9, 18, 27, 37, 46, 55, 64, 0, 0, 0, 0, 0, 0, 0, 0};
static const int32_t_std140 BC7_WEIGHT_TABLE4_DATA[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

// --- Partition Tables ---
static const int32_t_std140 BC7_PARTITION_TABLE2_DATA[64] = {
    P2(0,0,1,1,0,0,1,1,0,0,1,1,0,0,1,1), P2(0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1),
    P2(0,1,1,1,0,1,1,1,0,1,1,1,0,1,1,1), P2(0,0,0,1,0,0,1,1,0,0,1,1,0,1,1,1),
    P2(0,0,0,0,0,0,0,1,0,0,0,1,0,0,1,1), P2(0,0,1,1,0,1,1,1,0,1,1,1,1,1,1,1),
    P2(0,0,0,1,0,0,1,1,0,1,1,1,1,1,1,1), P2(0,0,0,0,0,0,0,1,0,0,1,1,0,1,1,1),
    P2(0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,1), P2(0,0,1,1,0,1,1,1,1,1,1,1,1,1,1,1),
    P2(0,0,0,0,0,0,0,1,0,1,1,1,1,1,1,1), P2(0,0,0,0,0,0,0,0,0,0,0,1,0,1,1,1),
    P2(0,0,0,1,0,1,1,1,1,1,1,1,1,1,1,1), P2(0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1),
    P2(0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1), P2(0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1),
    P2(0,0,0,0,1,0,0,0,1,1,1,0,1,1,1,1), P2(0,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0),
    P2(0,0,0,0,0,0,0,0,1,0,0,0,1,1,1,0), P2(0,1,1,1,0,0,1,1,0,0,0,1,0,0,0,0),
    P2(0,0,1,1,0,0,0,1,0,0,0,0,0,0,0,0), P2(0,0,0,0,1,0,0,0,1,1,0,0,1,1,1,0),
    P2(0,0,0,0,0,0,0,0,1,0,0,0,1,1,0,0), P2(0,1,1,1,0,0,1,1,0,0,1,1,0,0,0,1),
    P2(0,0,1,1,0,0,0,1,0,0,0,1,0,0,0,0), P2(0,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0),
    P2(0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,0), P2(0,0,1,1,0,1,1,0,0,1,1,0,1,1,0,0),
    P2(0,0,0,1,0,1,1,1,1,1,1,0,1,0,0,0), P2(0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0),
    P2(0,1,1,1,0,0,0,1,1,0,0,0,1,1,1,0), P2(0,0,1,1,1,0,0,1,1,0,0,1,1,1,0,0),
    P2(0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1), P2(0,0,0,0,1,1,1,1,0,0,0,0,1,1,1,1),
    P2(0,1,0,1,1,0,1,0,0,1,0,1,1,0,1,0), P2(0,0,1,1,0,0,1,1,1,1,0,0,1,1,0,0),
    P2(0,0,1,1,1,1,0,0,0,0,1,1,1,1,0,0), P2(0,1,0,1,0,1,0,1,1,0,1,0,1,0,1,0),
    P2(0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1), P2(0,1,0,1,1,0,1,0,1,0,1,0,0,1,0,1),
    P2(0,1,1,1,0,0,1,1,1,1,0,0,1,1,1,0), P2(0,0,0,1,0,0,1,1,1,1,0,0,1,0,0,0),
    P2(0,0,1,1,0,0,1,0,0,1,0,0,1,1,0,0), P2(0,0,1,1,1,0,1,1,1,1,0,1,1,1,0,0),
    P2(0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0), P2(0,0,1,1,1,1,0,0,1,1,0,0,0,0,1,1),
    P2(0,1,1,0,0,1,1,0,1,0,0,1,1,0,0,1), P2(0,0,0,0,0,1,1,0,0,1,1,0,0,0,0,0),
    P2(0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,0), P2(0,0,1,0,0,1,1,1,0,0,1,0,0,0,0,0),
    P2(0,0,0,0,0,0,1,0,0,1,1,1,0,0,1,0), P2(0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,0),
    P2(0,1,1,0,1,1,0,0,1,0,0,1,0,0,1,1), P2(0,0,1,1,0,1,1,0,1,1,0,0,1,0,0,1),
    P2(0,1,1,0,0,0,1,1,1,0,0,1,1,1,0,0), P2(0,0,1,1,1,0,0,1,1,1,0,0,0,1,1,0),
    P2(0,1,1,0,1,1,0,0,1,1,0,0,1,0,0,1), P2(0,1,1,0,0,0,1,1,0,0,1,1,1,0,0,1),
    P2(0,1,1,1,1,1,1,0,1,0,0,0,0,0,0,1), P2(0,0,0,1,1,0,0,0,1,1,1,0,0,1,1,1),
    P2(0,0,0,0,1,1,1,1,0,0,1,1,0,0,1,1), P2(0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,0),
    P2(0,0,1,0,0,0,1,0,1,1,1,0,1,1,1,0), P2(0,1,0,0,0,1,0,0,0,1,1,1,0,1,1,1)
};
static const int32_t_std140 BC7_PARTITION_TABLE3_DATA[64] = {
    P3(0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2), P3(0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1),
    P3(0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1), P3(0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1),
    P3(0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2), P3(0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2),
    P3(0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1), P3(0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1),
    P3(0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2), P3(0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2),
    P3(0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2), P3(0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2),
    P3(0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2), P3(0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2),
    P3(0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2), P3(0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0),
    P3(0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2), P3(0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0),
    P3(0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2), P3(0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1),
    P3(0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2), P3(0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1),
    P3(0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2), P3(0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0),
    P3(0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0), P3(0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2),
    P3(0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0), P3(0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1),
    P3(0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2), P3(0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2),
    P3(0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1), P3(0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1),
    P3(0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2), P3(0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1),
    P3(0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2), P3(0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0),
    P3(0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0), P3(0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0),
    P3(0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0), P3(0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1),
    P3(0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1), P3(0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2),
    P3(0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1), P3(0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2),
    P3(0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1), P3(0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1),
    P3(0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1), P3(0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1),
    P3(0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2), P3(0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1),
    P3(0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2), P3(0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2),
    P3(0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2), P3(0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2),
    P3(0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2), P3(0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2),
    P3(0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2), P3(0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2),
    P3(0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2), P3(0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2),
    P3(0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1), P3(0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2),
    P3(0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2), P3(0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0)
};

// --- Anchor Tables ---
static const int32_t_std140 BC7_ANCHOR_TABLE2_DATA[64] = {
    15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,15,
    15,2,8,2,2,8,8,15,2,8,2,2,8,8,2,2,
    15,15,6,8,2,8,15,15,2,8,2,2,2,15,15,6,
    6,2,6,8,15,15,2,2,15,15,15,15,15,2,2,15
};
static const ivec2_t_std140 BC7_ANCHOR_TABLE3_DATA[64] = {
    {3,15},{3,8},{15,8},{15,3},{8,15},{3,15},{15,3},{15,8},
    {8,15},{8,15},{6,15},{6,15},{6,15},{5,15},{3,15},{3,8},
    {3,15},{3,8},{8,15},{15,3},{3,15},{3,8},{6,15},{10,8},
    {5,3},{8,15},{8,6},{6,10},{8,15},{5,15},{15,10},{15,8},
    {8,15},{15,3},{3,15},{5,10},{6,10},{10,8},{8,9},{15,10},
    {15,6},{3,15},{15,8},{5,15},{15,3},{15,6},{15,6},{15,8},
    {3,15},{15,3},{5,15},{5,15},{5,15},{8,15},{5,15},{10,15},
    {5,15},{10,15},{8,15},{13,15},{15,3},{12,15},{3,15},{3,8}
};

static void populate_bc7_decoding_constants(Bc7Constants* constants) {
    memcpy(constants->weight_table2,     BC7_WEIGHT_TABLE2_DATA,     sizeof(BC7_WEIGHT_TABLE2_DATA));
    memcpy(constants->weight_table3,     BC7_WEIGHT_TABLE3_DATA,     sizeof(BC7_WEIGHT_TABLE3_DATA));
    memcpy(constants->weight_table4,     BC7_WEIGHT_TABLE4_DATA,     sizeof(BC7_WEIGHT_TABLE4_DATA));
    memcpy(constants->partition_table2,  BC7_PARTITION_TABLE2_DATA,  sizeof(BC7_PARTITION_TABLE2_DATA));
    memcpy(constants->partition_table3,  BC7_PARTITION_TABLE3_DATA,  sizeof(BC7_PARTITION_TABLE3_DATA));
    memcpy(constants->anchor_table2,     BC7_ANCHOR_TABLE2_DATA,     sizeof(BC7_ANCHOR_TABLE2_DATA));
    memcpy(constants->anchor_table3,     BC7_ANCHOR_TABLE3_DATA,     sizeof(BC7_ANCHOR_TABLE3_DATA));
}

typedef struct __attribute__((aligned(16))) Bc6Constants {
   int32_t_std140 weight_table3[16];
   int32_t_std140 weight_table4[16];

   int32_t_std140 partition_table2[32];
   int32_t_std140 anchor_table2[32];
} Bc6Constants;


static const int32_t_std140 BC6_WEIGHT_TABLE3_DATA[16] = {0, 9, 18, 27, 37, 46, 55, 64, 0,0,0,0,0,0,0,0};
static const int32_t_std140 BC6_WEIGHT_TABLE4_DATA[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

static const int32_t_std140 BC6_PARTITION_TABLE2_DATA[32] = {
    P2(0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1),
    P2(0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1),
    P2(0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1),
    P2(0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1),

    P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1),
    P2(0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1),
    P2(0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1),

    P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1),
    P2(0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0),
    P2(0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0),
    P2(0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
    P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0),
    P2(0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0),
    P2(0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1),

    P2(0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0),
    P2(0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0),
    P2(0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0),
    P2(0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0),
    P2(0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0),
    P2(0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0),
    P2(0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0),
    P2(0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0)
};

static const int32_t_std140 BC6_ANCHOR_TABLE2_DATA[32] = {
    15, 15, 15, 15, 15, 15, 15, 15,
    15, 15, 15, 15, 15, 15, 15, 15,
    15, 2, 8, 2, 2, 8, 8, 15,
    2, 8, 2, 2, 8, 8, 2, 2
};

#pragma GCC diagnostic pop

static void populate_bc6_decoding_constants(Bc6Constants* constants) {
    memcpy(constants->weight_table3,     BC6_WEIGHT_TABLE3_DATA,     sizeof(BC6_WEIGHT_TABLE3_DATA));
    memcpy(constants->weight_table4,     BC6_WEIGHT_TABLE4_DATA,     sizeof(BC6_WEIGHT_TABLE4_DATA));
    memcpy(constants->partition_table2,  BC6_PARTITION_TABLE2_DATA,  sizeof(BC6_PARTITION_TABLE2_DATA));
    memcpy(constants->anchor_table2,     BC6_ANCHOR_TABLE2_DATA,     sizeof(BC6_ANCHOR_TABLE2_DATA));
}

void BCnDecompression(VkFormat format,
      void* mappedSrcBase,
      void* mappedDst,
      const VkBufferImageCopy* regions,
      bool is_striped);

bool is_striped(VkFormat format, void* mappedSrcBase, const VkBufferImageCopy* regions);

#define HAS_STENCIL(format) (format == VK_FORMAT_D24_UNORM_S8_UINT || \
   format == VK_FORMAT_D32_SFLOAT_S8_UINT || \
   format == VK_FORMAT_D16_UNORM_S8_UINT)

#ifdef __cplusplus
}
#endif
