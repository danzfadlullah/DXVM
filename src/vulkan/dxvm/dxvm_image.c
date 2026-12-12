#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "vk_unwrappers.h"
#include "vk_alloc.h"
#include "vk_common_entrypoints.h"
#include "vk_dispatch_table.h"
#include "vk_extensions.h"
#include "vk_util.h"
#include "vk_internal_exts.h"
#include "dxvm_trampolines.h"
#include "dxvm_checks.h"
#include <string.h>

#if DETECT_OS_LINUX || DETECT_OS_BSD
#include <drm-uapi/drm_fourcc.h>
#endif

/* Diag (DXVM_BCN_ASTC_DIAG) registry of views on BCn->ASTC images so
 * descriptor writes binding them can be recognised downstream. */
static VkImageView diag_bc_views[128];
static VkFormat diag_bc_view_fmts[128];
static unsigned diag_bc_view_count;
static VkImageViewType diag_bc_view_types[128];

void dxvm_diag_track_bc_view(VkImageView view, VkFormat fmt, VkImageViewType view_type)
{
   for (unsigned i = 0; i < diag_bc_view_count; i++) {
      if (diag_bc_views[i] == view) {
         diag_bc_view_fmts[i] = fmt;
         diag_bc_view_types[i] = view_type;
         return;
      }
   }
   if (diag_bc_view_count < 128) {
      diag_bc_views[diag_bc_view_count] = view;
      diag_bc_view_fmts[diag_bc_view_count] = fmt;
      diag_bc_view_types[diag_bc_view_count] = view_type;
      diag_bc_view_count++;
   }
}

static VkFormat dxvm_diag_bc_view_format(VkImageView view)
{
   for (unsigned i = 0; i < diag_bc_view_count; i++)
      if (diag_bc_views[i] == view)
         return diag_bc_view_fmts[i];
   return VK_FORMAT_UNDEFINED;
}

VkFormat dxvm_diag_lookup_bc_view(VkImageView view)
{
   return dxvm_diag_bc_view_format(view);
}

int dxvm_diag_lookup_bc_view_type(VkImageView view)
{
   for (unsigned i = 0; i < diag_bc_view_count; i++)
      if (diag_bc_views[i] == view)
         return (int)diag_bc_view_types[i];
   return -1;
}

unsigned dxvm_diag_scan_bc_desc(const VkWriteDescriptorSet *writes,
                              uint32_t descriptorWriteCount, const char *via)
{
   if (!CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
      return 0;
   static unsigned desc_count = 0;
   unsigned storage_count = 0;
   for (uint32_t i = 0; i < descriptorWriteCount; i++) {
      const VkWriteDescriptorSet *w = &writes[i];
      if (!w->pImageInfo)
         continue;
      for (uint32_t j = 0; j < w->descriptorCount; j++) {
         VkFormat fmt = dxvm_diag_bc_view_format(w->pImageInfo[j].imageView);
         if (fmt != VK_FORMAT_UNDEFINED) {
            if (w->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
               storage_count++;
            if (desc_count++ < 100) {
               WLOGM("[BCN-DESC] via=%s set=%p binding=%u+%u type=%d view=%p fmt=%d layout=%d sampler=%p",
                     via, (void*)w->dstSet, w->dstBinding, w->dstArrayElement + j,
                     (int)w->descriptorType, (void*)w->pImageInfo[j].imageView,
                     (int)fmt, (int)w->pImageInfo[j].imageLayout,
                     (void*)w->pImageInfo[j].sampler);
            }
         }
      }
   }
   return storage_count;
}

/* Experiment (operates on caller-owned copies): force GENERAL layout for
 * BCn storage-image writes. DXVK binds BCn SRVs as storage images with
 * SHADER_READ_ONLY layout; Mali ASTC storage reads return flat colors in
 * that layout. */
unsigned dxvm_diag_rewrite_bc_storage(VkWriteDescriptorSet *writes,
                              uint32_t descriptorWriteCount)
{
   unsigned rewritten = 0;
   for (uint32_t i = 0; i < descriptorWriteCount; i++) {
      VkWriteDescriptorSet *w = &writes[i];
      if (!w->pImageInfo || w->descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
         continue;
      VkDescriptorImageInfo *infos = (VkDescriptorImageInfo *)w->pImageInfo;
      for (uint32_t j = 0; j < w->descriptorCount; j++) {
         if (dxvm_diag_bc_view_format(infos[j].imageView) != VK_FORMAT_UNDEFINED) {
            infos[j].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            rewritten++;
         }
      }
   }
   if (rewritten)
      WLOGM("[BCN-DESC] rewrote %u BCn storage writes to GENERAL layout", rewritten);
   return rewritten;
}

DXVM_CreateImage(VkDevice _device,
                    const VkImageCreateInfo* pCreateInfo,
                    const VkAllocationCallbacks* pAllocator,
                    VkImage* pImage)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   bool emulate_bcn = (is_bc123_image_format(pCreateInfo->format) && device->physical->needs_bc1_emulation) ||
                     (is_bc4567_image_format(pCreateInfo->format) && device->physical->needs_bc4_emulation);
   uint32_t disabled_mask = get_disabled_bcn_masks();
   uint32_t format_id = (uint32_t) pCreateInfo->format - VK_FORMAT_BC1_RGB_UNORM_BLOCK;
   if ((disabled_mask & (1 << format_id)) != 0) {
      emulate_bcn = false;
   }

   struct temporary_objects temp;
   list_inithead(&temp.objects);

   VkImageCreateInfo *create_info = TEMP_OBJECT(device, &temp, VkImageCreateInfo, pCreateInfo);

   /* Mesa WSI appends VkImageUsageFlags2CreateInfoKHR (Vulkan 1.4) to swapchain
    * images.  The underlying Mali ICD predates that struct and rejects the
    * whole create call with VK_ERROR_FORMAT_NOT_SUPPORTED.  Fold any 64-bit
    * usage into the legacy field and drop the struct before forwarding. */
   if (pCreateInfo->pNext != NULL) {
      VkBaseInStructure *head = NULL, *tail = NULL;
      const VkBaseInStructure *item =
         (const VkBaseInStructure *)pCreateInfo->pNext;

      while (item != NULL) {
         const VkBaseInStructure *next =
            (const VkBaseInStructure *)item->pNext;

         if (item->sType == VK_STRUCTURE_TYPE_IMAGE_USAGE_FLAGS_2_CREATE_INFO_KHR) {
            const VkImageUsageFlags2CreateInfoKHR *usage2 =
               (const VkImageUsageFlags2CreateInfoKHR *)item;
            create_info->usage = (VkImageUsageFlags)usage2->usage;
            WLOGD("Dropping IMAGE_USAGE_FLAGS_2_CREATE_INFO_KHR from CreateImage pNext");
            item = next;
            continue;
         }

         size_t item_size;
         if (item->sType == VK_STRUCTURE_TYPE_WSI_IMAGE_CREATE_INFO_MESA)
            item_size = sizeof(struct wsi_image_create_info);
         else
            item_size = vk_structure_type_size(item->sType);
         if (item_size != 0) {
            VkBaseInStructure *copy =
               TEMP_ALLOC(device, &temp, VkBaseInStructure, item_size);
            if (copy != NULL) {
               memcpy(copy, item, item_size);
               /* Drop the original pNext pointer; otherwise the last copied
                * node still points at the struct we just filtered out. */
               copy->pNext = NULL;
               if (head == NULL)
                  head = copy;
               else
                  tail->pNext = copy;
               tail = copy;
            }
         }
         item = next;
      }
      create_info->pNext = head;
   }

   bool is_depth_stencil_reduced = false;
   VkFormat original_format = pCreateInfo->format;
   VkFormat new_format = pCreateInfo->format;
   /* Backing store for a rewritten VkImageFormatListCreateInfo.  The
    * application owns the VkFormat array it passes in; DXVK points it at
    * its per-texture D3D9_VK_FORMAT_MAPPING, whose Formats[0] aliases
    * FormatColor, so rewriting the array in place corrupts application
    * state.  This stays alive until after CreateImage() below. */
   VkFormat view_format = VK_FORMAT_UNDEFINED;
   /* ASTC view-format list holds the linear ASTC format plus its sRGB
    * counterpart so the D3D9 sRGB-view path stays valid. Function scope: the
    * array must outlive this block because CreateImage() runs below. */
   VkFormat astc_view_formats[2];
   uint32_t astc_view_format_count = 0;
   VkResult result;

   if (device->depth_override_mode != OVERRIDE_NONE &&
       (create_info->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {

      if (device->depth_override_mode == OVERRIDE_DISABLED) {
         WLOGE("Depth override: Blocking creation of depth image.");
         free_temp_objects(&temp);
         return VK_ERROR_FORMAT_NOT_SUPPORTED;
      }
      new_format = get_depth_stencil_vk_format(device, original_format);
      if (new_format != original_format) {
         WLOGD("Depth override: Changing image format from %d to %d", original_format, new_format);
         create_info->format = new_format;
         is_depth_stencil_reduced = true;
      }
   } else if (emulate_bcn && dxvm_bcn_astc_enabled()) {
      /* BCn -> ASTC emulation path */
      new_format = dxvm_bcn_to_astc_format(original_format);
      if (new_format == VK_FORMAT_UNDEFINED) {
         /* Fallback to legacy path if no ASTC mapping */
         new_format = unwrap_vk_format(device, original_format);
         WLOGD("BCn->ASTC: No ASTC mapping for format %d, falling back to legacy", original_format);
      } else {
         WLOGD("BCn->ASTC: Changing image (%dx%d) format from BCn: %d to ASTC: %d",
            pCreateInfo->extent.width, pCreateInfo->extent.height, original_format, new_format);
      }
      /* Diag25/26: arrayed/3D BC images are created exactly like
       * ASTC replacements (same usage/flags treatment) but with an
       * RGBA8 format, isolating image creation from the legacy
       * branch's usage/mutable additions. */
      const bool array_rgba_diag = ((dxvm_bcn_path() == DXVM_BCN_PATH_HYBRID) && (pCreateInfo->arrayLayers > 1 || pCreateInfo->imageType == VK_IMAGE_TYPE_3D) && original_format != VK_FORMAT_BC6H_UFLOAT_BLOCK && original_format != VK_FORMAT_BC6H_SFLOAT_BLOCK);
      if (array_rgba_diag) {
         const bool orig_is_srgb =
            original_format == VK_FORMAT_BC1_RGB_SRGB_BLOCK ||
            original_format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK ||
            original_format == VK_FORMAT_BC2_SRGB_BLOCK ||
            original_format == VK_FORMAT_BC3_SRGB_BLOCK ||
            original_format == VK_FORMAT_BC7_SRGB_BLOCK;
         new_format = orig_is_srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
      }
      create_info->format = new_format;
      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
         WLOGM("[BCN-IMG] fmt=%d->%d type=%d extent=%ux%ux%u mips=%u arrays=%u tiling=%d usage=0x%x flags=0x%x samples=%d",
               (int)original_format, (int)new_format, (int)create_info->imageType,
               create_info->extent.width, create_info->extent.height, create_info->extent.depth,
               create_info->mipLevels, create_info->arrayLayers, (int)create_info->tiling,
               create_info->usage, create_info->flags, (int)create_info->samples);
      }
      /* ASTC emulated images support transfer + sampled.  Keep TRANSFER_SRC:
       * callers may still copy from the image (e.g. mip generation). */
      if (!array_rgba_diag) {
      create_info->usage = (create_info->usage & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                                  VK_IMAGE_USAGE_SAMPLED_BIT))
                         | VK_IMAGE_USAGE_TRANSFER_DST_BIT
                         | VK_IMAGE_USAGE_SAMPLED_BIT;
      create_info->flags &= 0xffffff7f;
      }
      /* Diag experiment (DXVM_BCN_ARRAYIMG_DIAG): create arrayed
       * ASTC replacements without mutable-format/view-format list.
       * Plain RGBA arrays sample correctly through the same stack
       * while BC array views (mutable ASTC replacements) read zero
       * in every view/shader form; if the mutable-format creation
       * is what the blob mishandles for arrayed ASTC images, this
       * path samples. UNORM-only views are unaffected. */
      const bool arrayimg_diag = CHECK_FLAG("DXVM_BCN_ARRAYIMG_DIAG") && create_info->arrayLayers > 1;
      if (array_rgba_diag) {
         /* Diag32: keep DXVK creation flags verbatim (incl. the
          * mutable bit it set itself); clearing it (diag26/31)
          * still sampled black. */
         if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
            WLOGM("[BCN-ARRAYIMG] arrays=%u mutable format preserved for RGBA replacement", create_info->arrayLayers);
      } else if (arrayimg_diag) {
         create_info->flags &= ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
         if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
            WLOGM("[BCN-ARRAYIMG] arrays=%u mutable format cleared for ASTC replacement", create_info->arrayLayers);
      } else {
         create_info->flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
      }
      view_format = new_format;

      /* Advertise both the linear and sRGB ASTC view formats. The image stays
       * UNORM; an sRGB view of it then performs the sRGB decode D3D9 expects
       * for D3DSAMP_SRGBTEXTURE, instead of being pinned back to linear. */
      astc_view_formats[0] = new_format;
      astc_view_format_count = 1;
      {
         VkFormat astc_alt = dxvm_astc_srgb_counterpart(new_format);
         if (astc_alt != VK_FORMAT_UNDEFINED && astc_alt != new_format)
            astc_view_formats[astc_view_format_count++] = astc_alt;
      }

      vk_foreach_struct_const(_stype, pnext, create_info->pNext) {
         switch ((int32_t)((const VkBaseInStructure *) pnext)->sType) {
         case VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO:
            {
               VkImageFormatListCreateInfo *ext = (VkImageFormatListCreateInfo *) pnext;
               if (ext->pViewFormats && ext->viewFormatCount != 0) {
                  if (arrayimg_diag && !array_rgba_diag) {
                     ext->viewFormatCount = 0;
                     ext->pViewFormats = NULL;
                  } else {
                  ext->viewFormatCount = astc_view_format_count;
                  ext->pViewFormats = astc_view_formats;
                  }
               }
            }
            break;
         default:
            break;
         }
      }
   } else if (emulate_bcn) {
      /* Legacy BCn emulation path (DXVM_BCN_LEGACY=1) */
      create_info->format = (new_format = unwrap_vk_format(device, original_format)); // Done within the next layer
      WLOGD("Emulate BCn (legacy): Changing image (%dx%d) format from bcn texture: %d to %d",
         pCreateInfo->extent.width, pCreateInfo->extent.height, original_format, new_format);
      create_info->usage |=  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
      create_info->flags &= 0xffffff7f;
      create_info->flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
      view_format = new_format;

      vk_foreach_struct_const(_stype, pnext, create_info->pNext) {
         switch ((int32_t)((const VkBaseInStructure *) pnext)->sType) {
         case VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO:
            {
               VkImageFormatListCreateInfo *ext = (VkImageFormatListCreateInfo *) pnext;
               if (ext->pViewFormats && ext->viewFormatCount != 0) {
                  if (new_format == VK_FORMAT_R8G8B8A8_UNORM) {
                     astc_view_formats[0] = VK_FORMAT_R8G8B8A8_UNORM;
                     astc_view_formats[1] = VK_FORMAT_R8G8B8A8_SRGB;
                     astc_view_format_count = 2;
                     ext->viewFormatCount = astc_view_format_count;
                     ext->pViewFormats = astc_view_formats;
                  } else {
                     ext->viewFormatCount = 1;
                     ext->pViewFormats = &view_format;
                  }
               }
            }
            break;
         default:
            break;
         }
      }
   }

   result = CHECK(CreateImage(_device, create_info, pAllocator, pImage));
   if (result != VK_SUCCESS) {
      WLOGE("CreateImage failed: result=%d original_format=%d format=%d tiling=%d usage=0x%x flags=0x%x type=%d arrays=%u extent=%ux%ux%u",
            result, original_format, create_info->format, create_info->tiling,
            create_info->usage, create_info->flags, (int)create_info->imageType,
            create_info->arrayLayers,
            create_info->extent.width, create_info->extent.height, create_info->extent.depth);
      const VkBaseInStructure *pnext = (const VkBaseInStructure *)create_info->pNext;
      while (pnext != NULL) {
         WLOGE("  pNext sType=%d", (int)pnext->sType);
         pnext = pnext->pNext;
      }
      if (is_depth_stencil_reduced) {
         WLOGE("CreateImage failed with modified depth format (%d -> %d), try unsetting DXVM_REDUCE_DEPTH_FORMAT", original_format, new_format);
      }
      free_temp_objects(&temp);
      return result;
   }

   struct dxvm_image *wimg = dxvm_image_create(device, create_info, *pImage);
   if (!wimg) {
      free_temp_objects(&temp);
      return vk_error(&device->vk, VK_ERROR_OUT_OF_HOST_MEMORY);
   }

   // Track data about this image
   wimg->original_format = original_format;
   wimg->format = new_format;
   wimg->is_bcn_emulated = emulate_bcn;
   wimg->is_bcn_array_rgba = emulate_bcn && ((dxvm_bcn_path() == DXVM_BCN_PATH_HYBRID) && (pCreateInfo->arrayLayers > 1 || pCreateInfo->imageType == VK_IMAGE_TYPE_3D) && original_format != VK_FORMAT_BC6H_UFLOAT_BLOCK && original_format != VK_FORMAT_BC6H_SFLOAT_BLOCK);
   wimg->is_bcn_astc = emulate_bcn && dxvm_bcn_astc_enabled() && !wimg->is_bcn_array_rgba;
   if (wimg->is_bcn_array_rgba)
      WLOGM("[BCN-ARRAYRGBA] routed image fmt_out=%d arrays=%u type=%d", (int)new_format, pCreateInfo->arrayLayers, (int)pCreateInfo->imageType);

   /* Diag experiment (DXVM_BCN_ARRAY_SPLIT_DIAG): also create one
    * plain 2D replacement image per array layer. Per-layer SRV
    * views are then served from those images (creation identical
    * to the array replacement), which sampling handles like the
    * proven 2D path; full-array views keep using the array image. */
   if (wimg->is_bcn_array_rgba && CHECK_FLAG("DXVM_BCN_ARRAY_SPLIT_DIAG") &&
       pCreateInfo->imageType == VK_IMAGE_TYPE_2D && pCreateInfo->arrayLayers > 1 &&
       pCreateInfo->arrayLayers <= 16) {
      VkImageCreateInfo linfo = *create_info;
      linfo.arrayLayers = 1;
      linfo.extent.depth = 1;
      linfo.pNext = NULL;
      linfo.flags &= ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
      for (uint32_t li = 0; li < pCreateInfo->arrayLayers; li++) {
         VkImage limg = VK_NULL_HANDLE;
         VkResult lr = CHECK(CreateImage(_device, &linfo, NULL, &limg));
         if (lr != VK_SUCCESS || !limg) {
            WLOGE("[BCN-SPLIT] layer image %u creation failed: %d", li, (int)lr);
            break;
         }
         VkMemoryRequirements mreq;
         CHECKV(GetImageMemoryRequirements(_device, limg, &mreq));
         uint32_t mt = UINT32_MAX;
         for (uint32_t mi = 0; mi < device->physical->memory_properties.memoryTypeCount; mi++) {
            if ((mreq.memoryTypeBits & (1u << mi)) &&
                (device->physical->memory_properties.memoryTypes[mi].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
               mt = mi;
               break;
            }
         }
         if (mt == UINT32_MAX && mreq.memoryTypeBits)
            mt = (uint32_t)__builtin_ctz(mreq.memoryTypeBits);
         VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mreq.size, .memoryTypeIndex = mt };
         VkDeviceMemory lmem = VK_NULL_HANDLE;
         lr = CHECK(AllocateMemory(_device, &mai, NULL, &lmem));
         if (lr == VK_SUCCESS && lmem != VK_NULL_HANDLE)
            lr = CHECK(BindImageMemory(_device, limg, lmem, 0));
         if (lr != VK_SUCCESS) {
            WLOGE("[BCN-SPLIT] layer image %u memory binding failed: %d", li, (int)lr);
            if (lmem != VK_NULL_HANDLE) CHECKV(FreeMemory(_device, lmem, NULL));
            CHECKV(DestroyImage(_device, limg, NULL));
            break;
         }
         wimg->layer_images[wimg->layer_image_count] = limg;
         wimg->layer_memories[wimg->layer_image_count] = lmem;
         wimg->layer_image_count++;
      }
      if (wimg->layer_image_count > 0)
         WLOGM("[BCN-SPLIT] created %u per-layer images for array texture", wimg->layer_image_count);
   }
   wimg->is_depth_stencil_reduced = is_depth_stencil_reduced;

   free_temp_objects(&temp);
   return result;
}

DXVM_DestroyImage(VkDevice _device,
                     VkImage _image,
                     const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   CHECKV(DestroyImage(_device, _image, pAllocator));

   struct dxvm_image* wimg = get_dxvm_image(device, _image);
   if (!wimg) {
      WLOGD("Could not get wrapper image for %p", _image);
      return;
   }

   for (uint32_t li = 0; li < wimg->layer_image_count; li++) {
      if (wimg->layer_memories[li] != VK_NULL_HANDLE)
         CHECKV(FreeMemory(_device, wimg->layer_memories[li], NULL));
      if (wimg->layer_images[li] != VK_NULL_HANDLE)
         CHECKV(DestroyImage(_device, wimg->layer_images[li], NULL));
   }
   dxvm_image_destroy(device, wimg);
}

DXVM_CreateImageView(
    VkDevice device,
    const VkImageViewCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkImageView* pView)
{
    VK_FROM_HANDLE(dxvm_device, base, device);
    VkImageViewCreateInfo ci = *pCreateInfo;
    struct dxvm_image* wimg = get_dxvm_image(base, pCreateInfo->image);
    if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") &&
        (is_bc123_image_format(ci.format) || is_bc4567_image_format(ci.format))) {
        WLOGM("[BCN-VIEW] found=%d is_astc=%d emu=%d fmt_in=%d img_fmt=%d orig=%d view=%d img=%p",
              wimg ? 1 : 0,
              (wimg && wimg->is_bcn_astc) ? 1 : 0,
              (wimg && wimg->is_bcn_emulated) ? 1 : 0,
              (int)ci.format,
              wimg ? (int)wimg->format : -1,
              wimg ? (int)wimg->original_format : -1, (int)ci.viewType, (void*)pCreateInfo->image);
    }
    if (wimg) {
        if ((wimg->is_bcn_emulated || wimg->is_depth_stencil_reduced) && (wimg->format != wimg->original_format)) {
            /* Translate the requested BCn view format instead of pinning it to
             * the image format: an sRGB BCn view must become the sRGB ASTC
             * format so D3D9's D3DSAMP_SRGBTEXTURE decode is preserved. Legacy
             * (non-ASTC) and depth-stencil paths keep the image format. */
            VkFormat mapped = wimg->is_bcn_astc ?
               dxvm_bcn_to_astc_format(ci.format) : VK_FORMAT_UNDEFINED;
            VkFormat target = (mapped != VK_FORMAT_UNDEFINED) ? mapped : wimg->format;
            /* Pure-path images are RGBA8_UNORM; sRGB BC views must land
             * on the sRGB RGBA8 format or the decode is silently lost. */
            if (!wimg->is_bcn_astc && !wimg->is_bcn_array_rgba &&
                wimg->format == VK_FORMAT_R8G8B8A8_UNORM &&
                (ci.format == VK_FORMAT_BC1_RGB_SRGB_BLOCK ||
                 ci.format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK ||
                 ci.format == VK_FORMAT_BC2_SRGB_BLOCK ||
                 ci.format == VK_FORMAT_BC3_SRGB_BLOCK ||
                 ci.format == VK_FORMAT_BC7_SRGB_BLOCK))
               target = VK_FORMAT_R8G8B8A8_SRGB;
            WLOGD("Patching ImageView format for tracked image from %d to %d (original img format: %d)", ci.format, target, wimg->original_format);
            if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && wimg->is_bcn_astc) {
                WLOGM("[BCN-VIEW2] img=%p fmt_out=%d view=%d aspect=%u mip=%u+%u layer=%u+%u comp=%d,%d,%d,%d",
                      (void*)ci.image, (int)target, (int)ci.viewType, ci.subresourceRange.aspectMask,
                      ci.subresourceRange.baseMipLevel, ci.subresourceRange.levelCount,
                      ci.subresourceRange.baseArrayLayer, ci.subresourceRange.layerCount,
                      (int)ci.components.r, (int)ci.components.g, (int)ci.components.b, (int)ci.components.a);
            }
            ci.format = target;
            if (wimg->is_bcn_array_rgba && wimg->layer_image_count > 0 &&
                ci.viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY &&
                ci.subresourceRange.layerCount == 1 &&
                ci.subresourceRange.baseArrayLayer < wimg->layer_image_count) {
               VkImageViewCreateInfo lci = ci;
               lci.image = wimg->layer_images[ci.subresourceRange.baseArrayLayer];
               lci.viewType = VK_IMAGE_VIEW_TYPE_2D;
               lci.subresourceRange.baseArrayLayer = 0;
               lci.subresourceRange.layerCount = 1;
               VkResult vr = CHECK(CreateImageView(device, &lci, pAllocator, pView));
               if (vr == VK_SUCCESS) {
                  WLOGM("[BCN-SPLIT] layer=%u -> per-layer 2D image view", ci.subresourceRange.baseArrayLayer);
                  if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
                     dxvm_diag_track_bc_view(*pView, lci.format, lci.viewType);
                  return vr;
               }
               WLOGE("[BCN-SPLIT] per-layer view creation failed: %d (falling through)", (int)vr);
            }
            /* Diag experiment: present single-layer array views as
             * plain 2D views (paired with the Arrayed shader patch). */
            if (CHECK_FLAG("DXVM_BCN_DIMPS_DIAG") && wimg->is_bcn_astc &&
                ci.viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY &&
                ci.subresourceRange.layerCount == 1) {
               ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
               WLOGM("[BCN-VIEW2D] img=%p layer=%u -> 2D view", (void*)ci.image,
                     ci.subresourceRange.baseArrayLayer);
            }
            /* Diag experiment (DXVM_BCN_ARRAY2D_DIAG): present
             * single-layer array views of RGBA-routed BC images as
             * plain 2D views. The generic BC runner samples with a
             * non-arrayed Texture2D shader through per-layer SRVs;
             * on the ASTC path that combination was black in every
             * form. With an RGBA8 replacement image it is the last
             * untested cell of the view/shader/format matrix. */
            if (CHECK_FLAG("DXVM_BCN_ARRAY2D_DIAG") && wimg->is_bcn_array_rgba &&
                ci.viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY &&
                ci.subresourceRange.layerCount == 1) {
               ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
               WLOGM("[BCN-ARRAY2D] img=%p layer=%u -> 2D view (RGBA array)", (void*)ci.image,
                     ci.subresourceRange.baseArrayLayer);
            }
            /* Diag experiment (DXVM_BCN_ARRAYVIEW_DIAG): present every
             * subset array view as a full-array view. Mali sampled reads
             * through per-layer views return zero even though per-layer
             * transcode data is proven present; the replacement image
             * carries the app's full arrayLayers, so widening base/layer
             * count here is construction-safe as a probe. */
            if (CHECK_FLAG("DXVM_BCN_ARRAYVIEW_DIAG") && wimg->is_bcn_astc &&
                ci.viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY &&
                ci.subresourceRange.layerCount != VK_REMAINING_ARRAY_LAYERS) {
               ci.subresourceRange.baseArrayLayer = 0;
               ci.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
               WLOGM("[BCN-ARRAYVIEW] img=%p -> full-array view", (void*)ci.image);
            }
            // VUID-VkImageViewCreateInfo-subresourceRange-09594
            if (!HAS_STENCIL(wimg->format) && (ci.subresourceRange.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                ci.subresourceRange.aspectMask &= ~VK_IMAGE_ASPECT_STENCIL_BIT;
            }
        }
    }
    VkResult result = CHECK(CreateImageView(device, &ci, pAllocator, pView));
    if (result != VK_SUCCESS)
        WLOGE("[BCN-VIEWFAIL] result=%d view=%d fmt_in=%d fmt_out=%d mip=%u+%u layer=%u+%u img=%p",
              (int)result, (int)ci.viewType, (int)pCreateInfo->format, (int)ci.format,
              ci.subresourceRange.baseMipLevel, ci.subresourceRange.levelCount,
              ci.subresourceRange.baseArrayLayer, ci.subresourceRange.layerCount,
              (void*)pCreateInfo->image);
    if (result == VK_SUCCESS && CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && wimg && wimg->is_bcn_astc)
        dxvm_diag_track_bc_view(*pView, ci.format, ci.viewType);
    return result;
}

DXVM_CmdClearDepthStencilImage(
    VkCommandBuffer commandBuffer,
    VkImage image,
    VkImageLayout imageLayout,
    const VkClearDepthStencilValue* pDepthStencil,
    uint32_t rangeCount,
    const VkImageSubresourceRange* pRanges)
{
    VK_FROM_HANDLE(dxvm_command_buffer, base, commandBuffer);
    struct temporary_objects temp;
    list_inithead(&temp.objects);
    VkImageSubresourceRange* ranges = TEMP_ARRAY(base->device, &temp, VkImageSubresourceRange, rangeCount, pRanges);
    struct dxvm_image* wimg = get_dxvm_image(base->device, image);
    if (wimg) {
        for (int i = 0; i < rangeCount; i++) {
            // VUID-vkCmdClearDepthStencilImage-image-02825
            if (!HAS_STENCIL(wimg->format) && (pRanges[i].aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                ranges[i].aspectMask &= ~VK_IMAGE_ASPECT_STENCIL_BIT;
            }
        }
    }

    CHECKV(CmdClearDepthStencilImage(commandBuffer, image, imageLayout, pDepthStencil, rangeCount, ranges));
    free_temp_objects(&temp);
}