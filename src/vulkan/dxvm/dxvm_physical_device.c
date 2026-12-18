#include <math.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_trampolines.h"
#include "vk_alloc.h"
#include "vk_common_entrypoints.h"
#include "vk_dispatch_table.h"
#include "vk_extensions.h"
#include "vk_physical_device.h"
#include "vk_util.h"
#include "wsi_common.h"
#include "util/os_misc.h"

/* DXVK 1.10.3 works best with the real driver's feature set.  The DXVK 3.x
 * spoofing below changes D3D9 presentation behaviour, so keep those gaps
 * hidden from 1.10.3. */
static bool
dxvm_is_dxvk_1_10_3(const struct dxvm_physical_device *pdevice)
{
   const char *engine = pdevice->instance->vk.app_info.engine_name;
   return engine != NULL && strcmp(engine, "DXVK") == 0 &&
          pdevice->instance->vk.app_info.engine_version == 0x40a003;
}

static VkResult
dxvm_setup_device_extensions(struct dxvm_physical_device *pdevice) {
   struct vk_device_extension_table *exts = &pdevice->vk.supported_extensions;
   VkExtensionProperties pdevice_extensions[VK_DEVICE_EXTENSION_COUNT];
   uint32_t pdevice_extension_count = VK_DEVICE_EXTENSION_COUNT;
   VkResult result;

   result = pdevice->dispatch_table.EnumerateDeviceExtensionProperties(
      pdevice->dispatch_handle, NULL, &pdevice_extension_count, pdevice_extensions);

   if (result != VK_SUCCESS)
      return result;
   
   static bool has_already_logged_properties = false;
   if (!has_already_logged_properties) {
      // has_already_logged_properties = true;
      WLOGD("EnumerateDeviceExtensionProperties:");
      for (int i = 0; i < pdevice_extension_count; i++) {
         LOG_STRUCT(VkExtensionProperties, &pdevice_extensions[i]);
      }
   }

   *exts = dxvm_device_extensions;

   for (int i = 0; i < pdevice_extension_count; i++) {
      int idx;
      for (idx = 0; idx < VK_DEVICE_EXTENSION_COUNT; idx++) {
         if (strcmp(vk_device_extensions[idx].extensionName,
                     pdevice_extensions[i].extensionName) == 0)
            break;
      }

      if (idx >= VK_DEVICE_EXTENSION_COUNT)
         continue;

      if (dxvm_filter_extensions.extensions[idx])
         continue;

#ifdef ANDROID_STRICT
      /* vk_device_init() in the Mesa runtime rejects enabled extensions
       * missing from vk_android_allowed_device_extensions, so never
       * advertise downstream extensions the runtime would refuse at
       * device creation (e.g. VK_KHR_swapchain_maintenance1 /
       * VK_KHR_present_id2 from PanVK, hardcoded false in that table,
       * while the API-level-gated ones are covered by the SDK 37
       * build). This mirrors what such extensions look like on a
       * native downstream: apps simply never see or enable them. */
      if (!vk_android_allowed_device_extensions.extensions[idx])
         continue;
#endif

      pdevice->base_supported_extensions.extensions[idx] =
         exts->extensions[idx] = true;
   }

   /* DXVK 1.10.3 does not gate on VK_EXT_depth_clip_enable, and the original
    * wrapper does not advertise it.  Exposing it makes D3D11 take our
    * depth-clip emulation path, which hangs Mali's pipeline compiler. */
   if (dxvm_is_dxvk_1_10_3(pdevice))
      exts->EXT_depth_clip_enable = false;

   /* KHR_present_wait is a known trip hazard on the Mali blob: DXVK 2.x/3.x
    * call vkWaitForPresentKHR unconditionally once the extension is visible
    * and that path faults natively, plus some drivers misreport timeline
    * semaphore support anyway.  Disable it by default; set NO_PRESENT_WAIT=0
    * to advertise it again. */
   exts->KHR_present_wait = exts->KHR_timeline_semaphore;
   if (check_flag("NO_PRESENT_WAIT", true)) {
      if (exts->KHR_present_wait) {
         WLOG("Disabling KHR_present_wait (default; set NO_PRESENT_WAIT=0 to enable)");
         exts->KHR_present_wait = false;
      }
   }

   // Needed by dxvk
   exts->EXT_transform_feedback = true;
   exts->EXT_host_query_reset = true;
   exts->EXT_custom_border_color = true;
   if (!dxvm_is_dxvk_1_10_3(pdevice) && !CHECK_FLAG("DXVM_NO_DEPTH_CLIP_ENABLE"))
      exts->EXT_depth_clip_enable = true;
   exts->EXT_robustness2 = pdevice->base_supported_extensions.EXT_robustness2;
   exts->KHR_robustness2 = pdevice->base_supported_extensions.KHR_robustness2;
   if (pdevice->driver == DXVM_DRIVER_PANVK) {
      exts->EXT_robustness2 = pdevice->base_supported_extensions.EXT_robustness2;
      exts->KHR_robustness2 = pdevice->base_supported_extensions.KHR_robustness2;
   } else {
      exts->EXT_robustness2 = true;
   }
   /* The Mali blob does not expose VK_EXT_vertex_attribute_divisor, but
    * vkd3d-proton refuses device creation without it. Present it and
    * report divisor features; instance-rate bindings then advance one
    * element per instance on this driver, which covers divisor 1.
    * DXVM_NO_VERTEX_DIVISOR=1 hides it again for diagnostics. */
   exts->EXT_vertex_attribute_divisor = !CHECK_FLAG("DXVM_NO_VERTEX_DIVISOR");
   /* VK_KHR_push_descriptor is likewise absent from the Mali blob, but
    * vkd3d-proton refuses device creation without it. Present it and
    * emulate vkCmdPushDescriptorSetKHR in vkGetDeviceProcAddr.
    * DXVM_NO_PUSH_DESCRIPTOR=1 hides it again for diagnostics. */
   exts->KHR_push_descriptor = !CHECK_FLAG("DXVM_NO_PUSH_DESCRIPTOR");
   exts->KHR_maintenance5 = true;
   exts->KHR_maintenance6 = true;
   /* DXVK 2.7.1 refuses the adapter outright ("Device does not support
    * required feature 'khrPipelineLibrary'") when VK_KHR_pipeline_library
    * is not enumerated, even with dxvk.enableGraphicsPipelineLibrary=False:
    * the extension is a hard requirement in its device feature list,
    * while actual GPL use is gated separately on the
    * VK_EXT_graphics_pipeline_library feature. Advertise only the KHR
    * extension, and keep it out of base_supported_extensions (set above
    * only from downstream enumeration) so the device-create filter never
    * forwards it to the Mali blob. The EXT feature stays hidden, which
    * keeps DXVK on the classic pipeline path. DXVM_NO_PIPELINE_LIBRARY=1
    * hides it again for diagnostics. */
   exts->KHR_pipeline_library = !CHECK_FLAG("DXVM_NO_PIPELINE_LIBRARY");
   if (CHECK_FLAG("DXVM_NO_DEPTH_CLIP_ENABLE")) {
      exts->EXT_depth_clip_enable = false;
      WLOG("DXVM_NO_DEPTH_CLIP_ENABLE: hiding VK_EXT_depth_clip_enable");
   }
   if (CHECK_FLAG("DXVM_NO_MAINTENANCE5")) {
      exts->KHR_maintenance5 = false;
      exts->KHR_maintenance6 = false;
      WLOG("DXVM_NO_MAINTENANCE5: hiding VK_KHR_maintenance5/6");
   }
   /* VK_KHR_maintenance6 is faked. DXVK 3.1.1 hard-requires it (it refuses the
    * device otherwise: "Device does not support required feature
    * 'maintenance6'"), so keep it advertised and emulate its commands in
    * vkGetDeviceProcAddr. DXVM_NO_MAINTENANCE6=1 hides it for diagnostics. */
   if (CHECK_FLAG("DXVM_NO_MAINTENANCE6")) {
      exts->KHR_maintenance6 = false;
      WLOG("DXVM_NO_MAINTENANCE6: hiding VK_KHR_maintenance6");
   }
   if (CHECK_FLAG("DXVM_NO_INCREMENTAL_PRESENT")) {
      exts->KHR_incremental_present = false;
      WLOG("DXVM_NO_INCREMENTAL_PRESENT: hiding VK_KHR_incremental_present");
   }
   if (CHECK_FLAG("DXVM_NO_SWAPCHAIN_MAINTENANCE1")) {
      exts->EXT_swapchain_maintenance1 = false;
      exts->KHR_present_id = false;
      WLOG("DXVM_NO_SWAPCHAIN_MAINTENANCE1: hiding swapchain maintenance1 and present_id");
   }
   // DEBUG: Disable VK_KHR_external_memory_fd to avoid dxvk assuming it has VK_KHR_external_memory_win32
   // exts->KHR_external_memory_fd = false;

   return VK_SUCCESS;
}

static void
dxvm_apply_device_extension_blacklist(struct dxvm_physical_device *physical_device) {
   char *blacklist = getenv("DXVM_EXTENSION_BLACKLIST");
   if (!blacklist)
      return;
   char *extension = strtok(blacklist, ",");
   while (extension != NULL) {
      for (int i = 0; i < VK_DEVICE_EXTENSION_COUNT; i++) {
         if (strstr(extension, vk_device_extensions[i].extensionName)) {
            physical_device->vk.supported_extensions.extensions[i] = false;
         }
      }
      extension = strtok(NULL, ",");
   }
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
dxvm_wsi_proc_addr(VkPhysicalDevice physicalDevice, const char *pName)
{
   VK_FROM_HANDLE(vk_physical_device, pdevice, physicalDevice);
   return vk_instance_get_proc_addr_unchecked(pdevice->instance, pName);
}

/* Ask the driver directly (not through DXVM's emulated entrypoints) whether it
 * can import the BGRA8 AHardwareBuffer format used by the swapchain. */
static bool
dxvm_ahb_importable(const struct dxvm_physical_device *pdevice)
{
   /* The ICD may not expose GetPhysicalDeviceImageFormatProperties2 at all.
    * Never call through a NULL dispatch pointer: report "not importable" with
    * a diagnostic so the caller can fail cleanly instead of crashing. */
   if (pdevice->dispatch_table.GetPhysicalDeviceImageFormatProperties2 == NULL) {
      WLOGE("dxvm_ahb_importable: "
            "GetPhysicalDeviceImageFormatProperties2 is unavailable");
      return false;
   }

   VkPhysicalDeviceExternalImageFormatInfo external_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
      .handleType =
         VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
   };
   VkPhysicalDeviceImageFormatInfo2 format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
      .pNext = &external_info,
      .format = VK_FORMAT_B8G8R8A8_UNORM,
      .type = VK_IMAGE_TYPE_2D,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
   };
   VkExternalImageFormatProperties external_props = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
   };
   VkImageFormatProperties2 format_props = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
      .pNext = &external_props,
   };

   VkResult result =
      pdevice->dispatch_table.GetPhysicalDeviceImageFormatProperties2(
         pdevice->dispatch_handle, &format_info, &format_props);
   const bool importable =
      result == VK_SUCCESS &&
      (external_props.externalMemoryProperties.externalMemoryFeatures &
       VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) != 0;

   WLOG("AHardwareBuffer BGRA8 import %s: "
        "GetPhysicalDeviceImageFormatProperties2 result=%d, features=0x%x",
        importable ? "supported" : "unsupported", result,
        external_props.externalMemoryProperties.externalMemoryFeatures);
   return importable;
}

/* Ask the driver directly whether it can export the BGRA8 swapchain format as
 * a dma-buf.  This is diagnostic only: a false result does not block physical
 * device enumeration or swapchain creation. */
static bool
dxvm_dmabuf_exportable(const struct dxvm_physical_device *pdevice)
{
   if (pdevice->dispatch_table.GetPhysicalDeviceImageFormatProperties2 == NULL) {
      WLOGE("dxvm_dmabuf_exportable: "
            "GetPhysicalDeviceImageFormatProperties2 is unavailable");
      return false;
   }

   VkPhysicalDeviceExternalImageFormatInfo external_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
      .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
   };
   VkPhysicalDeviceImageFormatInfo2 format_info = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
      .pNext = &external_info,
      .format = VK_FORMAT_B8G8R8A8_UNORM,
      .type = VK_IMAGE_TYPE_2D,
      .tiling = VK_IMAGE_TILING_LINEAR,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
   };
   VkExternalImageFormatProperties external_props = {
      .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
   };
   VkImageFormatProperties2 format_props = {
      .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
      .pNext = &external_props,
   };

   VkResult result =
      pdevice->dispatch_table.GetPhysicalDeviceImageFormatProperties2(
         pdevice->dispatch_handle, &format_info, &format_props);
   const bool exportable =
      result == VK_SUCCESS &&
      (external_props.externalMemoryProperties.externalMemoryFeatures &
       VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) != 0;

   if (exportable) {
      WLOG("dma-buf BGRA8 export supported: "
           "GetPhysicalDeviceImageFormatProperties2 result=%d, features=0x%x",
           result, external_props.externalMemoryProperties.externalMemoryFeatures);
   } else {
      WLOGE("dma-buf BGRA8 export unsupported: "
            "GetPhysicalDeviceImageFormatProperties2 result=%d, features=0x%x",
            result, external_props.externalMemoryProperties.externalMemoryFeatures);
   }
   return exportable;
}

VkResult enumerate_physical_device(struct vk_instance *_instance)
{
   struct dxvm_instance *instance = (struct dxvm_instance *)_instance;
   VkPhysicalDevice physical_devices[16];
   uint32_t physical_device_count = 16;
   VkResult result;

   result = instance->dispatch_table.EnumeratePhysicalDevices(
      instance->dispatch_handle, &physical_device_count, physical_devices);

   if (result != VK_SUCCESS)
      return result;

   for (int i = 0; i < physical_device_count; i++) {
      PFN_vkGetInstanceProcAddr get_instance_proc_addr;
      struct dxvm_physical_device *pdevice;

      pdevice = vk_zalloc(&_instance->alloc, sizeof(*pdevice), 8,
                          VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);
      if (!pdevice)
         return VK_ERROR_OUT_OF_HOST_MEMORY;

      struct vk_physical_device_dispatch_table dispatch_table;
      vk_physical_device_dispatch_table_from_entrypoints(
         &dispatch_table, &dxvm_physical_device_entrypoints, true);
      vk_physical_device_dispatch_table_from_entrypoints(
         &dispatch_table, &wsi_physical_device_entrypoints, false);
      vk_physical_device_dispatch_table_from_entrypoints(
         &dispatch_table, &dxvm_physical_device_trampolines, false);

      result = vk_physical_device_init(&pdevice->vk,
                                       &instance->vk,
                                       NULL, NULL, NULL,
                                       &dispatch_table);
      if (result != VK_SUCCESS) {
         vk_free(&_instance->alloc, pdevice);
         return result;
      }

      pdevice->instance = instance;
      pdevice->dispatch_handle = physical_devices[i];
      get_instance_proc_addr = instance->dispatch_table.GetInstanceProcAddr;

      vk_physical_device_dispatch_table_load(&pdevice->dispatch_table,
                                             get_instance_proc_addr,
                                             instance->dispatch_handle);

      dxvm_setup_device_extensions(pdevice);
      dxvm_apply_device_extension_blacklist(pdevice);
      dxvm_setup_device_features(pdevice);

      struct vk_features *supported_features = &pdevice->vk.supported_features;
      pdevice->base_supported_features = *supported_features;
      const bool old_dxvk = dxvm_is_dxvk_1_10_3(pdevice);

      supported_features->geometryShader = true;
      supported_features->presentId = !CHECK_FLAG("DXVM_NO_SWAPCHAIN_MAINTENANCE1");
      supported_features->multiViewport = true;
      supported_features->depthClamp = true;
      supported_features->depthBiasClamp = true;
      supported_features->memoryMapPlaced = true;
      supported_features->memoryUnmapReserve = true;
      supported_features->textureCompressionBC =
         pdevice->driver == DXVM_DRIVER_PANVK
            ? pdevice->base_supported_features.textureCompressionBC
            : true;
      supported_features->fillModeNonSolid = true;
      supported_features->shaderClipDistance = true;
      supported_features->shaderCullDistance = true;
      supported_features->presentWait = supported_features->timelineSemaphore &&
                                        !check_flag("NO_PRESENT_WAIT", true);
      supported_features->swapchainMaintenance1 = !CHECK_FLAG("DXVM_NO_SWAPCHAIN_MAINTENANCE1");
      supported_features->imageCompressionControlSwapchain = false;

      // dxvk extension features support
      supported_features->geometryStreams = true;
      supported_features->transformFeedback = true;
      supported_features->hostQueryReset = true;
      supported_features->customBorderColors = true;
      supported_features->customBorderColorWithoutFormat = true;
      supported_features->dualSrcBlend = true; // Missing on G715 r38p1
      supported_features->logicOp = !CHECK_FLAG("DXVM_NO_LOGICOP"); /* diag: match original wrapper */
      supported_features->multiDrawIndirect = true; // Missing on G57 r32p1
      if (!old_dxvk) {
         supported_features->vertexPipelineStoresAndAtomics = true; // Missing on G57 r32p1
         supported_features->maintenance5 = true;
         supported_features->maintenance6 = true;
         supported_features->depthClipEnable = true;
         if (pdevice->driver != DXVM_DRIVER_PANVK) {
            supported_features->robustBufferAccess2 = true;
            supported_features->robustImageAccess2 =
               supported_features->robustImageAccess2 || supported_features->robustBufferAccess;
            supported_features->nullDescriptor = true;
         }
         supported_features->vertexAttributeInstanceRateDivisor = true;
         supported_features->vertexAttributeInstanceRateZeroDivisor = true;
      }
      // supported_features->variableMultisampleRate = true; // Missing on G57 r32p1

      /* Native sync types must be installed before wsi_device_init: it
       * queries GetPhysicalDeviceExternalSemaphoreProperties, which now
       * answers from this list. */
      pdevice->vk.supported_sync_types = dxvm_supported_sync_types;

      result = wsi_device_init(&pdevice->wsi_device,
                               dxvm_physical_device_to_handle(pdevice),
                               dxvm_wsi_proc_addr, &_instance->alloc, -1,
                               NULL, &(struct wsi_device_options){});
      if (result != VK_SUCCESS) {
         vk_physical_device_finish(&pdevice->vk);
         vk_free(&_instance->alloc, pdevice);
         return result;
      }
      pdevice->vk.wsi_device = &pdevice->wsi_device;
      pdevice->wsi_device.force_bgra8_unorm_first = true;
      if (instance->force_dmabuf)
         dxvm_dmabuf_exportable(pdevice);
      pdevice->wsi_device.force_x11_xsync_fence = instance->force_dmabuf;
      /* AHB is the native present path; never silently drop to SW when it is
       * unavailable.  Forced AHB skips the probe and fails at swapchain
       * creation with a Vulkan error if the driver cannot import it.
       * DXVM_WSI_DMABUF=1 selects the standard DRM path instead. */
      pdevice->wsi_device.wants_ahardware_buffer =
         !instance->force_dmabuf &&
         (instance->force_ahb || dxvm_ahb_importable(pdevice));

      pdevice->driver_properties = (VkPhysicalDeviceDriverProperties) {
         .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
      };
      pdevice->properties2 = (VkPhysicalDeviceProperties2) {
         .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
         .pNext = &pdevice->driver_properties,
      };

      WPDEVICE.GetPhysicalDeviceProperties2(
         (VkPhysicalDevice) pdevice, &pdevice->properties2);
      

      /* Runtime driver detection.  The Mali blob and PanVK need different
       * emulation paths (notably the BCn decoders and shader rewrites). */
      const char *driver_name = pdevice->driver_properties.driverName;
      if (driver_name && strstr(driver_name, "Mali"))
         pdevice->driver = DXVM_DRIVER_MALI;
      else if (driver_name && (strstr(driver_name, "PanVK") ||
                               pdevice->driver_properties.driverID == VK_DRIVER_ID_MESA_PANVK))
         pdevice->driver = DXVM_DRIVER_PANVK;
      else
         pdevice->driver = DXVM_DRIVER_OTHER;
      WLOG("DXVM driver path: %s (id=%d)",
           pdevice->driver == DXVM_DRIVER_MALI ? "Mali blob" :
           pdevice->driver == DXVM_DRIVER_PANVK ? "PanVK" : "generic",
           pdevice->driver_properties.driverID);

      WPDEVICE.GetPhysicalDeviceMemoryProperties(
         (VkPhysicalDevice) pdevice, &pdevice->memory_properties);
      
      WLOGD("GetPhysicalDeviceProperties2:");
      LOG_STRUCT(VkPhysicalDeviceProperties2, &pdevice->properties2);
      WLOGD("GetPhysicalDeviceMemoryProperties:");
      LOG_STRUCT(VkPhysicalDeviceMemoryProperties, &pdevice->memory_properties);
      
      const char *app_name = instance->vk.app_info.app_name
         ? instance->vk.app_info.app_name : "wrapper";

      bool is_dxvk = (instance->vk.app_info.engine_name != NULL) && (strcmp(instance->vk.app_info.engine_name, "DXVK") == 0);
      if (!is_dxvk) WLOGE("WARNING: this wrapper may not be compatible for non-dxvk game engines, use at your own risks");

#define DXVK(a, b, c) (a * 0x400000 + b * 0x1000 + c);
      bool is_dxvk_2_plus = is_dxvk && instance->vk.app_info.engine_version >= DXVK(2, 0, 0);

      WLOGD("AppInfo: app_name = %s, engine_name = %s, engine_version = %x",
         instance->vk.app_info.app_name ? instance->vk.app_info.app_name : "(unknown)",
         instance->vk.app_info.engine_name ? instance->vk.app_info.engine_name : "(unknown)",
         instance->vk.app_info.engine_version);
      WLOGD("DriverInfo: driver_id = %d, driver_name = %s, driver_info = %s",
         pdevice->driver_properties.driverID,
         pdevice->driver_properties.driverName,
         pdevice->driver_properties.driverInfo);

      if (pdevice->driver_properties.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY &&
          pdevice->properties2.properties.driverVersion > VK_MAKE_VERSION(512, 744, 0) &&
          strstr(app_name, "clvk")) {
         /* HACK: Fixed clvk not working on qualcomm proprietary driver. */
         supported_features->globalPriorityQuery = false;
      }

      if (pdevice->driver_properties.driverID == VK_DRIVER_ID_ARM_PROPRIETARY
            && pdevice->vk.supported_extensions.EXT_extended_dynamic_state
            && !is_dxvk_2_plus) {
         WLOG("Disabling VK_EXT_extended_dynamic_state on Mali proprietary drivers");
         pdevice->vk.supported_extensions.EXT_extended_dynamic_state = false;
         pdevice->vk.supported_extensions.EXT_extended_dynamic_state2 = false;
         pdevice->vk.supported_extensions.EXT_extended_dynamic_state3 = false;
      }

      if (pdevice->driver_properties.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY) {
         WLOG("Disabling VK_KHR_shader_float_controls on Qualcom proprietary drivers");
         pdevice->vk.supported_extensions.KHR_shader_float_controls = false;
      }

      pdevice->dma_heap_fd = open("/dev/dma_heap/system", O_RDONLY);
      if (pdevice->dma_heap_fd < 0)
         pdevice->dma_heap_fd = open("/dev/ion", O_RDONLY);

      // Check for BC1 and BC4 support on Xclipse devices
      WPDEVICE.GetPhysicalDeviceFormatProperties((VkPhysicalDevice) pdevice, VK_FORMAT_BC1_RGB_UNORM_BLOCK, &pdevice->bc1_format_properties);
      WLOGD("bc1 support:");
      LOG_STRUCT(VkFormatProperties, &pdevice->bc1_format_properties);
      WPDEVICE.GetPhysicalDeviceFormatProperties((VkPhysicalDevice) pdevice, VK_FORMAT_BC4_UNORM_BLOCK, &pdevice->bc4_format_properties);
      WLOGD("bc4 support:");
      LOG_STRUCT(VkFormatProperties, &pdevice->bc4_format_properties);

      pdevice->needs_bc1_emulation = !pdevice->base_supported_features.textureCompressionBC && !has_bc1_support(pdevice);
      pdevice->needs_bc4_emulation = !pdevice->base_supported_features.textureCompressionBC && !has_bc4_support(pdevice);

      if (CHECK_FLAG("FORCE_BCN_EMULATION")) {
         if (pdevice->base_supported_features.textureCompressionBC) {
            WLOG("Forcing BCn emulation (disable by setting FORCE_BCN_EMULATION=0)");
            pdevice->base_supported_features.textureCompressionBC = false;
         }
         pdevice->needs_bc1_emulation = true;
         pdevice->needs_bc4_emulation = true;
      }

      if (CHECK_FLAG("NO_BCN_EMULATION")) {
         WLOG("Disabling BCn emulation (disable by setting NO_BCN_EMULATION=0)");
         pdevice->needs_bc1_emulation = false;
         pdevice->needs_bc4_emulation = false;
      }


      WLOGM("DXVM-MODE needs_bc1=%d needs_bc4=%d bcFeature=%d bcnLegacy=%d",
            pdevice->needs_bc1_emulation ? 1 : 0,
            pdevice->needs_bc4_emulation ? 1 : 0,
            pdevice->vk.supported_features.textureCompressionBC ? 1 : 0,
            CHECK_FLAG("DXVM_BCN_LEGACY") ? 1 : 0);

      if (CHECK_FLAG("NO_BC123_EMULATION")) {
         WLOG("Disabling BC123 emulation (disable by setting NO_BC123_EMULATION=0)");
         pdevice->needs_bc1_emulation = false;
      }

      list_addtail(&pdevice->vk.link, &_instance->physical_devices.list);
   }

   return VK_SUCCESS;
}

void destroy_physical_device(struct vk_physical_device *pdevice) {
   VK_FROM_HANDLE(dxvm_physical_device, wpdevice,
                  vk_physical_device_to_handle(pdevice));
   if (wpdevice->dma_heap_fd != -1)
      close(wpdevice->dma_heap_fd);
   wsi_device_finish(pdevice->wsi_device, &pdevice->instance->alloc);
   vk_physical_device_finish(pdevice);
   vk_free(&pdevice->instance->alloc, pdevice);
}

DXVM_EnumerateDeviceExtensionProperties(VkPhysicalDevice physicalDevice,
                                           const char* pLayerName,
                                           uint32_t* pPropertyCount,
                                           VkExtensionProperties* pProperties)
{
   if (pLayerName != NULL)
      return VK_ERROR_LAYER_NOT_PRESENT;

   /* Same rationale as the instance override: Mesa's shared helper applies
    * vk_android_allowed_device_extensions under ANDROID_STRICT. DXVM is a
    * Wine/WineVulkan wrapper and must expose every extension it emulates --
    * notably VK_EXT_depth_clip_enable, which DXVK 3.x requires before it will
    * accept the adapter. */
   VK_FROM_HANDLE(vk_physical_device, pdevice, physicalDevice);
   VK_OUTARRAY_MAKE_TYPED(VkExtensionProperties, out, pProperties, pPropertyCount);

   for (int i = 0; i < VK_DEVICE_EXTENSION_COUNT; i++) {
      if (!pdevice->supported_extensions.extensions[i])
         continue;

      vk_outarray_append_typed(VkExtensionProperties, &out, prop) {
         *prop = vk_device_extensions[i];
      }
   }

   /* The Mali blob exposes descriptor indexing only under its EXT
    * name, and this Mesa extension table has no KHR entry for it.
    * vkd3d-proton gates its descriptor-indexing queries (and the
    * bindless heap init built on them) on the KHR name appearing in
    * enumeration, so present it alongside whenever the EXT form is
    * supported. The backing features and limits are spoofed in the
    * Features2/Properties2 handlers under the same gate. */
   if (!CHECK_FLAG("DXVM_NO_DESCRIPTOR_INDEXING_SPOOF") &&
       pdevice->supported_extensions.EXT_descriptor_indexing) {
      vk_outarray_append_typed(VkExtensionProperties, &out, prop) {
         memset(prop, 0, sizeof(*prop));
         strncpy(prop->extensionName, "VK_KHR_descriptor_indexing",
                 VK_MAX_EXTENSION_NAME_SIZE - 1);
         prop->specVersion = 2;
      }
   }

   return vk_outarray_status(&out);
}

/* vk_common_GetPhysicalDeviceFeatures*() query the underlying ICD directly,
 * so the flags spoofed in pdevice->vk.supported_features would otherwise never
 * reach the app (this is why Zink still sees fillModeNonSolid=false).  Force
 * the core features DXVM advertises on top of the raw driver answer. */
static void
dxvm_spoof_core_features(struct dxvm_physical_device *pdevice,
                         VkPhysicalDeviceFeatures *features)
{
   const struct vk_features *supported = &pdevice->vk.supported_features;
#define DXVM_SPOOF_CORE(name) \
   if (supported->name) features->name = VK_TRUE
   DXVM_SPOOF_CORE(geometryShader);
   if (!CHECK_FLAG("DXVM_NO_LOGICOP")) DXVM_SPOOF_CORE(logicOp);
   DXVM_SPOOF_CORE(fillModeNonSolid);
   DXVM_SPOOF_CORE(multiViewport);
   DXVM_SPOOF_CORE(depthClamp);
   DXVM_SPOOF_CORE(depthBiasClamp);
   DXVM_SPOOF_CORE(dualSrcBlend);
   DXVM_SPOOF_CORE(vertexPipelineStoresAndAtomics);
   DXVM_SPOOF_CORE(multiDrawIndirect);
   DXVM_SPOOF_CORE(textureCompressionBC);
   DXVM_SPOOF_CORE(shaderClipDistance);
   DXVM_SPOOF_CORE(shaderCullDistance);
#undef DXVM_SPOOF_CORE
}

/* Legacy vkGetPhysicalDeviceProperties bypasses the Properties2 handler
 * below (mesa's vk_common forwards it straight to the downstream
 * dispatch), so apps using the legacy query saw the raw driver limits
 * and bare device name while Properties2 callers saw the spoofed ones
 * (device-proven: clip_cull/multi_viewport gates failed on limits=0
 * while the spoofed features read true). Apply the identical spoof on
 * both paths through this single helper. */
static void
dxvm_spoof_core_properties(VkPhysicalDeviceProperties *props)
{
   char dxvm_name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
   const char *prefix = CHECK_FLAG("DXVM_ORIGINAL_BRAND") ? "Wrapper" : "DXVM";
   snprintf(dxvm_name, sizeof(dxvm_name), "%s(%s) %s", prefix,
            props->deviceName, DXVM_BRAND_VERSION);
   memcpy(props->deviceName, dxvm_name, sizeof(dxvm_name));

   /* DXVK 3.x probes these limits. DXVM clamps the viewport count at
    * command time and approximates dual-source blending, so advertise
    * the values the app needs to get past device creation. Clip/cull
    * distances are emulated (needs_clip_distance_emulation), so
    * advertise the D3D11-sized limits the spoofed features already
    * promise; DXVM_NO_CLIP_CULL_SPOOF=1 restores the raw values. */
   if (props->limits.maxViewports < 16)
      props->limits.maxViewports = 16;
   if (props->limits.maxFragmentDualSrcAttachments < 1)
      props->limits.maxFragmentDualSrcAttachments = 1;
   if (!CHECK_FLAG("DXVM_NO_CLIP_CULL_SPOOF")) {
      if (props->limits.maxClipDistances < 8)
         props->limits.maxClipDistances = 8;
      if (props->limits.maxCullDistances < 8)
         props->limits.maxCullDistances = 8;
      if (props->limits.maxCombinedClipAndCullDistances < 8)
         props->limits.maxCombinedClipAndCullDistances = 8;
   }
}

DXVM_GetPhysicalDeviceFeatures(VkPhysicalDevice physicalDevice,
                                  VkPhysicalDeviceFeatures* pFeatures)
{
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   vk_common_GetPhysicalDeviceFeatures(physicalDevice, pFeatures);
   dxvm_spoof_core_features(pdevice, pFeatures);
}

DXVM_GetPhysicalDeviceFeatures2(VkPhysicalDevice physicalDevice,
                                   VkPhysicalDeviceFeatures2* pFeatures) {
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   {
      static uint32_t feat2_logged;
      if (CHECK_FLAG("DXVM_DX12_DIAG") && feat2_logged < 30) {
         feat2_logged++;
         const VkBaseInStructure *chain = pFeatures ? pFeatures->pNext : NULL;
         char buf[512];
         int pos = snprintf(buf, sizeof(buf), "DX12CHAIN features2 call=%u total=%d:", feat2_logged, 0);
         int total = 0;
         for (const VkBaseInStructure *n = chain; n && total < 40; n = n->pNext) {
            total++;
            if (pos < (int) sizeof(buf) - 16)
               pos += snprintf(buf + pos, sizeof(buf) - pos, " %d", (int) n->sType);
         }
         snprintf(buf + pos, sizeof(buf) - pos, " (counted %d)", total);
         WLOGE("%s", buf);
      }
   }
   vk_common_GetPhysicalDeviceFeatures2(physicalDevice, pFeatures);
   dxvm_spoof_core_features(pdevice, &pFeatures->features);
   const bool old_dxvk = dxvm_is_dxvk_1_10_3(pdevice);
   // Fake select dxvk 1.10.3 mandatory features
   vk_foreach_struct(_stype, pnext, pFeatures->pNext) {
      switch (((const VkBaseInStructure *) pnext)->sType) {
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT:
         {
            VkPhysicalDeviceTransformFeedbackFeaturesEXT *extTransformFeedback =
                (VkPhysicalDeviceTransformFeedbackFeaturesEXT*) pnext;
            extTransformFeedback->transformFeedback = true;
            extTransformFeedback->geometryStreams = true;
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT:
         {
            VkPhysicalDeviceCustomBorderColorFeaturesEXT *extCustomBorderColor =
                (VkPhysicalDeviceCustomBorderColorFeaturesEXT*) pnext;
            extCustomBorderColor->customBorderColors = VK_TRUE;
            extCustomBorderColor->customBorderColorWithoutFormat = VK_TRUE;
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES_EXT:
         {
            VkPhysicalDeviceHostQueryResetFeaturesEXT *extHostQueryReset =
                (VkPhysicalDeviceHostQueryResetFeaturesEXT*) pnext;
            extHostQueryReset->hostQueryReset = VK_TRUE;
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT:
         {
            if (!old_dxvk && !CHECK_FLAG("DXVM_NO_DEPTH_CLIP_ENABLE")) {
               VkPhysicalDeviceDepthClipEnableFeaturesEXT *features =
                  (VkPhysicalDeviceDepthClipEnableFeaturesEXT *) pnext;
               features->depthClipEnable = VK_TRUE;
            }
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT:
         {
            if (!old_dxvk) {
               VkPhysicalDeviceRobustness2FeaturesEXT *features =
                  (VkPhysicalDeviceRobustness2FeaturesEXT *) pnext;
               features->robustBufferAccess2 = VK_TRUE;
               features->robustImageAccess2 = VK_TRUE;
               features->nullDescriptor = VK_TRUE;
            }
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
         {
            if (!old_dxvk && !CHECK_FLAG("DXVM_NO_DESCRIPTOR_INDEXING_SPOOF")) {
               VkPhysicalDeviceVulkan12Features *features =
                  (VkPhysicalDeviceVulkan12Features *) pnext;
               features->descriptorIndexing = VK_TRUE;
               features->shaderInputAttachmentArrayDynamicIndexing = VK_TRUE;
               features->shaderUniformTexelBufferArrayDynamicIndexing = VK_TRUE;
               features->shaderStorageTexelBufferArrayDynamicIndexing = VK_TRUE;
               features->shaderUniformBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
               features->shaderInputAttachmentArrayNonUniformIndexing = VK_TRUE;
               features->shaderUniformTexelBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageTexelBufferArrayNonUniformIndexing = VK_TRUE;
               features->descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingUniformTexelBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageTexelBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
               features->descriptorBindingPartiallyBound = VK_TRUE;
               features->descriptorBindingVariableDescriptorCount = VK_TRUE;
               features->runtimeDescriptorArray = VK_TRUE;
            }
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES:
         {
            if (!old_dxvk && !CHECK_FLAG("DXVM_NO_DESCRIPTOR_INDEXING_SPOOF")) {
               VkPhysicalDeviceDescriptorIndexingFeatures *features =
                  (VkPhysicalDeviceDescriptorIndexingFeatures *) pnext;
               features->shaderInputAttachmentArrayDynamicIndexing = VK_TRUE;
               features->shaderUniformTexelBufferArrayDynamicIndexing = VK_TRUE;
               features->shaderStorageTexelBufferArrayDynamicIndexing = VK_TRUE;
               features->shaderUniformBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
               features->shaderInputAttachmentArrayNonUniformIndexing = VK_TRUE;
               features->shaderUniformTexelBufferArrayNonUniformIndexing = VK_TRUE;
               features->shaderStorageTexelBufferArrayNonUniformIndexing = VK_TRUE;
               features->descriptorBindingUniformBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingUniformTexelBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingStorageTexelBufferUpdateAfterBind = VK_TRUE;
               features->descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
               features->descriptorBindingPartiallyBound = VK_TRUE;
               features->descriptorBindingVariableDescriptorCount = VK_TRUE;
               features->runtimeDescriptorArray = VK_TRUE;
            }
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT:
         {
            if (!old_dxvk && !CHECK_FLAG("DXVM_NO_VERTEX_DIVISOR")) {
               VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT *features =
                  (VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT *) pnext;
               features->vertexAttributeInstanceRateDivisor = VK_TRUE;
               features->vertexAttributeInstanceRateZeroDivisor = VK_TRUE;
            }
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR:
         {
            VkPhysicalDeviceMaintenance5FeaturesKHR *features =
               (VkPhysicalDeviceMaintenance5FeaturesKHR *) pnext;
            features->maintenance5 = !CHECK_FLAG("DXVM_NO_MAINTENANCE5");
            break;
         }
         case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR:
         {
            VkPhysicalDeviceMaintenance6FeaturesKHR *features =
               (VkPhysicalDeviceMaintenance6FeaturesKHR *) pnext;
            features->maintenance6 = !CHECK_FLAG("DXVM_NO_MAINTENANCE5") &&
                                     !CHECK_FLAG("DXVM_NO_MAINTENANCE6");
            break;
         }
         default:
            break;
      }
   }
}

/* Legacy query path: identical spoofing to Properties2 via the shared
 * helper. Without this entrypoint the legacy call reaches the
 * downstream dispatch directly and exposes raw limits and the bare
 * driver name. */
DXVM_GetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice,
                                   VkPhysicalDeviceProperties* pProperties)
{
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   vk_common_GetPhysicalDeviceProperties(physicalDevice, pProperties);
   dxvm_spoof_core_properties(pProperties);
   if (pdevice->driver == DXVM_DRIVER_PANVK)
      pProperties->apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 255);
}

DXVM_GetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice,
                                     VkPhysicalDeviceProperties2* pProperties)
{
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   {
      static uint32_t prop2_logged;
      if (CHECK_FLAG("DXVM_DX12_DIAG") && prop2_logged < 30) {
         prop2_logged++;
         const VkBaseInStructure *chain = pProperties ? pProperties->pNext : NULL;
         char buf[512];
         int pos = snprintf(buf, sizeof(buf), "DX12CHAIN properties2 call=%u total=%d:", prop2_logged, 0);
         int total = 0;
         for (const VkBaseInStructure *n = chain; n && total < 40; n = n->pNext) {
            total++;
            if (pos < (int) sizeof(buf) - 16)
               pos += snprintf(buf + pos, sizeof(buf) - pos, " %d", (int) n->sType);
         }
         snprintf(buf + pos, sizeof(buf) - pos, " (counted %d)", total);
         WLOGE("%s", buf);
      }
   }
   pdevice->dispatch_table.GetPhysicalDeviceProperties2(
      pdevice->dispatch_handle, pProperties);

   /* Identify this ICD as DXVM(<GPU>) and raise the DXVK-probed limits;
    * the legacy Properties query applies the same helper below. */
   dxvm_spoof_core_properties(&pProperties->properties);
   if (pdevice->driver == DXVM_DRIVER_PANVK)
      pProperties->properties.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 255);

   vk_foreach_struct(_stype, prop, pProperties->pNext) {
      switch (((const VkBaseInStructure *) prop)->sType) {
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT:
      {
         VkPhysicalDeviceMapMemoryPlacedPropertiesEXT *placed_prop =
               (VkPhysicalDeviceMapMemoryPlacedPropertiesEXT *)prop;
         uint64_t os_page_size;
         os_get_page_size(&os_page_size);
         placed_prop->minPlacedMemoryMapAlignment = os_page_size;
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES:
      {
         VkPhysicalDeviceDescriptorIndexingProperties *idx =
            (VkPhysicalDeviceDescriptorIndexingProperties *) prop;
         if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12IDX raw UAB limits allPools=%u perStage sampled=%u storageImg=%u storageBuf=%u inputAtt=%u samplers=%u resources=%u | perSet sampled=%u storageImg=%u storageBuf=%u inputAtt=%u samplers=%u",
               idx->maxUpdateAfterBindDescriptorsInAllPools,
               idx->maxPerStageDescriptorUpdateAfterBindSampledImages,
               idx->maxPerStageDescriptorUpdateAfterBindStorageImages,
               idx->maxPerStageDescriptorUpdateAfterBindStorageBuffers,
               idx->maxPerStageDescriptorUpdateAfterBindInputAttachments,
               idx->maxPerStageDescriptorUpdateAfterBindSamplers,
               idx->maxPerStageUpdateAfterBindResources,
               idx->maxDescriptorSetUpdateAfterBindSampledImages,
               idx->maxDescriptorSetUpdateAfterBindStorageImages,
               idx->maxDescriptorSetUpdateAfterBindStorageBuffers,
               idx->maxDescriptorSetUpdateAfterBindInputAttachments,
               idx->maxDescriptorSetUpdateAfterBindSamplers);
         if (!CHECK_FLAG("DXVM_NO_DESCRIPTOR_INDEXING_SPOOF")) {
            /* vkd3d-proton requires 1M update-after-bind descriptors
             * for all types except uniform buffers. Raise only, never
             * lower what the driver reported. */
#define DX12IDX_RAISE(field) if (idx->field < 1000000) idx->field = 1000000
            DX12IDX_RAISE(maxUpdateAfterBindDescriptorsInAllPools);
            DX12IDX_RAISE(maxPerStageDescriptorUpdateAfterBindSampledImages);
            DX12IDX_RAISE(maxPerStageDescriptorUpdateAfterBindStorageImages);
            DX12IDX_RAISE(maxPerStageDescriptorUpdateAfterBindStorageBuffers);
            DX12IDX_RAISE(maxPerStageDescriptorUpdateAfterBindInputAttachments);
            DX12IDX_RAISE(maxPerStageDescriptorUpdateAfterBindSamplers);
            DX12IDX_RAISE(maxPerStageUpdateAfterBindResources);
            DX12IDX_RAISE(maxDescriptorSetUpdateAfterBindSampledImages);
            DX12IDX_RAISE(maxDescriptorSetUpdateAfterBindStorageImages);
            DX12IDX_RAISE(maxDescriptorSetUpdateAfterBindStorageBuffers);
            DX12IDX_RAISE(maxDescriptorSetUpdateAfterBindInputAttachments);
            DX12IDX_RAISE(maxDescriptorSetUpdateAfterBindSamplers);
#undef DX12IDX_RAISE
         }
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXEL_BUFFER_ALIGNMENT_PROPERTIES_EXT:
      {
      	 VkPhysicalDeviceTexelBufferAlignmentPropertiesEXT *texel_prop =
      	      (VkPhysicalDeviceTexelBufferAlignmentPropertiesEXT *)prop;
      	 texel_prop->storageTexelBufferOffsetAlignmentBytes = 1;
      	 texel_prop->uniformTexelBufferOffsetAlignmentBytes = 1;
      	 break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES_KHR:
      {
         VkPhysicalDeviceFloatControlsPropertiesKHR *float_prop =
              (VkPhysicalDeviceFloatControlsPropertiesKHR *)prop;
         float_prop->denormBehaviorIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
         float_prop->roundingModeIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;     
         float_prop->shaderDenormFlushToZeroFloat16 = false;
         float_prop->shaderDenormFlushToZeroFloat32 = false;
         float_prop->shaderRoundingModeRTEFloat16 = false;
         float_prop->shaderRoundingModeRTEFloat32 = false;
         float_prop->shaderSignedZeroInfNanPreserveFloat16 = false;
         float_prop->shaderSignedZeroInfNanPreserveFloat32 = false;
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT:
      {
         VkPhysicalDeviceTransformFeedbackPropertiesEXT *feedback_prop = 
              (VkPhysicalDeviceTransformFeedbackPropertiesEXT *)prop;
         feedback_prop->maxTransformFeedbackStreams = 4;
         feedback_prop->maxTransformFeedbackBuffers = 4;
         feedback_prop->maxTransformFeedbackBufferSize = 0xffffffff;
         feedback_prop->maxTransformFeedbackStreamDataSize = 512;
         feedback_prop->maxTransformFeedbackBufferDataSize = 512;
         feedback_prop->maxTransformFeedbackBufferDataStride = 512;
         feedback_prop->transformFeedbackQueries = true;
         feedback_prop->transformFeedbackStreamsLinesTriangles = true;
         feedback_prop->transformFeedbackRasterizationStreamSelect = false;
         feedback_prop->transformFeedbackDraw = true;
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES:
      {
         VkPhysicalDeviceVulkan11Properties *vk11_prop =
              (VkPhysicalDeviceVulkan11Properties *)prop;
         vk11_prop->subgroupSupportedOperations = 0;
         vk11_prop->subgroupSupportedStages = 0;
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES:
      {
         VkPhysicalDeviceVulkan12Properties *vk12_prop =
              (VkPhysicalDeviceVulkan12Properties *)prop;
         vk12_prop->denormBehaviorIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
         vk12_prop->roundingModeIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE;
         vk12_prop->shaderDenormFlushToZeroFloat16 = false;
         vk12_prop->shaderDenormFlushToZeroFloat32 = false;
         vk12_prop->shaderRoundingModeRTEFloat16 = false;
         vk12_prop->shaderRoundingModeRTEFloat32 = false;
         vk12_prop->shaderSignedZeroInfNanPreserveFloat16 = false;
         vk12_prop->shaderSignedZeroInfNanPreserveFloat32 = false;
         if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12IDX raw vk12 UAB limits allPools=%u perStage sampled=%u storageImg=%u storageBuf=%u inputAtt=%u samplers=%u resources=%u uniform=%u robustUAB=%d | perSet sampled=%u storageImg=%u storageBuf=%u inputAtt=%u samplers=%u",
               vk12_prop->maxUpdateAfterBindDescriptorsInAllPools,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindSampledImages,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindStorageImages,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindStorageBuffers,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindInputAttachments,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindSamplers,
               vk12_prop->maxPerStageUpdateAfterBindResources,
               vk12_prop->maxPerStageDescriptorUpdateAfterBindUniformBuffers,
               vk12_prop->robustBufferAccessUpdateAfterBind,
               vk12_prop->maxDescriptorSetUpdateAfterBindSampledImages,
               vk12_prop->maxDescriptorSetUpdateAfterBindStorageImages,
               vk12_prop->maxDescriptorSetUpdateAfterBindStorageBuffers,
               vk12_prop->maxDescriptorSetUpdateAfterBindInputAttachments,
               vk12_prop->maxDescriptorSetUpdateAfterBindSamplers);
         if (!CHECK_FLAG("DXVM_NO_DESCRIPTOR_INDEXING_SPOOF")) {
            /* This is the struct vkd3d-proton reads its update-after-bind
             * limits from (its bindless init compares the per-stage
             * sampled/storage limits against 1M). Raise only, never
             * lower what the driver reported. */
#define DX12IDX_RAISE12(field) if (vk12_prop->field < 1000000) vk12_prop->field = 1000000
            vk12_prop->robustBufferAccessUpdateAfterBind = VK_TRUE;
            DX12IDX_RAISE12(maxUpdateAfterBindDescriptorsInAllPools);
            DX12IDX_RAISE12(maxPerStageDescriptorUpdateAfterBindSampledImages);
            DX12IDX_RAISE12(maxPerStageDescriptorUpdateAfterBindStorageImages);
            DX12IDX_RAISE12(maxPerStageDescriptorUpdateAfterBindStorageBuffers);
            DX12IDX_RAISE12(maxPerStageDescriptorUpdateAfterBindInputAttachments);
            DX12IDX_RAISE12(maxPerStageDescriptorUpdateAfterBindSamplers);
            DX12IDX_RAISE12(maxPerStageUpdateAfterBindResources);
            DX12IDX_RAISE12(maxDescriptorSetUpdateAfterBindSampledImages);
            DX12IDX_RAISE12(maxDescriptorSetUpdateAfterBindStorageImages);
            DX12IDX_RAISE12(maxDescriptorSetUpdateAfterBindStorageBuffers);
            DX12IDX_RAISE12(maxDescriptorSetUpdateAfterBindInputAttachments);
            DX12IDX_RAISE12(maxDescriptorSetUpdateAfterBindSamplers);
#undef DX12IDX_RAISE12
         }
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES:
      {
         VkPhysicalDeviceVulkan13Properties *vk13_prop =
              (VkPhysicalDeviceVulkan13Properties *)prop;
         vk13_prop->storageTexelBufferOffsetAlignmentBytes = 1;
         vk13_prop->uniformTexelBufferOffsetAlignmentBytes = 1;
         break;
      }
      case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES:
      {
         VkPhysicalDeviceSubgroupProperties *subgroup_prop =
              (VkPhysicalDeviceSubgroupProperties *)prop;
         subgroup_prop->supportedOperations = 0;
         subgroup_prop->supportedStages = 0;
         break;
      }
      default:
         break;
      }
   }
}

DXVM_GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice physicalDevice,
	                                           VkFormat format,
	                                           VkImageType type,
	                                           VkImageTiling tiling,
	                                           VkImageUsageFlags usage,
	                                           VkImageCreateFlags flags,
	                                           VkImageFormatProperties *pImageFormatProperties)
{
   VkResult result;
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);

   result = dxvm_physical_device_trampolines.GetPhysicalDeviceImageFormatProperties(
      physicalDevice, format, type, tiling, usage, flags, pImageFormatProperties);
       
   if (result == VK_ERROR_FORMAT_NOT_SUPPORTED && is_bc_image_format(format)) {
      if (dxvm_bcn_astc_enabled()) {
         /* BCn -> ASTC emulation: try querying with ASTC target format */
         VkFormat astc_format = dxvm_bcn_to_astc_format(format);
         if (astc_format != VK_FORMAT_UNDEFINED) {
            result = dxvm_physical_device_trampolines.GetPhysicalDeviceImageFormatProperties(
               physicalDevice, astc_format, type, tiling, usage, flags, pImageFormatProperties);
            if (result == VK_SUCCESS) {
               return VK_SUCCESS;
            }
         }
         /* Fallback to legacy synthetic properties */
      }
      /* Legacy BCn emulation path */
      if (type & VK_IMAGE_TYPE_1D) {
         pImageFormatProperties->maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension1D;
         pImageFormatProperties->maxExtent.height = 1;
         pImageFormatProperties->maxExtent.depth = 1;
      }
      if (type & VK_IMAGE_TYPE_2D) {
         if (flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) {
            pImageFormatProperties->maxExtent.width = pdevice->properties2.properties.limits.maxImageDimensionCube;
            pImageFormatProperties->maxExtent.height = pdevice->properties2.properties.limits.maxImageDimensionCube;
         }
         else {
            pImageFormatProperties->maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension2D;
            pImageFormatProperties->maxExtent.height = pdevice->properties2.properties.limits.maxImageDimension2D;
         }
         pImageFormatProperties->maxExtent.depth = 1;
      }
      if (type & VK_IMAGE_TYPE_3D) {
         pImageFormatProperties->maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension3D;
         pImageFormatProperties->maxExtent.height = pdevice->properties2.properties.limits.maxImageDimension3D;
         pImageFormatProperties->maxExtent.depth = pdevice->properties2.properties.limits.maxImageDimension3D;
      }
      if (tiling & VK_IMAGE_TILING_LINEAR ||
             tiling & VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT ||
             flags & VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT)
             pImageFormatProperties->maxMipLevels = 1;
      else 
         pImageFormatProperties->maxMipLevels = log2(
            pImageFormatProperties->maxExtent.width > pImageFormatProperties->maxExtent.height ? pImageFormatProperties->maxExtent.width :  pImageFormatProperties->maxExtent.height 	
         );
     
      if (tiling & VK_IMAGE_TILING_LINEAR ||
            ((tiling & VK_IMAGE_TILING_OPTIMAL) && type & VK_IMAGE_TYPE_3D))
         pImageFormatProperties->maxArrayLayers = 1;
      else
         pImageFormatProperties->maxArrayLayers = pdevice->properties2.properties.limits.maxImageArrayLayers;
      // We do not handle any case here for now
      pImageFormatProperties->sampleCounts = VK_SAMPLE_COUNT_1_BIT;      
      pImageFormatProperties->maxResourceSize = 562949953421312;
      return VK_SUCCESS;
   }

   return result;   
}

DXVM_GetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice physicalDevice,
	                                           const VkPhysicalDeviceImageFormatInfo2* pImageFormatInfo,
	                                           VkImageFormatProperties2* pImageFormatProperties)
{
   VkResult result;
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   result = dxvm_physical_device_trampolines.GetPhysicalDeviceImageFormatProperties2(
         physicalDevice, pImageFormatInfo, pImageFormatProperties);
   if (result == VK_ERROR_FORMAT_NOT_SUPPORTED && is_bc_image_format(pImageFormatInfo->format)) {
      if (dxvm_bcn_astc_enabled()) {
         /* BCn -> ASTC emulation: try querying with ASTC target format */
         VkFormat astc_format = dxvm_bcn_to_astc_format(pImageFormatInfo->format);
         if (astc_format != VK_FORMAT_UNDEFINED) {
            VkPhysicalDeviceImageFormatInfo2 astc_info = *pImageFormatInfo;
            astc_info.format = astc_format;
            result = dxvm_physical_device_trampolines.GetPhysicalDeviceImageFormatProperties2(
               physicalDevice, &astc_info, pImageFormatProperties);
            if (result == VK_SUCCESS) {
               return VK_SUCCESS;
            }
         }
         /* Fallback to legacy synthetic properties */
      }
      /* Legacy BCn emulation path */
      if (pImageFormatInfo->type & VK_IMAGE_TYPE_1D) {
         pImageFormatProperties->imageFormatProperties.maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension1D;
         pImageFormatProperties->imageFormatProperties.maxExtent.height = 1;
         pImageFormatProperties->imageFormatProperties.maxExtent.depth = 1;
      }
      if (pImageFormatInfo->type & VK_IMAGE_TYPE_2D) {
         if (pImageFormatInfo->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) {
            pImageFormatProperties->imageFormatProperties.maxExtent.width = pdevice->properties2.properties.limits.maxImageDimensionCube;
            pImageFormatProperties->imageFormatProperties.maxExtent.height = pdevice->properties2.properties.limits.maxImageDimensionCube;
         }
         else {
            pImageFormatProperties->imageFormatProperties.maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension2D;
            pImageFormatProperties->imageFormatProperties.maxExtent.height = pdevice->properties2.properties.limits.maxImageDimension2D;
         }
         pImageFormatProperties->imageFormatProperties.maxExtent.depth = 1;
      }
      if (pImageFormatInfo->type & VK_IMAGE_TYPE_3D) {
         pImageFormatProperties->imageFormatProperties.maxExtent.width = pdevice->properties2.properties.limits.maxImageDimension3D;
         pImageFormatProperties->imageFormatProperties.maxExtent.height = pdevice->properties2.properties.limits.maxImageDimension3D;
         pImageFormatProperties->imageFormatProperties.maxExtent.depth = pdevice->properties2.properties.limits.maxImageDimension3D;
      }
      // We do not handle the case where vkPhysicalDeviceImageFormatInfo pNext has
      // a handleType which does not require mipMaps
      if (pImageFormatInfo->tiling & VK_IMAGE_TILING_LINEAR ||
             pImageFormatInfo->tiling & VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT ||
             pImageFormatInfo->flags & VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT)
             pImageFormatProperties->imageFormatProperties.maxMipLevels = 1;
      else 
         pImageFormatProperties->imageFormatProperties.maxMipLevels = log2(
            pImageFormatProperties->imageFormatProperties.maxExtent.width > pImageFormatProperties->imageFormatProperties.maxExtent.height ? pImageFormatProperties->imageFormatProperties.maxExtent.width :  pImageFormatProperties->imageFormatProperties.maxExtent.height 	
         );
     
      if (pImageFormatInfo->tiling & VK_IMAGE_TILING_LINEAR ||
            ((pImageFormatInfo->tiling & VK_IMAGE_TILING_OPTIMAL) && pImageFormatInfo->type & VK_IMAGE_TYPE_3D))
         pImageFormatProperties->imageFormatProperties.maxArrayLayers = 1;
      else
         pImageFormatProperties->imageFormatProperties.maxArrayLayers = pdevice->properties2.properties.limits.maxImageArrayLayers;
      // We do not handle any case here for now
      pImageFormatProperties->imageFormatProperties.sampleCounts = VK_SAMPLE_COUNT_1_BIT;      
      pImageFormatProperties->imageFormatProperties.maxResourceSize = 562949953421312;
      return VK_SUCCESS;
   }

   // Unset the external memory bit
   // GetPhysicalDeviceImageFormatProperties2 (id=3280)
   //    in: physicalDevice: VkPhysicalDevice (handle) = 0xb400007940754010 (id=3280)
   //    in: pImageFormatInfo: VkPhysicalDeviceImageFormatInfo2* (id=3280)
   //       .format: VkFormat = 0x2c
   //       .type: VkImageType = 0x1
   //       .tiling: VkImageTiling = 0x0
   //       .usage: VkImageUsageFlags = 0x7
   //       .flags: VkImageCreateFlags = 0x8
   //       .pNext(VkPhysicalDeviceExternalImageFormatInfo)
   //          .handleType: VkExternalMemoryHandleTypeFlagBits = 0x1
   //    out: result: VkResult = 0 (id=3280)
   //    out: pImageFormatProperties: VkImageFormatProperties2* (id=3280)
   //       .imageFormatProperties: VkImageFormatProperties
   //          .maxExtent: VkExtent3D
   //          .width: uint32_t = 0x4000
   //          .height: uint32_t = 0x4000
   //          .depth: uint32_t = 0x1
   //          .maxMipLevels: uint32_t = 0xf
   //          .maxArrayLayers: uint32_t = 0x800
   //          .sampleCounts: VkSampleCountFlags = 0x7
   //          .maxResourceSize: VkDeviceSize = 0xffffffff
   //       .pNext(VkExternalImageFormatProperties)
   //          .externalMemoryProperties: VkExternalMemoryProperties
   //          .externalMemoryFeatures: VkExternalMemoryFeatureFlags = 0x7
   //          .exportFromImportedHandleTypes: VkExternalMemoryHandleTypeFlags = 0x201
   //          .compatibleHandleTypes: VkExternalMemoryHandleTypeFlags = 0x201
   if (CHECK_FLAG("DISABLE_EXTERNAL_FD")) {
      vk_foreach_struct(_stype, pnext, pImageFormatProperties->pNext) {
         if (((const VkBaseInStructure *) pnext)->sType == VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES) {
            WLOGD("Unsetting VkExternalImageFormatProperties::externalMemoryFeatures");
            VkExternalImageFormatProperties* obj = (VkExternalImageFormatProperties*) pnext;
            obj->externalMemoryProperties.externalMemoryFeatures = 0;
         }
      }
   }

   return result;
}

DXVM_GetPhysicalDeviceFormatProperties(VkPhysicalDevice physicalDevice,
                                            VkFormat format,
                                            VkFormatProperties* pFormatProperties)
{
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   struct vk_features *supported_features = &pdevice->base_supported_features;

   VkFormat targetFormat = format;
   if (is_bc_image_format(format) && !supported_features->textureCompressionBC) {
      if (dxvm_bcn_astc_enabled()) {
         /* BCn -> ASTC emulation: query real ASTC format properties */
         targetFormat = dxvm_bcn_to_astc_format(format);
         if (targetFormat != VK_FORMAT_UNDEFINED) {
            PCHECKV(GetPhysicalDeviceFormatProperties(physicalDevice, targetFormat, pFormatProperties));
            /* Mali does not reliably support storage-image reads of ASTC
             * (DXVK binds BCn SRVs as storage images when the feature is
             * advertised, and sampled results come back flat/wrong), so
             * strip it from the BCn-emulated format features to keep
             * clients on the sampled-image path.
             *
             * This is the only ASTC-only behavioural change in the
             * 0.5.11..0.5.14 window besides the transcode source read, and
             * 0.5.10 (game-healthy) advertised the bit, so expose it as an
             * A/B switch instead of a rebuild: DXVM_BCN_KEEP_STORAGE_IMAGE=1
             * restores the pre-0.5.14 feature set. */
            if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
               static unsigned fmt_log_count = 0;
               if (fmt_log_count++ < 8) {
                  WLOGM("[BCN-FMT] bc=%d astc=%d optimal=0x%x linear=0x%x buffer=0x%x",
                        (int)format, (int)targetFormat,
                        pFormatProperties->optimalTilingFeatures,
                        pFormatProperties->linearTilingFeatures,
                        pFormatProperties->bufferFeatures);
               }
            }
            if (!CHECK_FLAG("DXVM_BCN_KEEP_STORAGE_IMAGE")) {
               pFormatProperties->optimalTilingFeatures &= ~VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
               pFormatProperties->linearTilingFeatures &= ~VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
            }
            /* Do NOT synthesize STORAGE_IMAGE_BIT, BLIT_SRC, STORAGE_TEXEL_BUFFER_BIT, VERTEX_BUFFER_BIT */
            return;
         }
         /* Fallback to legacy if no ASTC mapping */
      }
      /* Legacy BCn emulation path */
      targetFormat = unwrap_vk_format_physical_device(pdevice, format);
      PCHECKV(GetPhysicalDeviceFormatProperties(physicalDevice, targetFormat, pFormatProperties));
      pFormatProperties->optimalTilingFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
      pFormatProperties->linearTilingFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
      pFormatProperties->bufferFeatures |= VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT;

   } else {
      // If the underlying device support BCn or if this is not a BCn texture,
      // just pass through
      PCHECKV(GetPhysicalDeviceFormatProperties(physicalDevice, format, pFormatProperties));
      return;
   }
}

/* DXVK 2.x/3.x query format support through vkGetPhysicalDeviceFormatProperties2
 * (with a VkFormatProperties3 chained in pNext), not the v1 entrypoint.  The v2
 * entrypoint used to fall straight through to the driver, so DXVK saw the raw
 * Mali answer: every BCn format looked unsupported and apps (e.g. BCnBench)
 * skipped their BC paths, and BCn shader resource views failed to create, even
 * though the BCn -> ASTC emulation was live.  Reuse the v1 translation and
 * mirror the result into the chained VkFormatProperties3 that DXVK 3.x reads. */
DXVM_GetPhysicalDeviceFormatProperties2(VkPhysicalDevice physicalDevice,
                                        VkFormat format,
                                        VkFormatProperties2* pFormatProperties)
{
   VK_FROM_HANDLE(dxvm_physical_device, pdevice, physicalDevice);
   struct vk_features *supported_features = &pdevice->base_supported_features;

   if (is_bc_image_format(format) && !supported_features->textureCompressionBC) {
      __dxvm_GetPhysicalDeviceFormatProperties(physicalDevice, format,
                                               &pFormatProperties->formatProperties);
      VkFormatProperties3 *fp3 =
         __vk_find_struct((void *) pFormatProperties->pNext,
                          VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3);
      if (fp3) {
         fp3->linearTilingFeatures  = pFormatProperties->formatProperties.linearTilingFeatures;
         fp3->optimalTilingFeatures = pFormatProperties->formatProperties.optimalTilingFeatures;
         fp3->bufferFeatures        = pFormatProperties->formatProperties.bufferFeatures;
      }
      return;
   }

   PCHECKV(GetPhysicalDeviceFormatProperties2(physicalDevice, format, pFormatProperties));
}

