/*
 * Copyright © 2026 DXVM contributors
 * SPDX-License-Identifier: MIT
 */

#include "wsi_common.h"
#include "wsi_common_private.h"
#include "vk_log.h"
#include "vulkan/dxvm/dxvm_log.h"

#include <android/hardware_buffer.h>
#include <assert.h>

/* The android_stub header predates these AHB formats. */
#define AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM 1
#define AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM 5

/* wsi_create_image() calls wsi_destroy_image() when create_mem fails, so clear
 * the pointer here to keep the release exactly-once. */
static void
wsi_release_ahardware_buffer(struct wsi_image *image)
{
   if (image->ahardware_buffer != NULL) {
      AHardwareBuffer_release(image->ahardware_buffer);
      image->ahardware_buffer = NULL;
   }
}

enum wsi_swapchain_blit_type
wsi_get_ahardware_buffer_blit_type(const struct wsi_device *wsi,
                                   const struct wsi_base_image_params *params,
                                   VkDevice device)
{
   AHardwareBuffer *ahardware_buffer;
   VkResult result;

   /* WSI_GET_CB assigns proc_addr() verbatim, so a driver without
    * VK_ANDROID_external_memory_android_hardware_buffer leaves these NULL.
    * Forced AHB skips the capability probe, so never call through them; this
    * return is safe only because the AHB configure entry point turns the
    * missing callbacks into a clean Vulkan error before any allocation. */
   if (wsi->GetAndroidHardwareBufferPropertiesANDROID == NULL ||
       wsi->GetPhysicalDeviceImageFormatProperties2 == NULL) {
      WLOGE("wsi_get_ahardware_buffer_blit_type: driver lacks required AHB "
            "callbacks (GetAndroidHardwareBufferPropertiesANDROID=%s, "
            "GetPhysicalDeviceImageFormatProperties2=%s)",
            wsi->GetAndroidHardwareBufferPropertiesANDROID ? "present" : "NULL",
            wsi->GetPhysicalDeviceImageFormatProperties2 ? "present" : "NULL");
      return WSI_SWAPCHAIN_IMAGE_BLIT;
   }

   uint32_t probe_format = wsi->use_rgba8 ? AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
                                          : AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM;
   if (AHardwareBuffer_allocate(&(AHardwareBuffer_Desc){
          .width = 500,
          .height = 500,
          .layers = 1,
          .format = probe_format,
          .usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                   AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                   AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                   AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN,
       }, &ahardware_buffer) != 0) {
      WLOGE("wsi_get_ahardware_buffer_blit_type: AHardwareBuffer_allocate failed");
      return WSI_SWAPCHAIN_IMAGE_BLIT;
   }

   VkAndroidHardwareBufferFormatPropertiesANDROID ahardware_buffer_format_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
      .pNext = NULL,
   };
   VkAndroidHardwareBufferPropertiesANDROID ahardware_buffer_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
      .pNext = &ahardware_buffer_format_props,
   };
   result = wsi->GetAndroidHardwareBufferPropertiesANDROID(
      device, ahardware_buffer, &ahardware_buffer_props);
   AHardwareBuffer_release(ahardware_buffer);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_get_ahardware_buffer_blit_type: "
            "GetAndroidHardwareBufferPropertiesANDROID failed (VkResult %d)",
            result);
      return WSI_SWAPCHAIN_IMAGE_BLIT;
   }

   VkPhysicalDeviceExternalImageFormatInfo external_format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
      .pNext = NULL,
      .handleType =
         VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
   };
   VkPhysicalDeviceImageFormatInfo2 format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
      .pNext = &external_format_info,
      .format = ahardware_buffer_format_props.format,
      .type = VK_IMAGE_TYPE_2D,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
               VK_IMAGE_USAGE_SAMPLED_BIT,
      .flags = 0u,
   };
   VkExternalImageFormatProperties external_format_props = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
      .pNext = NULL,
   };
   VkImageFormatProperties2 format_props = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
      .pNext = &external_format_props,
   };
   result = wsi->GetPhysicalDeviceImageFormatProperties2(
      wsi->pdevice, &format_info, &format_props);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_get_ahardware_buffer_blit_type: "
            "GetPhysicalDeviceImageFormatProperties2 failed (VkResult %d)",
            result);
      return WSI_SWAPCHAIN_IMAGE_BLIT;
   }
   if (!(external_format_props.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT))
      return WSI_SWAPCHAIN_IMAGE_BLIT;

   return WSI_SWAPCHAIN_NO_BLIT;
}

static VkResult
wsi_create_ahardware_buffer_image_mem(const struct wsi_swapchain *chain,
                                      const struct wsi_image_info *info,
                                      struct wsi_image *image)
{
   const struct wsi_device *wsi = chain->wsi;
   VkImage old_image = image->image;
   VkResult result;

   /* Defensive guard: configure already rejects missing callbacks, but keep
    * create_mem safe if it is ever reached through another call path. */
   if (wsi->GetAndroidHardwareBufferPropertiesANDROID == NULL) {
      WLOGE("wsi_create_ahardware_buffer_image_mem: "
            "GetAndroidHardwareBufferPropertiesANDROID is NULL");
      return vk_errorf(NULL, VK_ERROR_EXTENSION_NOT_PRESENT,
                       "AHardwareBuffer properties callback is not available");
   }

   if (AHardwareBuffer_allocate(info->ahardware_buffer_desc,
                                &image->ahardware_buffer) != 0) {
      WLOGE("wsi_create_ahardware_buffer_image_mem: "
            "AHardwareBuffer_allocate failed");
      return vk_errorf(NULL, VK_ERROR_OUT_OF_HOST_MEMORY,
                       "Failed to allocate ahardware_buffer");
   }

   VkAndroidHardwareBufferFormatPropertiesANDROID ahardware_buffer_format_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
      .pNext = NULL,
   };
   VkAndroidHardwareBufferPropertiesANDROID ahardware_buffer_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
      .pNext = &ahardware_buffer_format_props,
   };
   result = wsi->GetAndroidHardwareBufferPropertiesANDROID(
      chain->device, image->ahardware_buffer, &ahardware_buffer_props);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_image_mem: "
            "GetAndroidHardwareBufferPropertiesANDROID failed (VkResult %d)",
            result);
      wsi_release_ahardware_buffer(image);
      return result;
   }

   VkImageCreateInfo new_image_create_info = info->create;
   if (ahardware_buffer_format_props.externalFormat)
      new_image_create_info.flags &= ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
   new_image_create_info.format = ahardware_buffer_format_props.format;
   result = wsi->CreateImage(chain->device, &new_image_create_info,
                             &chain->alloc, &image->image);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_image_mem: "
            "CreateImage failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return vk_errorf(NULL, result, "Failed to create image");
   }
   wsi->DestroyImage(chain->device, old_image, &chain->alloc);

   const VkMemoryDedicatedAllocateInfo memory_dedicated_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
      .image = image->image,
      .buffer = VK_NULL_HANDLE,
   };
   VkImportAndroidHardwareBufferInfoANDROID import_ahardware_buffer_info = {
      .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
      .pNext = &memory_dedicated_info,
      .buffer = image->ahardware_buffer,
   };
   VkMemoryAllocateInfo memory_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .pNext = &import_ahardware_buffer_info,
      .allocationSize = ahardware_buffer_props.allocationSize,
      .memoryTypeIndex =
         wsi_select_device_memory_type(wsi, ahardware_buffer_props.memoryTypeBits),
   };
   result = wsi->AllocateMemory(chain->device, &memory_info,
                                &chain->alloc, &image->memory);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_image_mem: "
            "AllocateMemory failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return vk_errorf(NULL, result, "Failed to allocate memory");
   }

   image->num_planes = 1;
   image->drm_modifier = 1255;
   return VK_SUCCESS;
}

static VkResult
wsi_create_ahardware_buffer_blit_context(const struct wsi_swapchain *chain,
                                         const struct wsi_image_info *info,
                                         struct wsi_image *image)
{
   assert(chain->blit.type == WSI_SWAPCHAIN_IMAGE_BLIT);
   const struct wsi_device *wsi = chain->wsi;
   VkResult result;
   const VkExternalMemoryHandleTypeFlags handle_types =
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

   /* Defensive guard: never call a NULL properties callback even if this
    * create_mem hook is reached without configure's clean-error path. */
   if (wsi->GetAndroidHardwareBufferPropertiesANDROID == NULL) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "GetAndroidHardwareBufferPropertiesANDROID is NULL");
      return vk_errorf(NULL, VK_ERROR_EXTENSION_NOT_PRESENT,
                       "AHardwareBuffer properties callback is not available");
   }

   if (AHardwareBuffer_allocate(info->ahardware_buffer_desc,
                                &image->ahardware_buffer) != 0) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "AHardwareBuffer_allocate failed");
      return vk_errorf(NULL, VK_ERROR_OUT_OF_HOST_MEMORY,
                       "Failed to allocate ahardware_buffer");
   }

   VkAndroidHardwareBufferFormatPropertiesANDROID ahardware_buffer_format_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
      .pNext = NULL,
   };
   VkAndroidHardwareBufferPropertiesANDROID ahardware_buffer_props = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
      .pNext = &ahardware_buffer_format_props,
   };
   result = wsi->GetAndroidHardwareBufferPropertiesANDROID(
      chain->device, image->ahardware_buffer, &ahardware_buffer_props);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "GetAndroidHardwareBufferPropertiesANDROID failed (VkResult %d)",
            result);
      wsi_release_ahardware_buffer(image);
      return result;
   }

   WLOGE("wsi_create_ahardware_buffer_blit_context: AHB props format=%d "
         "externalFormat=%llu allocationSize=%llu memoryTypeBits=0x%x",
         ahardware_buffer_format_props.format,
         (unsigned long long)ahardware_buffer_format_props.externalFormat,
         (unsigned long long)ahardware_buffer_props.allocationSize,
         ahardware_buffer_props.memoryTypeBits);

   const VkExternalFormatANDROID external_format = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
      .externalFormat = ahardware_buffer_format_props.externalFormat,
   };
   const VkExternalMemoryImageCreateInfo external_memory_info = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
      .pNext = &external_format,
      .handleTypes = handle_types,
   };
   VkImageCreateInfo image_info = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
      .pNext = &external_memory_info,
      .flags = 0u,
      .extent = info->create.extent,
      .format = ahardware_buffer_format_props.format,
      .imageType = VK_IMAGE_TYPE_2D,
      .mipLevels = 1,
      .arrayLayers = 1,
      .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_LINEAR,
      .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = info->create.queueFamilyIndexCount,
      .pQueueFamilyIndices = info->create.pQueueFamilyIndices,
      .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
   };

   /* An external format requires VK_FORMAT_UNDEFINED, sampled usage and
    * optimal tiling; a Vulkan format requires the opposite. */
   if (external_format.externalFormat != 0) {
      image_info.format = VK_FORMAT_UNDEFINED;
      image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
      image_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
   }

   result = wsi->CreateImage(chain->device, &image_info,
                             &chain->alloc, &image->blit.image);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "CreateImage failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return vk_errorf(NULL, result, "Failed create blit image");
   }

   VkMemoryDedicatedAllocateInfo blit_mem_dedicated_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
      .pNext = NULL,
      .image = image->blit.image,
      .buffer = VK_NULL_HANDLE,
   };
   VkImportAndroidHardwareBufferInfoANDROID import_ahardware_buffer_info = {
      .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
      .pNext = &blit_mem_dedicated_info,
      .buffer = image->ahardware_buffer,
   };
   VkMemoryAllocateInfo blit_mem_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .pNext = &import_ahardware_buffer_info,
      .allocationSize = ahardware_buffer_props.allocationSize,
      .memoryTypeIndex =
         wsi_select_device_memory_type(wsi, ahardware_buffer_props.memoryTypeBits),
   };
   result = wsi->AllocateMemory(chain->device, &blit_mem_info,
                                &chain->alloc, &image->blit.memory);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "AllocateMemory for blit failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return vk_errorf(NULL, result, "Failed to allocate blit memory");
   }
   result = wsi->BindImageMemory(chain->device, image->blit.image,
                                 image->blit.memory, 0);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "BindImageMemory failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return result;
   }

   VkMemoryRequirements reqs;
   wsi->GetImageMemoryRequirements(chain->device, image->image, &reqs);
   const VkMemoryDedicatedAllocateInfo memory_dedicated_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
      .image = image->image,
   };
   const VkMemoryAllocateInfo memory_info = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
      .pNext = &memory_dedicated_info,
      .allocationSize = reqs.size,
      .memoryTypeIndex = wsi_select_device_memory_type(wsi, reqs.memoryTypeBits),
   };
   result = wsi->AllocateMemory(chain->device, &memory_info,
                                &chain->alloc, &image->memory);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_create_ahardware_buffer_blit_context: "
            "AllocateMemory failed (VkResult %d)", result);
      wsi_release_ahardware_buffer(image);
      return result;
   }

   image->num_planes = 1;
   image->drm_modifier = 1255;
   return VK_SUCCESS;
}

static uint32_t
to_ahardware_buffer_format(VkFormat format)
{
   switch (format) {
   case VK_FORMAT_R8G8B8A8_UNORM:
      return AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
   case VK_FORMAT_B8G8R8A8_SRGB:
   case VK_FORMAT_B8G8R8A8_UNORM:
      return AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM;
   case VK_FORMAT_R5G6B5_UNORM_PACK16:
      return AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM;
   case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
      return AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM;
   default:
      mesa_loge("unsupported VkFormat %d for AHardwareBuffer", format);
      return 0;
   }
}

VkResult
wsi_configure_ahardware_buffer_image(const struct wsi_swapchain *chain,
                                     const VkSwapchainCreateInfoKHR *pCreateInfo,
                                     const struct wsi_base_image_params *params,
                                     struct wsi_image_info *info)
{
   assert(params->image_type == WSI_IMAGE_TYPE_AHB);
   assert(chain->blit.type == WSI_SWAPCHAIN_NO_BLIT ||
          chain->blit.type == WSI_SWAPCHAIN_IMAGE_BLIT);

   const bool blit = chain->blit.type == WSI_SWAPCHAIN_IMAGE_BLIT;
   VkResult result;
   const VkExternalMemoryHandleTypeFlags handle_types =
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

   /* proc_addr() returns NULL when the ICD does not expose
    * VK_ANDROID_external_memory_android_hardware_buffer.  Forced AHB bypasses
    * the capability probe, so reject that case here with a clean Vulkan error
    * before allocating an AHardwareBuffer or calling any callback.  This is an
    * error, not a silent SW fallback -- wsi_device->sw is untouched. */
   if (chain->wsi->GetAndroidHardwareBufferPropertiesANDROID == NULL ||
       chain->wsi->GetPhysicalDeviceImageFormatProperties2 == NULL) {
      WLOGE("wsi_configure_ahardware_buffer_image: driver lacks required AHB "
            "callbacks (GetAndroidHardwareBufferPropertiesANDROID=%s, "
            "GetPhysicalDeviceImageFormatProperties2=%s); "
            "forced AHB cannot be honoured",
            chain->wsi->GetAndroidHardwareBufferPropertiesANDROID ? "present" : "NULL",
            chain->wsi->GetPhysicalDeviceImageFormatProperties2 ? "present" : "NULL");
      return vk_errorf(NULL, VK_ERROR_EXTENSION_NOT_PRESENT,
                       "AHardwareBuffer Vulkan callbacks are not available");
   }

   result = wsi_configure_image(chain, pCreateInfo,
                                blit ? 0 : handle_types, info);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_configure_ahardware_buffer_image: "
            "wsi_configure_image failed (VkResult %d)", result);
      return result;
   }

   VkPhysicalDeviceExternalImageFormatInfo external_format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
      .pNext = NULL,
      .handleType = handle_types,
   };
   VkPhysicalDeviceImageFormatInfo2 format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
      .pNext = &external_format_info,
      .format = blit ? VK_FORMAT_R8G8B8A8_UNORM : info->create.format,
      .type = VK_IMAGE_TYPE_2D,
      .tiling = blit ? VK_IMAGE_TILING_LINEAR : info->create.tiling,
      .usage = blit ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : info->create.usage,
      .flags = blit ? 0u : info->create.flags,
   };
   VkAndroidHardwareBufferUsageANDROID ahardware_buffer_usage = {
      .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_USAGE_ANDROID,
      .pNext = NULL,
   };
   VkImageFormatProperties2 format_props = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
      .pNext = &ahardware_buffer_usage,
   };
   result = chain->wsi->GetPhysicalDeviceImageFormatProperties2(
      chain->wsi->pdevice, &format_info, &format_props);
   if (result != VK_SUCCESS) {
      WLOGE("wsi_configure_ahardware_buffer_image: "
            "GetPhysicalDeviceImageFormatProperties2 failed (VkResult %d)", result);
      return result;
   }

   info->ahardware_buffer_desc = vk_zalloc(&chain->alloc,
      sizeof(AHardwareBuffer_Desc), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!info->ahardware_buffer_desc) {
      WLOGE("wsi_configure_ahardware_buffer_image: "
            "vk_zalloc for AHardwareBuffer_Desc failed");
      wsi_destroy_image_info(chain, info);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }

   uint32_t format = blit ? AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
                          : to_ahardware_buffer_format(info->create.format);
   if (format == 0) {
      WLOGE("wsi_configure_ahardware_buffer_image: "
            "unsupported VkFormat %d (VkResult %d)",
            info->create.format, VK_ERROR_FORMAT_NOT_SUPPORTED);
      wsi_destroy_image_info(chain, info);
      return vk_errorf(NULL, VK_ERROR_FORMAT_NOT_SUPPORTED,
                       "AHardwareBuffer does not support VkFormat %d",
                       info->create.format);
   }

   *info->ahardware_buffer_desc = (AHardwareBuffer_Desc) {
      .width = pCreateInfo->imageExtent.width,
      .height = pCreateInfo->imageExtent.height,
      .layers = pCreateInfo->imageArrayLayers,
      .format = format,
      .usage = blit ? 0x333u :
               (ahardware_buffer_usage.androidHardwareBufferUsage |
                AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN),
   };
   if (info->ahardware_buffer_desc->usage & AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER)
      info->ahardware_buffer_desc->usage &= ~AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;

   WLOGE("wsi_configure_ahardware_buffer_image: AHB desc format=%u "
         "usage=%llu blit=%d",
         info->ahardware_buffer_desc->format,
         (unsigned long long)info->ahardware_buffer_desc->usage, blit);

   if (blit) {
      wsi_configure_image_blit_image(chain, info);
      info->create_mem = wsi_create_ahardware_buffer_blit_context;
   } else {
      info->create_mem = wsi_create_ahardware_buffer_image_mem;
   }
   return VK_SUCCESS;
}
