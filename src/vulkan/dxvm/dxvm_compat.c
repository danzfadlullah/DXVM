/* SPDX-License-Identifier: MIT
 *
 * DXVM — DXVK 3.x compatibility shims.
 *
 * This file implements the Vulkan 1.3 entrypoints that DXVK 3.x requires but
 * the Mali blob (and some PanVK builds) do not expose.  Emulated extensions
 * are advertised in dxvm_device.c / dxvm_physical_device.c and never
 * forwarded to the underlying ICD.
 */
#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_trampolines.h"
#include "dxvm_checks.h"
#include "vk_alloc.h"
#include "util/list.h"
#include "vk_unwrappers.h"

#include <string.h>

static uint32_t
dxvm_null_memory_type(struct dxvm_device *device, uint32_t type_bits)
{
   for (uint32_t i = 0; i < device->physical->memory_properties.memoryTypeCount; i++) {
      if ((type_bits & (1u << i)) &&
          (device->physical->memory_properties.memoryTypes[i].propertyFlags &
           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
         return i;
   }
   return 0;
}

/* Lazily create a set of valid dummy resources.  nullDescriptor allows an
 * application to leave a descriptor handle VK_NULL_HANDLE; the underlying
 * Mali driver rejects that, so we swap in these resources at update time. */
static void
dxvm_ensure_null_descriptors(struct dxvm_device *device)
{
   if (device->null_descriptors_ready)
      return;

   /* Fase 2-4 deadlock fix: do NOT hold resource_mutex across the
    * create and allocate calls below; they record tracking objects and
    * take the same non-recursive mutex. Build into locals unlocked,
    * then publish under the lock (double-checked). */
   VkBuffer null_buffer = VK_NULL_HANDLE;
   VkDeviceMemory null_buffer_memory = VK_NULL_HANDLE;
   VkImage null_image = VK_NULL_HANDLE;
   VkDeviceMemory null_image_memory = VK_NULL_HANDLE;
   VkImageView null_image_view = VK_NULL_HANDLE;
   VkSampler null_sampler = VK_NULL_HANDLE;

   VkBufferCreateInfo buffer_ci = {
      .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
      .size = 64,
      .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
               VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT |
               VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
   };
   if (CHECK(CreateBuffer((VkDevice) device, &buffer_ci, NULL,
                          &null_buffer)) == VK_SUCCESS) {
      VkMemoryRequirements reqs;
      CHECKV(GetBufferMemoryRequirements((VkDevice) device,
                                         null_buffer, &reqs));
      VkMemoryAllocateInfo alloc = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
         .allocationSize = reqs.size,
         .memoryTypeIndex = dxvm_null_memory_type(device, reqs.memoryTypeBits),
      };
      if (CHECK(AllocateMemory((VkDevice) device, &alloc, NULL,
                               &null_buffer_memory)) == VK_SUCCESS)
         CHECK(BindBufferMemory((VkDevice) device, null_buffer,
                                null_buffer_memory, 0));
   }

   VkImageCreateInfo image_ci = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .imageType = VK_IMAGE_TYPE_2D,
      .format = VK_FORMAT_R8G8B8A8_UNORM,
      .extent = { 1, 1, 1 },
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_LINEAR,
      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
   };
   if (CHECK(CreateImage((VkDevice) device, &image_ci, NULL,
                         &null_image)) == VK_SUCCESS) {
      VkMemoryRequirements reqs;
      CHECKV(GetImageMemoryRequirements((VkDevice) device,
                                        null_image, &reqs));
      VkMemoryAllocateInfo alloc = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
         .allocationSize = reqs.size,
         .memoryTypeIndex = dxvm_null_memory_type(device, reqs.memoryTypeBits),
      };
      if (CHECK(AllocateMemory((VkDevice) device, &alloc, NULL,
                               &null_image_memory)) == VK_SUCCESS) {
         CHECK(BindImageMemory((VkDevice) device, null_image,
                               null_image_memory, 0));

         VkImageViewCreateInfo view = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = null_image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = {
               .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
               .levelCount = 1,
               .layerCount = 1,
            },
         };
         CHECK(CreateImageView((VkDevice) device, &view, NULL,
                               &null_image_view));
      }
   }

   VkSamplerCreateInfo sampler = {
      .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
      .magFilter = VK_FILTER_NEAREST,
      .minFilter = VK_FILTER_NEAREST,
      .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
   };
   CHECK(CreateSampler((VkDevice) device, &sampler, NULL,
                       &null_sampler));

   /* Publish under the lock only (double-checked): another thread may
    * have won the race while we built unlocked; leak ours in that case,
    * never overwrite theirs. */
   simple_mtx_lock(&device->resource_mutex);
   if (!device->null_descriptors_ready) {
      device->null_buffer = null_buffer;
      device->null_buffer_memory = null_buffer_memory;
      device->null_image = null_image;
      device->null_image_memory = null_image_memory;
      device->null_image_view = null_image_view;
      device->null_sampler = null_sampler;
      device->null_descriptors_ready = true;
   }
   simple_mtx_unlock(&device->resource_mutex);
}

DXVM_UpdateDescriptorSets(VkDevice device,
                          uint32_t descriptorWriteCount,
                          const VkWriteDescriptorSet *pDescriptorWrites,
                          uint32_t descriptorCopyCount,
                          const VkCopyDescriptorSet *pDescriptorCopies)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   unsigned bc_storage = dxvm_diag_scan_bc_desc(pDescriptorWrites, descriptorWriteCount, "update");
   /* Track uniform-buffer descriptor writes per set so the bind shim
    * can re-issue them immediately before forwarding a bind (see
    * dxvm_flush_tracked_ubos). Unconditional: the flush is permanent
    * behavior, not a diagnostic. No memory access happens here.
    * Match both numberings: this build's headers (and DXVK/Mali)
    * use the renumbered type value 6 == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
    * symbolically, while standard-numbering apps send 5, which
    * dxvm_desc_type_from_app maps to the symbolic value. (Diag38
    * only checked the mapped form, and DXVK's raw 6 maps to SAMPLER,
    * so nothing was ever tracked on device.) */
   for (uint32_t i = 0; i < descriptorWriteCount; i++) {
      const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
      if (w->pBufferInfo && w->descriptorCount > 0 &&
          ((int)w->descriptorType == (int)VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
           dxvm_desc_type_from_app((int)w->descriptorType) == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)) {
         for (uint32_t j = 0; j < w->descriptorCount; j++)
            if (w->pBufferInfo[j].buffer != VK_NULL_HANDLE) {
               dxvm_track_ubo_desc(w->dstSet, w->dstBinding + j,
                                   (int)w->descriptorType,
                                   w->pBufferInfo[j].buffer,
                                   w->pBufferInfo[j].offset,
                                   w->pBufferInfo[j].range);
            }
      }
   }
   /* Diag experiment (top-level): present arrayed/3D BC views
    * as storage images regardless of which forwarding path
    * below would otherwise handle the write. */
   /* Diag experiment (top-level): force GENERAL layout for BC
    * sampled writes. The branch-local version in diag2 never
    * fired (lookup inside the copy branch misses), so layout
    * has not actually been tested yet. */
   if (CHECK_FLAG("DXVM_BCN_LAYOUT2_DIAG")) {
      bool has_bc = false;
      for (uint32_t i = 0; i < descriptorWriteCount && !has_bc; i++) {
         const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
         if (!w->pImageInfo || (int)w->descriptorType != (int)VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
            continue;
         for (uint32_t j = 0; j < w->descriptorCount; j++)
            if (dxvm_diag_lookup_bc_view(w->pImageInfo[j].imageView) != VK_FORMAT_UNDEFINED)
               has_bc = true;
      }
      if (has_bc) {
         struct temporary_objects temp;
         list_inithead(&temp.objects);
         VkWriteDescriptorSet *writes3 = TEMP_ARRAY(wdev, &temp, VkWriteDescriptorSet,
                                                    descriptorWriteCount, pDescriptorWrites);
         for (uint32_t i = 0; i < descriptorWriteCount; i++) {
            VkWriteDescriptorSet *w = &writes3[i];
            if (!w->pImageInfo || (int)w->descriptorType != (int)VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
               continue;
            VkDescriptorImageInfo *infos3 = TEMP_ARRAY(wdev, &temp, VkDescriptorImageInfo,
                                                       w->descriptorCount, w->pImageInfo);
            for (uint32_t j = 0; j < w->descriptorCount; j++) {
               if (dxvm_diag_lookup_bc_view(infos3[j].imageView) != VK_FORMAT_UNDEFINED) {
                  infos3[j].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                  static unsigned layout2_log_count = 0;
                  if (layout2_log_count++ < 20)
                     WLOGM("[BCN-LAYOUT2] view=%p vt=%d -> GENERAL", (void*)infos3[j].imageView,
                           dxvm_diag_lookup_bc_view_type(infos3[j].imageView));
               }
            }
            w->pImageInfo = infos3;
         }
         CHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                                     writes3, descriptorCopyCount, pDescriptorCopies));
         free_temp_objects(&temp);
         return;
      }
   }
   if (CHECK_FLAG("DXVM_BCN_DIM_DIAG")) {
      bool has_dim = false;
      for (uint32_t i = 0; i < descriptorWriteCount && !has_dim; i++) {
         const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
         if (!w->pImageInfo || (int)w->descriptorType != (int)VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
            continue;
         for (uint32_t j = 0; j < w->descriptorCount; j++) {
            int vt = dxvm_diag_lookup_bc_view_type(w->pImageInfo[j].imageView);
            if (vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY || vt == VK_IMAGE_VIEW_TYPE_3D ||
                vt == VK_IMAGE_VIEW_TYPE_CUBE || vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
               has_dim = true;
               break;
            }
         }
      }
      if (has_dim) {
         struct temporary_objects temp;
         list_inithead(&temp.objects);
         VkWriteDescriptorSet *writes2 = TEMP_ARRAY(wdev, &temp, VkWriteDescriptorSet,
                                                    descriptorWriteCount, pDescriptorWrites);
         for (uint32_t i = 0; i < descriptorWriteCount; i++) {
            VkWriteDescriptorSet *w = &writes2[i];
            if (!w->pImageInfo || (int)w->descriptorType != (int)VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
               continue;
            VkDescriptorImageInfo *infos2 = TEMP_ARRAY(wdev, &temp, VkDescriptorImageInfo,
                                                       w->descriptorCount, w->pImageInfo);
            for (uint32_t j = 0; j < w->descriptorCount; j++) {
               int vt = dxvm_diag_lookup_bc_view_type(infos2[j].imageView);
               if (vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY || vt == VK_IMAGE_VIEW_TYPE_3D ||
                   vt == VK_IMAGE_VIEW_TYPE_CUBE || vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
                  w->descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                  static unsigned dim2_log_count = 0;
                  if (dim2_log_count++ < 20)
                     WLOGM("[BCN-DIM2] view=%p viewType=%d -> STORAGE_IMAGE", (void*)infos2[j].imageView, vt);
               }
            }
            w->pImageInfo = infos2;
         }
         CHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                                     writes2, descriptorCopyCount, pDescriptorCopies));
         free_temp_objects(&temp);
         return;
      }
   }
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      static unsigned sampler_probe_count = 0;
      for (uint32_t i = 0; i < descriptorWriteCount; i++) {
         const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
         if (w->pImageInfo && w->descriptorCount > 0 &&
             w->pImageInfo[0].imageView == VK_NULL_HANDLE &&
             w->pImageInfo[0].sampler != VK_NULL_HANDLE &&
             sampler_probe_count++ < 30) {
            WLOGM("[BCN-TYPE] sampler-write raw_type=%d binding=%u", (int)w->descriptorType, w->dstBinding);
         }
      }
   }
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      static unsigned buffer_probe_count = 0;
      for (uint32_t i = 0; i < descriptorWriteCount; i++) {
         const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
         if (w->pBufferInfo && w->pBufferInfo[0].buffer != VK_NULL_HANDLE && buffer_probe_count++ < 30) {
            WLOGM("[BCN-TYPE] buffer-write raw_type=%d binding=%u", (int)w->descriptorType, w->dstBinding);
            struct dxvm_buffer *bwbuf = get_dxvm_buffer(wdev, w->pBufferInfo[0].buffer);
            if (bwbuf && bwbuf->memory != VK_NULL_HANDLE &&
                w->pBufferInfo[0].offset + 32 <= bwbuf->vk.size) {
               VkDeviceSize off = bwbuf->memoryOffset + w->pBufferInfo[0].offset;
               WCHECKV(InvalidateMappedMemoryRanges((VkDevice) wdev, 1, &(VkMappedMemoryRange){
                  .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                  .memory = bwbuf->memory, .offset = off, .size = 32 }));
               void *bdata = NULL;
               VkMemoryMapInfoKHR bmi = {
                  .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
                  .memory = bwbuf->memory, .offset = off, .size = 32 };
               if (WCHECK(MapMemory2((VkDevice) wdev, &bmi, &bdata)) == VK_SUCCESS && bdata) {
                  char bhex[100] = {};
                  for (int hb = 0; hb < 32; hb++)
                     snprintf(bhex + hb * 3, sizeof(bhex) - hb * 3, "%02x ", ((const uint8_t*)bdata)[hb]);
                  WLOGM("[BCN-UBO] set=%p binding=%u off=%llu range=%llu buf=%p data=%s", (void*)w->dstSet, w->dstBinding,
                        (unsigned long long)w->pBufferInfo[0].offset,
                        (unsigned long long)w->pBufferInfo[0].range,
                        (void*)w->pBufferInfo[0].buffer, bhex);
                  /* Alias comparison: downstream mapping (bdata, above) vs
                   * the wrapper placed dmabuf mapping for the same slot. */
                  if (((const uint32_t*)bdata)[0] == 256 && ((const uint32_t*)bdata)[1] == 256) {
                     static unsigned alias_log_count = 0;
                     struct dxvm_device_memory *mem =
                        dxvm_device_memory_from_handle(wdev, bwbuf->memory);
                     if (alias_log_count++ < 20) {
                        if (mem && mem->map_address) {
                           const uint32_t *placed = (const uint32_t*)((const char*)mem->map_address + off);
                           WLOGM("[BCN-UBO-ALIAS] off=%llu downstream=(%u,%u) placed=(%u,%u) emulated=1 fd=%d",
                                 (unsigned long long)off,
                                 ((const uint32_t*)bdata)[0], ((const uint32_t*)bdata)[1],
                                 placed[0], placed[1], mem->dmabuf_fd);
                        } else {
                           WLOGM("[BCN-UBO-ALIAS] off=%llu downstream=(%u,%u) emulated=0",
                                 (unsigned long long)off,
                                 ((const uint32_t*)bdata)[0], ((const uint32_t*)bdata)[1]);
                        }
                     }
                  }
                  /* Track slots holding texSize (256,256); the sentinel
                   * overwrite itself happens at QueueSubmit time so a
                   * later DXVK refill of the slot cannot race it. */
                  if (((const uint32_t*)bdata)[0] == 256 && ((const uint32_t*)bdata)[1] == 256)
                     dxvm_diag_track_ubo_slot(w->pBufferInfo[0].buffer, bwbuf->memory, w->pBufferInfo[0].offset);
                  WCHECKV(UnmapMemory2((VkDevice) wdev, &(VkMemoryUnmapInfoKHR){
                     .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR, .memory = bwbuf->memory }));
               }
            }
         }
      }
   }
   bool need_null = false;
   for (uint32_t i = 0; i < descriptorWriteCount && !need_null; i++) {
      const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
      if (dxvm_desc_type_from_app((int)w->descriptorType) == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
          dxvm_desc_type_from_app((int)w->descriptorType) == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
          dxvm_desc_type_from_app((int)w->descriptorType) == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
          dxvm_desc_type_from_app((int)w->descriptorType) == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) {
         for (uint32_t j = 0; j < w->descriptorCount; j++)
            if (w->pBufferInfo && w->pBufferInfo[j].buffer == VK_NULL_HANDLE)
               need_null = true;
      } else if (w->pImageInfo) {
         for (uint32_t j = 0; j < w->descriptorCount; j++)
            if (w->pImageInfo[j].imageView == VK_NULL_HANDLE ||
                w->pImageInfo[j].sampler == VK_NULL_HANDLE)
               need_null = true;
      }
   }

   /* Diag: which forwarding path do BC texture writes take? */
   {
      static unsigned path_log_count = 0;
      bool has_bc = false;
      int first_bc_type = -1;
      for (uint32_t i = 0; i < descriptorWriteCount && !has_bc; i++) {
         const VkWriteDescriptorSet *w = &pDescriptorWrites[i];
         if (!w->pImageInfo) continue;
         for (uint32_t j = 0; j < w->descriptorCount; j++) {
            if (dxvm_diag_lookup_bc_view(w->pImageInfo[j].imageView) != VK_FORMAT_UNDEFINED) {
               has_bc = true;
               first_bc_type = (int)w->descriptorType;
               break;
            }
         }
      }
      if (has_bc && path_log_count++ < 60)
         WLOGM("[BCN-PATH] need_null=%d bc_storage=%u count=%u bc_type=%d",
               need_null ? 1 : 0, bc_storage, descriptorWriteCount, first_bc_type);
   }
   VkWriteDescriptorSet *writes = (VkWriteDescriptorSet *) pDescriptorWrites;
   if (need_null || bc_storage) {
      dxvm_ensure_null_descriptors(wdev);
      struct temporary_objects temp;
      list_inithead(&temp.objects);
      writes = TEMP_ARRAY(wdev, &temp, VkWriteDescriptorSet,
                          descriptorWriteCount, pDescriptorWrites);
      for (uint32_t i = 0; i < descriptorWriteCount; i++) {
         VkWriteDescriptorSet *w = &writes[i];
         if (w->pBufferInfo) {
            VkDescriptorBufferInfo *infos = TEMP_ARRAY(
               wdev, &temp, VkDescriptorBufferInfo, w->descriptorCount,
               w->pBufferInfo);
            for (uint32_t j = 0; j < w->descriptorCount; j++) {
               if (infos[j].buffer == VK_NULL_HANDLE) {
                  infos[j].buffer = wdev->null_buffer;
                  infos[j].offset = 0;
                  infos[j].range = VK_WHOLE_SIZE;
               }
            }
            w->pBufferInfo = infos;
         } else if (w->pImageInfo) {
            VkDescriptorImageInfo *infos = TEMP_ARRAY(
               wdev, &temp, VkDescriptorImageInfo, w->descriptorCount,
               w->pImageInfo);
            for (uint32_t j = 0; j < w->descriptorCount; j++) {
               if (infos[j].sampler == VK_NULL_HANDLE &&
                   (int)w->descriptorType == 1)
                  infos[j].sampler = wdev->null_sampler;
               if (infos[j].imageView == VK_NULL_HANDLE) {
                  infos[j].imageView = wdev->null_image_view;
                  if (infos[j].imageLayout == VK_IMAGE_LAYOUT_UNDEFINED)
                     infos[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
               }
               /* Experiment: BCn sampled writes become combined-image-sampler
                * with the wrapper point/clamp sampler (separate-sampler
                * sampled ASTC reads return a flat corner on this driver). */
               if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && CHECK_FLAG("DXVM_BCN_COMBINED_DIAG") && (int)w->descriptorType == 2 &&
                   dxvm_diag_lookup_bc_view(infos[j].imageView) != VK_FORMAT_UNDEFINED) {
                  infos[j].sampler = wdev->null_sampler;
                  infos[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
               }
                /* Diag experiment: Mali ASTC sampled reads of arrayed/3D
                 * views return zero in SHADER_READ_ONLY layout; force
                 * GENERAL for BC views (2D reads already work either way). */
                if (CHECK_FLAG("DXVM_BCN_LAYOUT_DIAG") &&
                    dxvm_diag_lookup_bc_view(infos[j].imageView) != VK_FORMAT_UNDEFINED) {
                   infos[j].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                }
                /* Diag experiment: Mali sampled ASTC reads of arrayed/3D
                 * views return zero; present them as storage images
                 * (2D sampled-as-storage already works on this driver). */
                /* Diag: record why the DIM conversion does or does not fire. */
                if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") &&
                    dxvm_diag_lookup_bc_view(infos[j].imageView) != VK_FORMAT_UNDEFINED) {
                   static unsigned dimchk_log_count = 0;
                   if (dimchk_log_count++ < 40) {
                      int vt_chk = dxvm_diag_lookup_bc_view_type(infos[j].imageView);
                      WLOGM("[BCN-DIMCHK] view=%p vt=%d type=%d dimflag=%d",
                            (void*)infos[j].imageView, vt_chk, (int)w->descriptorType,
                            CHECK_FLAG("DXVM_BCN_DIM_DIAG") ? 1 : 0);
                   }
                }
                if (CHECK_FLAG("DXVM_BCN_DIM_DIAG") &&
                    (int)w->descriptorType == (int)VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                   int vt = dxvm_diag_lookup_bc_view_type(infos[j].imageView);
                   if (vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY || vt == VK_IMAGE_VIEW_TYPE_3D ||
                       vt == VK_IMAGE_VIEW_TYPE_CUBE || vt == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
                      w->descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                      static unsigned dim_log_count = 0;
                      if (dim_log_count++ < 20)
                         WLOGM("[BCN-DIM] view=%p viewType=%d -> STORAGE_IMAGE", (void*)infos[j].imageView, vt);
                   }
                }
            }
            w->pImageInfo = infos;
         }
      }
      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
         for (uint32_t i = 0; i < descriptorWriteCount; i++)
            if ((int)writes[i].descriptorType == 6)
               writes[i].descriptorType = (VkDescriptorType)5;
      }
      CHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                                  writes, descriptorCopyCount,
                                  pDescriptorCopies));
      free_temp_objects(&temp);
      return;
   }

   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      bool need_convert = false;
      for (uint32_t i = 0; i < descriptorWriteCount; i++) {
         int t = (int)pDescriptorWrites[i].descriptorType;
         if (t == 6) { need_convert = true; break; }
      }
      if (need_convert) {
         VkWriteDescriptorSet stack_writes[32];
         VkWriteDescriptorSet *writes = stack_writes;
         struct temporary_objects temp;
         list_inithead(&temp.objects);
         if (descriptorWriteCount > 32)
            writes = TEMP_ARRAY(wdev, &temp, VkWriteDescriptorSet,
                                descriptorWriteCount, pDescriptorWrites);
         else
            memcpy(stack_writes, pDescriptorWrites,
                   sizeof(VkWriteDescriptorSet) * descriptorWriteCount);
         for (uint32_t i = 0; i < descriptorWriteCount; i++)
            if ((int)writes[i].descriptorType == 6)
               writes[i].descriptorType = (VkDescriptorType)5;
         CHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                                     writes, descriptorCopyCount,
                                     pDescriptorCopies));
         if (writes != stack_writes)
            free_temp_objects(&temp);
         return;
      }
   }

   CHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                               pDescriptorWrites, descriptorCopyCount,
                               pDescriptorCopies));
}

DXVM_CreateRenderPass2(VkDevice device,
                       const VkRenderPassCreateInfo2 *pCreateInfo,
                       const VkAllocationCallbacks *pAllocator,
                       VkRenderPass *pRenderPass)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);

   VkRenderPassCreateInfo2 *ci = TEMP_OBJECT(wdev, &temp,
                                             VkRenderPassCreateInfo2,
                                             pCreateInfo);
   if (ci->attachmentCount) {
      VkAttachmentDescription2 *atts = TEMP_ARRAY(
         wdev, &temp, VkAttachmentDescription2, ci->attachmentCount,
         ci->pAttachments);
      for (uint32_t i = 0; i < ci->attachmentCount; i++) {
         atts[i].loadOp = atts[i].loadOp == VK_ATTACHMENT_LOAD_OP_NONE ?
                          VK_ATTACHMENT_LOAD_OP_DONT_CARE : atts[i].loadOp;
         atts[i].stencilLoadOp = atts[i].stencilLoadOp == VK_ATTACHMENT_LOAD_OP_NONE ?
                                 VK_ATTACHMENT_LOAD_OP_DONT_CARE : atts[i].stencilLoadOp;
         atts[i].storeOp = atts[i].storeOp == VK_ATTACHMENT_STORE_OP_NONE ?
                           VK_ATTACHMENT_STORE_OP_DONT_CARE : atts[i].storeOp;
         atts[i].stencilStoreOp = atts[i].stencilStoreOp == VK_ATTACHMENT_STORE_OP_NONE ?
                                  VK_ATTACHMENT_STORE_OP_DONT_CARE : atts[i].stencilStoreOp;
      }
      ci->pAttachments = atts;
   }

   VkResult result = CHECK(CreateRenderPass2((VkDevice) device, ci, pAllocator,
                                             pRenderPass));
   free_temp_objects(&temp);
   return result;
}

DXVM_CmdBeginRendering(VkCommandBuffer commandBuffer,
                       const VkRenderingInfo *pRenderingInfo)
{
   VK_FROM_HANDLE(dxvm_command_buffer, cmd, commandBuffer);
   struct temporary_objects temp;
   list_inithead(&temp.objects);

   VkRenderingInfo *info = TEMP_OBJECT(cmd->device, &temp, VkRenderingInfo,
                                       pRenderingInfo);
   uint32_t total = info->colorAttachmentCount + (info->pDepthAttachment ? 1 : 0) +
                    (info->pStencilAttachment ? 1 : 0);
   VkRenderingAttachmentInfo *atts = TEMP_ALLOC(
      cmd->device, &temp, VkRenderingAttachmentInfo,
      sizeof(VkRenderingAttachmentInfo) * (total ? total : 1));
   uint32_t n = 0;
   if (info->pColorAttachments) {
      for (uint32_t i = 0; i < info->colorAttachmentCount; i++)
         atts[n++] = info->pColorAttachments[i];
      info->pColorAttachments = atts;
   }
   if (info->pDepthAttachment)
      atts[n++] = *info->pDepthAttachment;
   if (info->pStencilAttachment)
      atts[n++] = *info->pStencilAttachment;
   for (uint32_t i = 0; i < n; i++) {
      atts[i].loadOp = atts[i].loadOp == VK_ATTACHMENT_LOAD_OP_NONE ?
                       VK_ATTACHMENT_LOAD_OP_DONT_CARE : atts[i].loadOp;
      atts[i].storeOp = atts[i].storeOp == VK_ATTACHMENT_STORE_OP_NONE ?
                        VK_ATTACHMENT_STORE_OP_DONT_CARE : atts[i].storeOp;
   }
   if (info->pDepthAttachment)
      info->pDepthAttachment = &atts[info->colorAttachmentCount];
   if (info->pStencilAttachment)
      info->pStencilAttachment = &atts[info->colorAttachmentCount +
                                       (info->pDepthAttachment ? 1 : 0)];

   CHECKV(CmdBeginRendering(commandBuffer, info));
   free_temp_objects(&temp);
}

/* VK_KHR_maintenance5/6 aliases are intentionally not defined.  Mesa resolves
 * alias names to the canonical entrypoint through the dispatch-table
 * compaction table; defining both would trip the dispatch-table assert. */

/* Descriptor buffers are not available on the target drivers.  Accept the
 * commands so DXVK can proceed; the emulated descriptor state is unused. */
DXVM_CmdSetDescriptorBufferOffsets2EXT(
   VkCommandBuffer commandBuffer,
   const VkSetDescriptorBufferOffsetsInfoEXT *pInfo)
{
   WLOG("vkCmdSetDescriptorBufferOffsets2EXT ignored (descriptor buffers unavailable)");
}

DXVM_CmdBindDescriptorBufferEmbeddedSamplers2EXT(
   VkCommandBuffer commandBuffer,
   const VkBindDescriptorBufferEmbeddedSamplersInfoEXT *pInfo)
{
   WLOG("vkCmdBindDescriptorBufferEmbeddedSamplers2EXT ignored (descriptor buffers unavailable)");
}

/* --- multiViewport approximation ----------------------------------------- */

static uint32_t
dxvm_max_viewports(struct dxvm_command_buffer *cmd)
{
   return cmd->device->physical->properties2.properties.limits.maxViewports;
}

DXVM_CmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport,
                    uint32_t viewportCount, const VkViewport *pViewports)
{
   VK_FROM_HANDLE(dxvm_command_buffer, cmd, commandBuffer);
   uint32_t max = dxvm_max_viewports(cmd);
   if (viewportCount > max) {
      WLOG("multiViewport approximation: clamping viewportCount %u to %u",
           viewportCount, max);
      viewportCount = max;
   }
   CHECKV(CmdSetViewport(commandBuffer, firstViewport, viewportCount, pViewports));
}

DXVM_CmdSetViewportWithCount(VkCommandBuffer commandBuffer,
                             uint32_t viewportCount,
                             const VkViewport *pViewports)
{
   VK_FROM_HANDLE(dxvm_command_buffer, cmd, commandBuffer);
   uint32_t max = dxvm_max_viewports(cmd);
   if (viewportCount > max) {
      WLOG("multiViewport approximation: clamping viewportCount %u to %u",
           viewportCount, max);
      viewportCount = max;
   }
   CHECKV(CmdSetViewportWithCount(commandBuffer, viewportCount, pViewports));
}

/* --- nullDescriptor emulation for descriptor update templates ----------
 *
 * vkUpdateDescriptorSets goes through DXVM_UpdateDescriptorSets, which
 * swaps VK_NULL_HANDLE handles for the dummy resources.  The template
 * entrypoints (used by Zink's fast descriptor path) forwarded pData
 * untouched, so a null sampler/imageView reached the Mali blob, which
 * hangs inside the update call.  Remember each template's entry layout
 * at create time and rewrite a copy of the payload before forwarding. */

static struct dxvm_template_info *
dxvm_find_update_template(struct dxvm_device *dev,
                          VkDescriptorUpdateTemplate tmpl)
{
   for (uint32_t i = 0; i < dev->update_template_count; i++) {
      if (dev->update_templates[i].handle == tmpl)
         return &dev->update_templates[i];
   }
   return NULL;
}

static void
dxvm_record_update_template(struct dxvm_device *dev,
                            VkDescriptorUpdateTemplate tmpl,
                            const VkDescriptorUpdateTemplateCreateInfo *ci)
{
   if (!ci || !ci->descriptorUpdateEntryCount)
      return;
   struct dxvm_template_info *info = dxvm_find_update_template(dev, tmpl);
   if (!info) {
      if (dev->update_template_count >= DXVM_MAX_UPDATE_TEMPLATES) {
         memmove(&dev->update_templates[0], &dev->update_templates[1],
                 sizeof(dev->update_templates[0]) *
                    (DXVM_MAX_UPDATE_TEMPLATES - 1));
         dev->update_template_count = DXVM_MAX_UPDATE_TEMPLATES - 1;
      }
      info = &dev->update_templates[dev->update_template_count++];
   }
   memset(info, 0, sizeof(*info));
   info->handle = tmpl;
   uint32_t count = ci->descriptorUpdateEntryCount;
   if (count > DXVM_MAX_TEMPLATE_ENTRIES)
      count = DXVM_MAX_TEMPLATE_ENTRIES;
   info->entry_count = count;
   for (uint32_t i = 0; i < count; i++) {
      const VkDescriptorUpdateTemplateEntry *e = &ci->pDescriptorUpdateEntries[i];
      info->entries[i].binding = e->dstBinding;
      info->entries[i].array_element = e->dstArrayElement;
      info->entries[i].offset = e->offset;
      info->entries[i].count = e->descriptorCount;
      info->entries[i].type = e->descriptorType;
   }
}

static void
dxvm_forget_update_template(struct dxvm_device *dev,
                            VkDescriptorUpdateTemplate tmpl)
{
   for (uint32_t i = 0; i < dev->update_template_count; i++) {
      if (dev->update_templates[i].handle != tmpl)
         continue;
      memmove(&dev->update_templates[i], &dev->update_templates[i + 1],
              sizeof(dev->update_templates[0]) *
                 (dev->update_template_count - i - 1));
      dev->update_template_count--;
      return;
   }
}

/* Size of one payload element for the given app-side descriptor type,
 * 0 for types this helper does not rewrite. */
static size_t
dxvm_template_item_size(VkDescriptorType type)
{
   /* Template entries carry standard Vulkan type values (this build's
    * headers are standard-numbered too), so compare directly. */
   switch ((int) type) {
   case VK_DESCRIPTOR_TYPE_SAMPLER:
   case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
   case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
   case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
   case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
      return sizeof(VkDescriptorImageInfo);
   case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
   case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
   case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
   case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
      return sizeof(VkDescriptorBufferInfo);
   default:
      return 0;
   }
}

static bool
dxvm_template_is_buffer(VkDescriptorType type)
{
   switch ((int) type) {
   case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
   case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
   case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
   case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
      return true;
   default:
      return false;
   }
}

/* Returns either pData or a device-allocated copy (owned by temp) whose
 * null handles were replaced with the dummy resources. */
static const void *
dxvm_fix_template_payload(struct dxvm_device *dev,
                          VkDescriptorUpdateTemplate tmpl,
                          const void *pData,
                          struct temporary_objects *temp)
{
   struct dxvm_template_info *info = dxvm_find_update_template(dev, tmpl);
   if (!info || !pData)
      return pData;

   size_t total = 0;
   for (uint32_t i = 0; i < info->entry_count; i++) {
      const struct dxvm_template_entry *e = &info->entries[i];
      size_t item = dxvm_template_item_size(e->type);
      if (!item || !e->count)
         continue;
      size_t end = (size_t) e->offset + item * e->count;
      if (end > total)
         total = end;
   }
   if (!total)
      return pData;

   bool need_null = false;
   for (uint32_t i = 0; i < info->entry_count && !need_null; i++) {
      const struct dxvm_template_entry *e = &info->entries[i];
      size_t item = dxvm_template_item_size(e->type);
      if (!item || !e->count)
         continue;
      if (dxvm_template_is_buffer(e->type)) {
         const VkDescriptorBufferInfo *bi =
            (const void *) ((const uint8_t *) pData + e->offset);
         for (uint32_t j = 0; j < e->count; j++) {
            if (bi[j].buffer == VK_NULL_HANDLE) {
               need_null = true;
               break;
            }
         }
      } else {
         const VkDescriptorImageInfo *ii =
            (const void *) ((const uint8_t *) pData + e->offset);
         for (uint32_t j = 0; j < e->count; j++) {
            if (ii[j].imageView == VK_NULL_HANDLE ||
                ii[j].sampler == VK_NULL_HANDLE) {
               need_null = true;
               break;
            }
         }
      }
   }
   if (!need_null)
      return pData;

   uint8_t *copy = TEMP_ALLOC(dev, temp, uint8_t, total);
   if (!copy)
      return pData;
   memcpy(copy, pData, total);

   dxvm_ensure_null_descriptors(dev);

   for (uint32_t i = 0; i < info->entry_count; i++) {
      const struct dxvm_template_entry *e = &info->entries[i];
      size_t item = dxvm_template_item_size(e->type);
      if (!item || !e->count)
         continue;
      if (dxvm_template_is_buffer(e->type)) {
         VkDescriptorBufferInfo *bi = (void *) (copy + e->offset);
         for (uint32_t j = 0; j < e->count; j++) {
            if (bi[j].buffer == VK_NULL_HANDLE) {
               bi[j].buffer = dev->null_buffer;
               bi[j].offset = 0;
               bi[j].range = VK_WHOLE_SIZE;
            }
         }
         continue;
      }
      int t = (int) e->type;
      VkDescriptorImageInfo *ii = (void *) (copy + e->offset);
      for (uint32_t j = 0; j < e->count; j++) {
         if ((t == VK_DESCRIPTOR_TYPE_SAMPLER ||
              t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) &&
             ii[j].sampler == VK_NULL_HANDLE)
            ii[j].sampler = dev->null_sampler;
         if (t != VK_DESCRIPTOR_TYPE_SAMPLER &&
             ii[j].imageView == VK_NULL_HANDLE) {
            ii[j].imageView = dev->null_image_view;
            if (ii[j].imageLayout == VK_IMAGE_LAYOUT_UNDEFINED)
               ii[j].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
         }
      }
   }
   return copy;
}

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_compat_CreateDescriptorUpdateTemplate(
   VkDevice device,
   const VkDescriptorUpdateTemplateCreateInfo *pCreateInfo,
   const VkAllocationCallbacks *pAllocator,
   VkDescriptorUpdateTemplate *pDescriptorUpdateTemplate)
{
   VK_FROM_HANDLE(dxvm_device, dev, device);
   VkResult result = dev->dispatch_table.CreateDescriptorUpdateTemplate(
      dev->dispatch_handle, pCreateInfo, pAllocator,
      pDescriptorUpdateTemplate);
   if (result == VK_SUCCESS && pDescriptorUpdateTemplate)
      dxvm_record_update_template(dev, *pDescriptorUpdateTemplate,
                                  pCreateInfo);
   return result;
}

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_DestroyDescriptorUpdateTemplate(
   VkDevice device,
   VkDescriptorUpdateTemplate descriptorUpdateTemplate,
   const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, dev, device);
   dxvm_forget_update_template(dev, descriptorUpdateTemplate);
   dev->dispatch_table.DestroyDescriptorUpdateTemplate(
      dev->dispatch_handle, descriptorUpdateTemplate, pAllocator);
}

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_UpdateDescriptorSetWithTemplate(
   VkDevice device,
   VkDescriptorSet descriptorSet,
   VkDescriptorUpdateTemplate descriptorUpdateTemplate,
   const void *pData)
{
   VK_FROM_HANDLE(dxvm_device, dev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   const void *data = dxvm_fix_template_payload(dev, descriptorUpdateTemplate,
                                                pData, &temp);
   dev->dispatch_table.UpdateDescriptorSetWithTemplate(
      dev->dispatch_handle, descriptorSet, descriptorUpdateTemplate, data);
   free_temp_objects(&temp);
}


static struct dxvm_pipeline_layout_info *
dxvm_find_pipeline_layout(struct dxvm_device *dev, VkPipelineLayout layout)
{
   for (uint32_t i = 0; i < dev->pipeline_layout_count; i++) {
      if (dev->pipeline_layouts[i].handle == layout)
         return &dev->pipeline_layouts[i];
   }
   return NULL;
}

static void
dxvm_record_pipeline_layout(struct dxvm_device *dev, VkPipelineLayout layout,
                            const VkPipelineLayoutCreateInfo *ci)
{
   if (!ci || !layout)
      return;
   struct dxvm_pipeline_layout_info *info =
      dxvm_find_pipeline_layout(dev, layout);
   if (!info) {
      if (dev->pipeline_layout_count >= DXVM_MAX_PIPELINE_LAYOUTS) {
         memmove(&dev->pipeline_layouts[0], &dev->pipeline_layouts[1],
                 sizeof(dev->pipeline_layouts[0]) *
                    (DXVM_MAX_PIPELINE_LAYOUTS - 1));
         dev->pipeline_layout_count = DXVM_MAX_PIPELINE_LAYOUTS - 1;
      }
      info = &dev->pipeline_layouts[dev->pipeline_layout_count++];
   }
   memset(info, 0, sizeof(*info));
   info->handle = layout;
   uint32_t count = ci->setLayoutCount;
   if (count > DXVM_MAX_PIPELINE_LAYOUT_SETS)
      count = DXVM_MAX_PIPELINE_LAYOUT_SETS;
   info->set_count = count;
   for (uint32_t i = 0; i < count; i++)
      info->sets[i] = ci->pSetLayouts[i];
}

static void
dxvm_forget_pipeline_layout(struct dxvm_device *dev, VkPipelineLayout layout)
{
   for (uint32_t i = 0; i < dev->pipeline_layout_count; i++) {
      if (dev->pipeline_layouts[i].handle != layout)
         continue;
      memmove(&dev->pipeline_layouts[i], &dev->pipeline_layouts[i + 1],
              sizeof(dev->pipeline_layouts[0]) *
                 (dev->pipeline_layout_count - i - 1));
      dev->pipeline_layout_count--;
      return;
   }
}

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_compat_CreatePipelineLayout(VkDevice device,
                                 const VkPipelineLayoutCreateInfo *pCreateInfo,
                                 const VkAllocationCallbacks *pAllocator,
                                 VkPipelineLayout *pPipelineLayout)
{
   VK_FROM_HANDLE(dxvm_device, dev, device);
   VkResult result = dev->dispatch_table.CreatePipelineLayout(
      dev->dispatch_handle, pCreateInfo, pAllocator, pPipelineLayout);
   if (result == VK_SUCCESS && pPipelineLayout)
      dxvm_record_pipeline_layout(dev, *pPipelineLayout, pCreateInfo);
   return result;
}

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_DestroyPipelineLayout(VkDevice device, VkPipelineLayout layout,
                                  const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, dev, device);
   dxvm_forget_pipeline_layout(dev, layout);
   dev->dispatch_table.DestroyPipelineLayout(dev->dispatch_handle, layout,
                                             pAllocator);
}

/* Build vkWriteDescriptorSet entries from a push-descriptor template so the
 * descriptor-set emulation can be used.  Returns the number of writes. */
static uint32_t
dxvm_template_to_writes(struct dxvm_device *dev,
                        const struct dxvm_template_info *info,
                        const void *data,
                        VkWriteDescriptorSet *writes,
                        struct temporary_objects *temp)
{
   (void) temp;
   uint32_t count = 0;
   for (uint32_t i = 0; i < info->entry_count; i++) {
      const struct dxvm_template_entry *e = &info->entries[i];
      if (!e->count || !dxvm_template_item_size(e->type))
         continue;
      VkWriteDescriptorSet *w = &writes[count++];
      memset(w, 0, sizeof(*w));
      w->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w->dstBinding = e->binding;
      w->dstArrayElement = e->array_element;
      w->descriptorCount = e->count;
      w->descriptorType = e->type;
      const void *payload = (const uint8_t *) data + e->offset;
      if (dxvm_template_is_buffer(e->type))
         w->pBufferInfo = payload;
      else
         w->pImageInfo = payload;
   }
   (void) dev;
   return count;
}

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_CmdPushDescriptorSetWithTemplate(
   VkCommandBuffer commandBuffer,
   VkDescriptorUpdateTemplate descriptorUpdateTemplate,
   VkPipelineLayout layout,
   uint32_t set,
   const void *pData)
{
   VK_FROM_HANDLE(dxvm_command_buffer, cmd, commandBuffer);
   struct dxvm_device *dev = cmd->device;
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   const void *data = dxvm_fix_template_payload(dev, descriptorUpdateTemplate,
                                                pData, &temp);
   struct dxvm_template_info *info =
      dxvm_find_update_template(dev, descriptorUpdateTemplate);

   /* The Mali blob has no push descriptor support at all: the dispatch
    * entry for this command is NULL, so forwarding it faults.  Emulate it
    * through a descriptor set built from the template entries. */
   if (dev->dispatch_table.CmdPushDescriptorSetWithTemplate == NULL &&
       info && info->entry_count) {
      uint32_t total = 0;
      for (uint32_t i = 0; i < info->entry_count; i++) {
         if (info->entries[i].count && dxvm_template_item_size(info->entries[i].type))
            total += 1;
      }
      if (total) {
         VkWriteDescriptorSet *writes =
            TEMP_ALLOC(dev, &temp, VkWriteDescriptorSet,
                       sizeof(VkWriteDescriptorSet) * total);
         if (writes) {
            uint32_t write_count =
               dxvm_template_to_writes(dev, info, data, writes, &temp);
            struct dxvm_pipeline_layout_info *pl =
               dxvm_find_pipeline_layout(dev, layout);
            VkDescriptorSetLayout set_layout =
               (pl && set < pl->set_count) ? pl->sets[set] : VK_NULL_HANDLE;
            if (write_count && set_layout != VK_NULL_HANDLE) {
               dxvm_emulated_CmdPushDescriptorSetKHR(commandBuffer,
                                                    cmd->last_bind_point,
                                                    set_layout, set,
                                                    write_count, writes);
               free_temp_objects(&temp);
               return;
            }
         }
      }
   }

   dev->dispatch_table.CmdPushDescriptorSetWithTemplate(
      cmd->dispatch_handle, descriptorUpdateTemplate, layout, set, data);
   free_temp_objects(&temp);
}

VKAPI_ATTR void VKAPI_CALL
dxvm_compat_CmdBindPipeline(VkCommandBuffer commandBuffer,
                            VkPipelineBindPoint pipelineBindPoint,
                            VkPipeline pipeline)
{
   VK_FROM_HANDLE(dxvm_command_buffer, cmd, commandBuffer);
   cmd->last_bind_point = pipelineBindPoint;
   /* Fase 3 slice 4: forward the downstream backing pipeline handle. */
   VkPipeline downstream_pipeline = pipeline;
   if (pipeline) {
      struct dxvm_pipeline *wp = get_dxvm_pipeline(cmd->device, pipeline);
      if (wp)
         downstream_pipeline = wp->dispatch_handle;
   }
   cmd->device->dispatch_table.CmdBindPipeline(cmd->dispatch_handle,
                                               pipelineBindPoint, downstream_pipeline);
}
