#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_trampolines.h"
#include "vk_alloc.h"
#include "vk_common_entrypoints.h"
#include "vk_device.h"
#include "vk_dispatch_table.h"
#include "vk_extensions.h"
#include "vk_queue.h"
#include "vk_util.h"
#include "vk_enum_to_str.h"
#include "util/list.h"
#include "util/simple_mtx.h"
#include "vk_meta.h" // For vk_meta_create_image_view
#include "vk_buffer.h"
#include "dxvm_trampolines.h"
#include "dxvm_debug.h"
#include "vk_unwrappers.h"
#include "spirv_edit.h"
#include "artifacts.h"
#include "dxvm_astc.h"
#include "dxvm_bcn_copy.h"
#include <string.h>
#include <sys/mman.h>
#include "dxvm_checks.h"

static const uint32_t s3tc_spv[] = {
#include "s3tc.spv.h"
};

static const uint32_t bc6_spv[] = {
#include "bc6.spv.h"
};

static const uint32_t bc7_spv[] = {
#include "bc7.spv.h"
};

static const uint32_t s3tc_iv_spv[] = {
#include "s3tc_iv.spv.h"
};

static const uint32_t bc6_iv_spv[] = {
#include "bc6_iv.spv.h"
};

static const uint32_t bc7_iv_spv[] = {
#include "bc7_iv.spv.h"
};

// Initializes the Vulkan objects needed for the compute dispatch.
// Call this after intercepting vkCreateDevice.
static VkResult InterceptorState_Init(InterceptorState* state, VkDevice device, size_t spv_size, const uint32_t* spv_code, bool use_image_view, int bc_mode);

// Cleans up the Vulkan objects.
// Call this before intercepting vkDestroyDevice.
static void InterceptorState_Cleanup(InterceptorState* state);

const struct vk_device_extension_table dxvm_device_extensions =
{
   .KHR_swapchain = true,
   .EXT_swapchain_maintenance1 = true,
   .KHR_swapchain_mutable_format = true,
#ifdef VK_USE_PLATFORM_DISPLAY_KHR
   .EXT_display_control = true,
#endif
   .KHR_present_id = true,
   .KHR_present_wait = true,
   .KHR_dynamic_rendering = true,
   .KHR_incremental_present = true,
   .EXT_map_memory_placed = true,
   .KHR_maintenance4 = true,
   .KHR_map_memory2 = true,

   /* DXVK 3.x device gating, emulated by DXVM and therefore never forwarded
    * to the underlying driver. */
   .KHR_maintenance5 = true,
   .KHR_maintenance6 = true,
   .KHR_load_store_op_none = true,
   .KHR_robustness2 = true,
   .EXT_robustness2 = true,
   .EXT_depth_clip_enable = true,
};

const struct vk_device_extension_table dxvm_filter_extensions =
{
   .EXT_hdr_metadata = true,
   .GOOGLE_display_timing = true,
   // .KHR_shader_float_controls = true, // per @bylaws, this only affects Qualcomm
   .KHR_shared_presentable_image = true,
   .EXT_image_compression_control_swapchain = true,
};

static void
dxvm_filter_enabled_extensions(const struct dxvm_device *device,
                                  uint32_t *enable_extension_count,
                                  const char **enable_extensions)
{
   for (int idx = 0; idx < VK_DEVICE_EXTENSION_COUNT; idx++) {
      if (!device->vk.enabled_extensions.extensions[idx])
         continue;

      if (!device->physical->base_supported_extensions.extensions[idx])
         continue;

      if (dxvm_device_extensions.extensions[idx])
         continue;

      if (dxvm_filter_extensions.extensions[idx])
         continue;

      enable_extensions[(*enable_extension_count)++] =
         vk_device_extensions[idx].extensionName;
   }
}

static inline void
dxvm_append_required_extensions(const struct vk_device *device,
                                  uint32_t *count,
                                  const char **exts) {
#define REQUIRED_EXTENSION(name) \
    if (!device->enabled_extensions.name && device->physical->supported_extensions.name) { \
        exts[(*count)++] = "VK_" #name; \
    }
    REQUIRED_EXTENSION(KHR_external_fence);
    REQUIRED_EXTENSION(KHR_external_semaphore);
    REQUIRED_EXTENSION(KHR_external_memory);
    REQUIRED_EXTENSION(KHR_external_fence_fd);
    REQUIRED_EXTENSION(KHR_external_semaphore_fd);
    REQUIRED_EXTENSION(KHR_external_memory_fd);
    REQUIRED_EXTENSION(KHR_dedicated_allocation);
    REQUIRED_EXTENSION(EXT_queue_family_foreign);
    REQUIRED_EXTENSION(KHR_maintenance1)
    REQUIRED_EXTENSION(KHR_maintenance2)
    REQUIRED_EXTENSION(KHR_image_format_list)
    REQUIRED_EXTENSION(KHR_timeline_semaphore);
    REQUIRED_EXTENSION(EXT_external_memory_host);
    REQUIRED_EXTENSION(EXT_external_memory_dma_buf);
    REQUIRED_EXTENSION(EXT_image_drm_format_modifier);
    REQUIRED_EXTENSION(ANDROID_external_memory_android_hardware_buffer);
    REQUIRED_EXTENSION(EXT_device_fault); // for fault reporting, if available
    REQUIRED_EXTENSION(KHR_separate_depth_stencil_layouts);
    // REQUIRED_EXTENSION(KHR_uniform_buffer_standard_layout); // for std430 UBOs
#undef REQUIRED_EXTENSION
}

static VkResult
dxvm_create_device_queue(struct dxvm_device *device,
                            const VkDeviceCreateInfo* pCreateInfo)
{
   const VkDeviceQueueCreateInfo *create_info;
   struct dxvm_queue *queue;
   VkResult result;

   device->queueCount = pCreateInfo->queueCreateInfoCount;
   device->queues = vk_zalloc(&device->vk.alloc,
                           sizeof(queue) * pCreateInfo->queueCreateInfoCount,
                           8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   for (int i = 0; i < pCreateInfo->queueCreateInfoCount; i++) {
      create_info = &pCreateInfo->pQueueCreateInfos[i];
      for (int j = 0; j < create_info->queueCount; j++) {
         queue = vk_zalloc(&device->vk.alloc, sizeof(*queue), 8,
                           VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
         if (!queue)
            return VK_ERROR_OUT_OF_HOST_MEMORY;

         if (create_info->flags) {
            device->dispatch_table.GetDeviceQueue2(
               device->dispatch_handle,
               &(VkDeviceQueueInfo2) {
                  .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2,
                  .flags = create_info->flags,
                  .queueFamilyIndex = create_info->queueFamilyIndex,
                  .queueIndex = j,
               },
               &queue->dispatch_handle);;
         } else {
            device->dispatch_table.GetDeviceQueue(
               device->dispatch_handle, create_info->queueFamilyIndex,
               j, &queue->dispatch_handle);
         }
         queue->device = device;
         device->queues[i] = queue;

         result = vk_queue_init(&queue->vk, &device->vk, create_info, j);
         if (result != VK_SUCCESS) {
            vk_free(&device->vk.alloc, queue);
            return result;
         }
         
         list_inithead(&queue->staging_resources);
         simple_mtx_init(&queue->resource_mutex, mtx_plain);
         static uint32_t obj_id = 0;
         queue->obj_id = obj_id++;
      }
   }

   return VK_SUCCESS;
}

DXVM_CreateDevice(VkPhysicalDevice physicalDevice,
                     const VkDeviceCreateInfo* pCreateInfo,
                     const VkAllocationCallbacks* pAllocator,
                     VkDevice* pDevice)
{
   VK_FROM_HANDLE(dxvm_physical_device, physical_device, physicalDevice);
   const char *dxvm_enable_extensions[VK_DEVICE_EXTENSION_COUNT];
   uint32_t dxvm_enable_extension_count = 0;
   VkDeviceCreateInfo dxvm_create_info = *pCreateInfo;
   struct vk_device_dispatch_table dispatch_table;
   struct dxvm_device *device;
   VkPhysicalDeviceFeatures2 *pdf2;
   VkPhysicalDeviceFeatures *pdf;
   VkResult result;

   WLOGD("dxvm_CreateDevice: Application requested the following features");
   LOG_STRUCT(VkDeviceCreateInfo, pCreateInfo);

   device = vk_zalloc2(&physical_device->instance->vk.alloc, pAllocator,
                       sizeof(*device), 8, VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);
   if (!device)
      return vk_error(physical_device, VK_ERROR_OUT_OF_HOST_MEMORY);

   list_inithead(&device->command_buffer_list);
   list_inithead(&device->device_memory_list);

   // Depth Stencil overrid
   device->depth_override_mode = get_depth_format_override_mode();
   if (device->depth_override_mode != OVERRIDE_NONE) {
      VkFormatProperties props;
      WPCHECKV(GetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D16_UNORM_S8_UINT, &props));
      device->supports_d16_unorm_s8_uint =
         (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
      WPCHECKV(GetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D16_UNORM, &props));
      device->supports_d16_unorm =
         (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
      WLOGD("Depth Override Support: D16_S8=%d, D16=%d", device->supports_d16_unorm_s8_uint, device->supports_d16_unorm);
   }

   device->image_map = _mesa_hash_table_u64_create(NULL);
   device->buffer_map = _mesa_hash_table_u64_create(NULL);
   device->command_pool_map = _mesa_hash_table_u64_create(NULL);
   device->descriptor_pool_map = _mesa_hash_table_u64_create(NULL);
   device->descriptor_set_layout_map = _mesa_hash_table_u64_create(NULL);
   device->descriptor_set_map = _mesa_hash_table_u64_create(NULL);
   device->shader_module_map = _mesa_hash_table_u64_create(NULL);
   device->pipeline_cache_map = _mesa_hash_table_u64_create(NULL);
   device->pipeline_map = _mesa_hash_table_u64_create(NULL);
   device->query_pool_map = _mesa_hash_table_u64_create(NULL);
   device->event_map = _mesa_hash_table_u64_create(NULL);

   simple_mtx_init(&device->resource_mutex, mtx_plain);
   simple_mtx_init(&device->registry_mutex, mtx_plain);
   device->physical = physical_device;

   vk_device_dispatch_table_from_entrypoints(
      &dispatch_table, &dxvm_device_entrypoints, true);
   vk_device_dispatch_table_from_entrypoints(
      &dispatch_table, &wsi_device_entrypoints, false);
   vk_device_dispatch_table_from_entrypoints(
      &dispatch_table, &dxvm_device_trampolines, false);

   /* nullDescriptor emulation for descriptor update templates.  Zink writes
    * VK_NULL_HANDLE sampler/imageView values through templates (allowed by the
    * robustness2 feature DXVM advertises), and the Mali blob hangs on them.
    * DXVM_UpdateDescriptorSets already substitutes dummy resources for the
    * non-template path; do the same for the template entrypoints. */
   if (physical_device->driver != DXVM_DRIVER_PANVK) {
      dispatch_table.CreateDescriptorUpdateTemplate =
         dxvm_compat_CreateDescriptorUpdateTemplate;
      dispatch_table.CreateDescriptorUpdateTemplateKHR =
         dxvm_compat_CreateDescriptorUpdateTemplate;
      dispatch_table.DestroyDescriptorUpdateTemplate =
         dxvm_compat_DestroyDescriptorUpdateTemplate;
      dispatch_table.DestroyDescriptorUpdateTemplateKHR =
         dxvm_compat_DestroyDescriptorUpdateTemplate;
      dispatch_table.UpdateDescriptorSetWithTemplate =
         dxvm_compat_UpdateDescriptorSetWithTemplate;
      dispatch_table.UpdateDescriptorSetWithTemplateKHR =
         dxvm_compat_UpdateDescriptorSetWithTemplate;
      dispatch_table.CmdPushDescriptorSetWithTemplate =
         dxvm_compat_CmdPushDescriptorSetWithTemplate;
      dispatch_table.CmdPushDescriptorSetWithTemplateKHR =
         dxvm_compat_CmdPushDescriptorSetWithTemplate;
   }
   dispatch_table.CmdBindPipeline = dxvm_compat_CmdBindPipeline;
   dispatch_table.CreatePipelineLayout = dxvm_compat_CreatePipelineLayout;
   dispatch_table.DestroyPipelineLayout = dxvm_compat_DestroyPipelineLayout;

   VkPhysicalDeviceFaultFeaturesEXT fault_features_ext = {
      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT,
      .pNext = (void*) dxvm_create_info.pNext,
   };
   if (physical_device->base_supported_extensions.EXT_device_fault) {
      WLOGD("Turning on VK_EXT_device_fault for better GPU fault reporting.");
      VkPhysicalDeviceFaultFeaturesEXT *ext =
         (VkPhysicalDeviceFaultFeaturesEXT*) vk_find_struct_const(pCreateInfo, PHYSICAL_DEVICE_FAULT_FEATURES_EXT);

      if (ext == NULL) {
         dxvm_create_info.pNext = &fault_features_ext;
         ext = &fault_features_ext;
      }
      ext->deviceFault = physical_device->base_supported_features.deviceFault;
      ext->deviceFaultVendorBinary = physical_device->base_supported_features.deviceFaultVendorBinary;
   }

#define DISABLE_EXT(extension, type, feature) \
   if (!physical_device->base_supported_features.feature) { \
      VK_STRUCTURE_TYPE_##type##_cast *ext = (VK_STRUCTURE_TYPE_##type##_cast *) vk_find_struct_const(pCreateInfo, type); \
      if (ext) { \
         WLOG("Faking extension support for " #extension "->" #feature); \
         ext->feature = ext->feature & physical_device->base_supported_features.feature; \
      } \
   }

   DISABLE_EXT(EXT_transform_feedback, PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT, geometryStreams);
   DISABLE_EXT(EXT_transform_feedback, PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT, transformFeedback);
   DISABLE_EXT(EXT_host_query_reset, PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES_EXT, hostQueryReset);
   DISABLE_EXT(EXT_custom_border_color, PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, customBorderColors);
   DISABLE_EXT(EXT_custom_border_color, PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, customBorderColorWithoutFormat);

   result = vk_device_init(&device->vk, &physical_device->vk,
                           &dispatch_table, pCreateInfo, pAllocator);

   if (result != VK_SUCCESS) {
      WLOGE("dxvm_CreateDevice: vk_device_init failed with %d", result);
      vk_free2(&physical_device->instance->vk.alloc, pAllocator,
               device);
      return vk_error(physical_device, result);
   }
  
   dxvm_filter_enabled_extensions(device,
      &dxvm_enable_extension_count, dxvm_enable_extensions);
  
   dxvm_append_required_extensions(&device->vk,
      &dxvm_enable_extension_count, dxvm_enable_extensions);

   dxvm_create_info.enabledExtensionCount = dxvm_enable_extension_count;
   dxvm_create_info.ppEnabledExtensionNames = dxvm_enable_extensions;
   
   pdf = (void *)pCreateInfo->pEnabledFeatures;
   pdf2 = __vk_find_struct((void *)pCreateInfo->pNext,
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
   
   #define DISABLE_FEATURE(feature) \
   if (!physical_device->base_supported_features.feature) WLOG("Faking feature support for " #feature); \
   if (pdf && pdf->feature) { \
      pdf->feature &= physical_device->base_supported_features.feature; \
   } \
   if (pdf2 && pdf2->features.feature) { \
      pdf2->features.feature &= physical_device->base_supported_features.feature; \
   }

   DISABLE_FEATURE(geometryShader);
   DISABLE_FEATURE(textureCompressionBC);
   DISABLE_FEATURE(multiViewport);
   DISABLE_FEATURE(depthClamp);
   DISABLE_FEATURE(depthBiasClamp);
   DISABLE_FEATURE(fillModeNonSolid);
   DISABLE_FEATURE(shaderClipDistance);
   DISABLE_FEATURE(shaderCullDistance);
   DISABLE_FEATURE(dualSrcBlend);
   DISABLE_FEATURE(multiDrawIndirect); // Missing on G57 r32p1
   DISABLE_FEATURE(vertexPipelineStoresAndAtomics); // Missing on G57 r32p1
   // DISABLE_FEATURE(logicOp); // Missing on G57 r32p1
   // DISABLE_FEATURE(variableMultisampleRate); // Missing on G57 r32p1
   
   // DEBUG: Disable ClipDistance
   if (CHECK_FLAG("FORCE_CLIP_DISTANCE")) {
      if (pdf && pdf->shaderClipDistance) {
         pdf->shaderClipDistance = false;
      }
      if (pdf2 && pdf2->features.shaderClipDistance) {
         pdf2->features.shaderClipDistance = false;
      }
      if (pdf && pdf->shaderCullDistance) {
         pdf->shaderCullDistance = false;
      }
      if (pdf2 && pdf2->features.shaderCullDistance) {
         pdf2->features.shaderCullDistance = false;
      }
   }

   result = WPDEVICE.CreateDevice(
      physicalDevice, &dxvm_create_info,
         pAllocator, &device->dispatch_handle);

   if (result != VK_SUCCESS) {
      dxvm_DestroyDevice(dxvm_device_to_handle(device),
                            &device->vk.alloc);
      return vk_error(physical_device, result);
   }

   void *gdpa = physical_device->instance->dispatch_table.GetInstanceProcAddr(
      physical_device->instance->dispatch_handle, "vkGetDeviceProcAddr");
   vk_device_dispatch_table_load(&device->dispatch_table, gdpa,
                                 device->dispatch_handle);

   // Initialize the BCn interceptor states. Skipped entirely when
   // the downstream supports BC natively (PanVK): the transcode
   // interceptors are never used there, and compiling their three
   // compute pipelines per device creation is pure overhead that
   // also contends with the application's own pipeline compiles.
   if (physical_device->needs_bc1_emulation || physical_device->needs_bc4_emulation) {
   bool validate_bcn = get_validate_bcn_masks() > 0;
   bool dump_artifacts = (get_dump_bcn_masks() > 0) || validate_bcn;
   bool use_image_view = use_image_view_mode() && !dump_artifacts;
   
   result = InterceptorState_Init(&device->s3tc, 
      dxvm_device_to_handle(device), 
      use_image_view ? sizeof(s3tc_iv_spv) : sizeof(s3tc_spv), 
      use_image_view ? s3tc_iv_spv : s3tc_spv, 
      use_image_view, 1);
   if (result != VK_SUCCESS) {
      WLOGE("Failed to initialize InterceptorState for s3tc");
      return vk_error(physical_device, result);
   }
   result = InterceptorState_Init(&device->bc6, 
      dxvm_device_to_handle(device), 
      use_image_view ? sizeof(bc6_iv_spv) : sizeof(bc6_spv), 
      use_image_view ? bc6_iv_spv : bc6_spv, 
      use_image_view, 6);
   if (result != VK_SUCCESS) {
      WLOGE("Failed to initialize InterceptorState for bc6");
      return vk_error(physical_device, result);
   }
   result = InterceptorState_Init(&device->bc7, 
      dxvm_device_to_handle(device), 
      use_image_view ? sizeof(bc7_iv_spv) : sizeof(bc7_spv), 
      use_image_view ? bc7_iv_spv : bc7_spv, 
      use_image_view, 7);
   if (result != VK_SUCCESS) {
      WLOGE("Failed to initialize InterceptorState for bc7");
      return vk_error(physical_device, result);
   }
   }

   result = dxvm_create_device_queue(device, pCreateInfo);
   if (result != VK_SUCCESS) {
      dxvm_DestroyDevice(dxvm_device_to_handle(device),
                            &device->vk.alloc);
      return vk_error(physical_device, result);
   }
   device->queues_alive = true;

   // Allocate a dedicated pool for graphics/compute tasks
   int graphics_queue_idx = FindGraphicsComputeQueueFamilies(physical_device);
   if (graphics_queue_idx >= 0) {
      device->graphics_queue = device->queues[graphics_queue_idx];
      device->graphics_queue_idx = graphics_queue_idx;
      VkCommandPoolCreateInfo commandPoolInfo = {
         .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
         .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
         .queueFamilyIndex = graphics_queue_idx,
      };

      WCHECK(CreateCommandPool((VkDevice) device, &commandPoolInfo, NULL, &device->computePool));
   } else {
      WLOGE("Could not find a graphics & compute queue");
   }
   
   *pDevice = dxvm_device_to_handle(device);

   return VK_SUCCESS;
}

DXVM_GetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex,
                       uint32_t queueIndex, VkQueue* pQueue) {
   vk_common_GetDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
}

DXVM_GetDeviceQueue2(VkDevice _device, const VkDeviceQueueInfo2* pQueueInfo,
                        VkQueue* pQueue) {
   VK_FROM_HANDLE(vk_device, device, _device);

   struct vk_queue *queue = NULL;
   vk_foreach_queue(iter, device) {
      if (iter->queue_family_index == pQueueInfo->queueFamilyIndex &&
          iter->index_in_family == pQueueInfo->queueIndex &&
          iter->flags == pQueueInfo->flags) {
         queue = iter;
         break;
      }
   }

   *pQueue = queue ? vk_queue_to_handle(queue) : VK_NULL_HANDLE;
}

/* The Mali blob does not implement vkGetDeviceImageSubresourceLayout
 * (dispatch entry is NULL). DXVK 3.x calls the KHR entrypoint without a
 * NULL check for DIRECT-map textures, so forwarding segfaults and hiding
 * jumps to NULL. Emulate: create a temporary image (BC formats mapped to
 * their ASTC target, as real wrapper images are) and query the legacy
 * core layout from it. */
static VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_GetDeviceImageSubresourceLayoutKHR(VkDevice _device,
                                        const VkDeviceImageSubresourceInfo *pInfo,
                                        VkSubresourceLayout2 *pLayout)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   if (!pLayout)
      return;
   pLayout->subresourceLayout = (VkSubresourceLayout) { 0 };
   if (!device || !pInfo || !pInfo->pCreateInfo || !pInfo->pSubresource)
      return;

   if (device->dispatch_table.GetDeviceImageSubresourceLayoutKHR) {
      device->dispatch_table.GetDeviceImageSubresourceLayoutKHR(
         device->dispatch_handle, pInfo, pLayout);
      return;
   }

   VkImageCreateInfo ci = *pInfo->pCreateInfo;
   ci.pNext = NULL;
   ci.flags &= ~(VkImageCreateFlags) VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT;
   if (is_bc_image_format(ci.format) && dxvm_bcn_astc_enabled()) {
      VkFormat astc_format = dxvm_bcn_to_astc_format(ci.format);
      if (astc_format != VK_FORMAT_UNDEFINED)
         ci.format = astc_format;
   }

   VkImage temp_image = VK_NULL_HANDLE;
   if (device->dispatch_table.CreateImage(device->dispatch_handle, &ci, NULL,
                                          &temp_image) == VK_SUCCESS && temp_image) {
      device->dispatch_table.GetImageSubresourceLayout(
         device->dispatch_handle, temp_image,
         &pInfo->pSubresource->imageSubresource, &pLayout->subresourceLayout);
      device->dispatch_table.DestroyImage(device->dispatch_handle, temp_image, NULL);
   }
}

/* Mali blobs do not really implement VK_KHR_maintenance5; forwarding
 * vkCmdBindIndexBuffer2 produces wrong index lookups (verified: DXVK 2.x
 * rendering turns into garbage while calling it ~1000x). Bind the legacy way
 * instead: from the given offset to the end of the buffer. Draws still limit
 * how many indices are read, and robustBufferAccess covers the tail. */
/* vkCmdBindVertexBuffers2 (maintenance5) forwards to a NULL dispatch
 * entry on this driver. Bind through the core command instead; the
 * divisor state comes from pipeline creation, and this driver always
 * advances instance-rate attributes by one element per instance. */
static VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdBindVertexBuffers2(VkCommandBuffer commandBuffer,
                                    uint32_t firstBinding,
                                    uint32_t bindingCount,
                                    const VkBuffer *pBuffers,
                                    const VkDeviceSize *pOffsets,
                                    const uint32_t *pStrides)
{
   (void) pStrides;
   CHECKV(CmdBindVertexBuffers(commandBuffer, firstBinding, bindingCount, pBuffers, pOffsets));
}

/* Emulated vkCmdPushDescriptorSetKHR: the Mali blob has no push
 * descriptor support, but vkd3d-proton requires the extension. Each
 * push allocates a one-set pool sized from the writes themselves,
 * updates it through the normal path, and binds it. Pools are retired
 * by dxvm_drain_push_pools once the queues go idle, since recorded
 * commands may still reference their sets. */
VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdPushDescriptorSetKHR(VkCommandBuffer commandBuffer,
                                      VkPipelineBindPoint pipelineBindPoint,
                                      VkDescriptorSetLayout layout,
                                      uint32_t set,
                                      uint32_t descriptorWriteCount,
                                      const VkWriteDescriptorSet *pDescriptorWrites)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   struct dxvm_device *device = wcb->device;
   VkDescriptorPool pool = VK_NULL_HANDLE;
   VkDescriptorSet descriptor_set = VK_NULL_HANDLE;

   if (device->push_desc_pool_count > 128)
      dxvm_drain_push_pools(device);

   VkDescriptorType types[16];
   uint32_t totals[16];
   uint32_t type_count = 0;
   for (uint32_t i = 0; i < descriptorWriteCount; i++) {
      VkDescriptorType type = pDescriptorWrites[i].descriptorType;
      uint32_t j;
      for (j = 0; j < type_count; j++) {
         if (types[j] == type) {
            totals[j] += pDescriptorWrites[i].descriptorCount;
            break;
         }
      }
      if (j == type_count && type_count < 16) {
         types[type_count] = type;
         totals[type_count] = pDescriptorWrites[i].descriptorCount;
         type_count++;
      }
   }

   /* Deadlock fix: do not hold resource_mutex across the create/allocate
    * calls below; those own entrypoints record tracking objects and take
    * the same non-recursive mutex. Lock only around the retire insert. */
   for (uint32_t attempt = 0; attempt < 3 && pool == VK_NULL_HANDLE; attempt++) {
      VkDescriptorPoolSize sizes[16];
      const uint32_t scale = attempt == 0 ? 4096 : attempt == 1 ? 16384 : 65536;
      for (uint32_t i = 0; i < type_count; i++) {
         uint32_t budget = totals[i] * 4;
         if (budget < scale)
            budget = scale;
         sizes[i] = (VkDescriptorPoolSize) {
            .type = types[i],
            .descriptorCount = budget,
         };
      }
      const VkDescriptorPoolCreateInfo pool_info = {
         .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
         .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
         .maxSets = 1,
         .poolSizeCount = type_count,
         .pPoolSizes = sizes,
      };
      if (WCHECK(CreateDescriptorPool((VkDevice) device, &pool_info, NULL, &pool)) != VK_SUCCESS)
         break;
      const VkDescriptorSetAllocateInfo alloc_info = {
         .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
         .descriptorPool = pool,
         .descriptorSetCount = 1,
         .pSetLayouts = &layout,
      };
      VkResult result = dxvm_device_trampolines.AllocateDescriptorSets(
         (VkDevice) device, &alloc_info, &descriptor_set);
      if (result != VK_SUCCESS) {
         WCHECKV(DestroyDescriptorPool((VkDevice) device, pool, NULL));
         pool = VK_NULL_HANDLE;
      }
   }
   if (pool != VK_NULL_HANDLE) {
      /* Fase 2 slice 3: retire the tracked DXVM pool object created by
       * DXVM_CreateDescriptorPool above, instead of a separate
       * handle-only node. Lookup first (getter locks internally); lock
       * only around the list insert. */
      struct dxvm_descriptor_pool *wpool = get_dxvm_descriptor_pool(device, pool);
      if (wpool) {
         simple_mtx_lock(&device->resource_mutex);
         if (!wpool->in_push_list) {
            list_addtail(&wpool->retire_link, dxvm_push_pool_list(device));
            wpool->in_push_list = true;
            device->push_desc_pool_count++;
         }
         simple_mtx_unlock(&device->resource_mutex);
      }
   }

   if (pool == VK_NULL_HANDLE) {
      WLOGE("Push descriptor emulation: pool allocation failed");
      return;
   }
   dxvm_diag_scan_bc_desc(pDescriptorWrites, descriptorWriteCount, "push");

   /* The writes carried by a push descriptor call may have dstSet unset
    * (push calls ignore it).  The descriptor-set path needs the real set,
    * or the downstream driver dereferences a null descriptor set. */
   struct temporary_objects push_temp;
   list_inithead(&push_temp.objects);
   VkWriteDescriptorSet *push_writes = TEMP_ARRAY(
      device, &push_temp, VkWriteDescriptorSet, descriptorWriteCount,
      pDescriptorWrites);
   for (uint32_t i = 0; i < descriptorWriteCount; i++)
      push_writes[i].dstSet = descriptor_set;
   WCHECKV(UpdateDescriptorSets((VkDevice) device, descriptorWriteCount,
                                push_writes, 0, NULL));
   free_temp_objects(&push_temp);

   /* Binding needs a pipeline layout, which push descriptors do not
    * carry. Synthesize one per (set layout, set index): empty layouts
    * fill the preceding slots, the real layout sits at the push set
    * index. Layouts are cached on the device and freed with the
    * pools above once the queues are idle. */
   /* The list head is only valid once list_inithead ran (the device is
    * zero-allocated, i.e. a NULL head, which list iteration dereferences). */
   if (!device->push_layouts_ready) {
      simple_mtx_lock(&device->resource_mutex);
      if (!device->push_layouts_ready) {
         list_inithead(&device->push_layouts);
         device->push_layouts_ready = true;
      }
      simple_mtx_unlock(&device->resource_mutex);
   }
   VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
   list_for_each_entry(struct dxvm_push_layout, node, &device->push_layouts, link) {
      if (node->set_layout == layout && node->set_index == set) {
         pipeline_layout = node->pipeline_layout;
         break;
      }
   }
   if (pipeline_layout == VK_NULL_HANDLE && set < 32) {
      simple_mtx_lock(&device->resource_mutex);
      if (!device->push_empty_layout) {
         const VkDescriptorSetLayoutCreateInfo empty_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
         };
         WCHECK(CreateDescriptorSetLayout((VkDevice) device, &empty_info, NULL,
                                          &device->push_empty_layout));
      }
      if (device->push_empty_layout) {
         VkDescriptorSetLayout layouts[32];
         for (uint32_t i = 0; i < set; i++)
            layouts[i] = device->push_empty_layout;
         layouts[set] = layout;
         const VkPipelineLayoutCreateInfo layout_info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = set + 1,
            .pSetLayouts = layouts,
         };
         if (WCHECK(CreatePipelineLayout((VkDevice) device, &layout_info, NULL,
                                         &pipeline_layout)) == VK_SUCCESS) {
            struct dxvm_push_layout *node =
               vk_alloc(&device->vk.alloc, sizeof(*node), 8,
                        VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
            node->set_layout = layout;
            node->set_index = set;
            node->pipeline_layout = pipeline_layout;
            list_addtail(&node->link, &device->push_layouts);
         }
      }
      simple_mtx_unlock(&device->resource_mutex);
   }
   if (pipeline_layout == VK_NULL_HANDLE) {
      WLOGE("Push descriptor emulation: no pipeline layout for set %u", set);
      return;
   }
   CHECKV(CmdBindDescriptorSets(commandBuffer, pipelineBindPoint, pipeline_layout,
                                set, 1, &descriptor_set, 0, NULL));
}

static VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdBindIndexBuffer2(VkCommandBuffer commandBuffer,
                                  VkBuffer buffer,
                                  VkDeviceSize offset,
                                  VkDeviceSize size,
                                  VkIndexType indexType)
{
   CHECKV(CmdBindIndexBuffer(commandBuffer, buffer, offset, indexType));
}

/* VK_KHR_maintenance6 is faked on this driver as well. DXVK 3.x binds every
 * descriptor set through vkCmdBindDescriptorSets2 and uploads push constants
 * through vkCmdPushConstants2, and forwarding them to the Mali blob produces a
 * black window with heavy stalls. Convert both to their legacy commands.
 * VkBindDescriptorSetsInfo has no pipeline bind point: it is implied by
 * stageFlags (compute when the compute stage is present, graphics otherwise). */
static VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdBindDescriptorSets2(VkCommandBuffer commandBuffer,
                                    const VkBindDescriptorSetsInfoKHR* info)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      static unsigned bind_log_count = 0;
      if (bind_log_count++ < 40) {
         char buf[256] = {};
         int pos = 0;
         for (uint32_t i = 0; i < info->descriptorSetCount && pos < 240; i++)
            pos += snprintf(buf + pos, sizeof(buf) - pos, "%s%p", i ? "," : "", (void*)info->pDescriptorSets[i]);
         WLOGM("[BCN-BIND2] firstSet=%u count=%u stage=0x%x dynOff=%u sets=%s",
               info->firstSet, info->descriptorSetCount, info->stageFlags,
               info->dynamicOffsetCount, buf);
      }
   }
   /* The Mali driver snapshots descriptor sets at bind time. DXVK's
    * worker applies cbuffer updates after the main thread binds the
    * set, so the draw would read the stale descriptor. Re-issue the
    * tracked uniform-buffer descriptors of each set being bound
    * immediately before forwarding the bind. */
   /* Graphics binds only: compute dispatches apparently read their
    * descriptors at execution time (or DXVK orders compute cbuffer
    * updates before the bind), so flushing there only snapshots the
    * previous graphics cbuffer into the compute set. On device,
    * sim_d11_phase2_compute_uav passes with the flush disabled and
    * fails with it on, while graphics BC sampling needs it. */
   {
      VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
      /* PanVK reads descriptors at execution time like standard
       * Vulkan drivers; the flush is a Mali-blob snapshot quirk
       * workaround only. Fail-safe: keep it for Mali and unknown
       * downstreams, skip only for proven-safe PanVK. */
      if (!CHECK_FLAG("DXVM_NO_BINDFLUSH") &&
          wcb->device->physical->driver != DXVM_DRIVER_PANVK &&
          !(info->stageFlags & VK_SHADER_STAGE_COMPUTE_BIT)) {
         for (uint32_t i = 0; i < info->descriptorSetCount; i++)
            dxvm_flush_tracked_ubos((VkDevice)wcb->device, info->pDescriptorSets[i]);
      }
   }
   VkPipelineBindPoint bindPoint =
      (info->stageFlags & VK_SHADER_STAGE_COMPUTE_BIT)
         ? VK_PIPELINE_BIND_POINT_COMPUTE
         : VK_PIPELINE_BIND_POINT_GRAPHICS;
   CHECKV(CmdBindDescriptorSets(commandBuffer, bindPoint, info->layout,
                                info->firstSet, info->descriptorSetCount,
                                info->pDescriptorSets, info->dynamicOffsetCount,
                                info->pDynamicOffsets));
}

static VKAPI_ATTR void VKAPI_CALL
dxvm_emulated_CmdPushConstants2(VkCommandBuffer commandBuffer,
                                const VkPushConstantsInfoKHR* info)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && info->size >= 16) {
      static unsigned push2_count = 0;
      if (push2_count++ < 20) {
         char hex[160] = {};
         uint32_t n = info->size < 48 ? info->size : 48;
         for (uint32_t i = 0; i < n; i++)
            snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", ((const uint8_t*)info->pValues)[i]);
         WLOGM("[BCN-PUSH2] stage=0x%x off=%u size=%u data=%s",
               info->stageFlags, info->offset, info->size, hex);
      }
   }
   CHECKV(CmdPushConstants(commandBuffer, info->layout, info->stageFlags,
                           info->offset, info->size, info->pValues));
}

DXVM_GetDeviceProcAddr(VkDevice _device, const char* pName) {
   VK_FROM_HANDLE(dxvm_device, device, _device);

   /* DXVK 3.x resolves optional device entrypoints unconditionally and then
    * calls them whenever the pointer is non-NULL, ignoring whether the
    * extension was advertised. When the swapchain-maintenance1 path is turned
    * off, hide its entrypoints as well so the driver is not asked to do
    * release-images / present-timing work the Mali blob handles incorrectly. */
   if (CHECK_FLAG("DXVM_NO_SWAPCHAIN_MAINTENANCE1") && pName) {
      static const char *dxvm_blocked_entrypoints[] = {
         "vkReleaseSwapchainImagesEXT",
         "vkReleaseSwapchainImagesKHR",
         "vkGetPastPresentationTimingEXT",
         "vkGetPastPresentationTimingGOOGLE",
         "vkSetSwapchainPresentTimingQueueSizeEXT",
         "vkGetSwapchainTimingPropertiesEXT",
         "vkGetSwapchainTimeDomainPropertiesEXT",
         "vkWaitForPresentKHR",
         "vkWaitForPresent2KHR",
      };
      for (unsigned i = 0; i < sizeof(dxvm_blocked_entrypoints) / sizeof(dxvm_blocked_entrypoints[0]); i++) {
         if (strcmp(pName, dxvm_blocked_entrypoints[i]) == 0) {
            WLOG("DXVM_NO_SWAPCHAIN_MAINTENANCE1: hiding %s from vkGetDeviceProcAddr", pName);
            return NULL;
         }
      }
   }

   if (pName && strcmp(pName, "vkGetDeviceImageSubresourceLayoutKHR") == 0)
      return (PFN_vkVoidFunction) dxvm_emulated_GetDeviceImageSubresourceLayoutKHR;

   /* The Mali blob implements none of the vkGetImageSubresourceLayout2
    * family (dispatch entries are NULL). Hide those entrypoints so callers
    * fall back to the legacy core query. The KHR device-layout query is
    * emulated above and must stay visible: DXVK calls it unchecked. */
   if (pName && (strcmp(pName, "vkGetImageSubresourceLayout2") == 0 ||
                 strcmp(pName, "vkGetImageSubresourceLayout2KHR") == 0 ||
                 strcmp(pName, "vkGetImageSubresourceLayout2EXT") == 0)) {
      WLOG("DXVM: hiding %s (not implemented by driver)", pName);
      return NULL;
   }

   /* VK_KHR_maintenance5/6 are faked on this driver. DXVK resolves their
    * entrypoints unconditionally, so when the app does not really need them
    * (DXVK < 2.5) hide the pointers and let DXVK take its legacy paths.
    * vkCmdBindIndexBuffer2 in particular is called thousands of times and
    * is the main render-path difference against DXVK 1.10.3 on Mali. */
   if (CHECK_FLAG("DXVM_NO_MAINTENANCE5") && pName) {
      static const char *dxvm_blocked_m5_entrypoints[] = {
         "vkCmdBindIndexBuffer2",
         "vkCmdBindIndexBuffer2KHR",
         "vkGetRenderingAreaGranularityKHR",
         "vkGetDeviceImageSubresourceLayoutKHR",
         "vkCmdBindDescriptorSets2",
         "vkCmdBindDescriptorSets2KHR",
         "vkCmdPushConstants2",
         "vkCmdPushConstants2KHR",
         "vkCmdPushDescriptorSet2KHR",
         "vkCmdPushDescriptorSetWithTemplate2KHR",
      };
      for (unsigned i = 0; i < sizeof(dxvm_blocked_m5_entrypoints) / sizeof(dxvm_blocked_m5_entrypoints[0]); i++) {
         if (strcmp(pName, dxvm_blocked_m5_entrypoints[i]) == 0) {
            WLOG("DXVM_NO_MAINTENANCE5: hiding %s from vkGetDeviceProcAddr", pName);
            return NULL;
         }
      }
   }

   if (!CHECK_FLAG("DXVM_NO_PUSH_DESCRIPTOR") && pName &&
       !device->physical->base_supported_extensions.KHR_push_descriptor &&
       strcmp(pName, "vkCmdPushDescriptorSetKHR") == 0) {
      WLOG("DXVM: emulating vkCmdPushDescriptorSetKHR with allocated descriptor set");
      return (PFN_vkVoidFunction) dxvm_emulated_CmdPushDescriptorSetKHR;
   }

   if (!CHECK_FLAG("DXVM_NO_MAINTENANCE5") && pName &&
       (strcmp(pName, "vkCmdBindVertexBuffers2KHR") == 0 ||
        strcmp(pName, "vkCmdBindVertexBuffers2EXT") == 0)) {
      WLOG("DXVM: emulating %s with vkCmdBindVertexBuffers", pName);
      return (PFN_vkVoidFunction) dxvm_emulated_CmdBindVertexBuffers2;
   }

   if (!CHECK_FLAG("DXVM_NO_MAINTENANCE5") &&
       !CHECK_FLAG("DXVM_NO_EMULATE_BIND_INDEX_BUFFER2") && pName &&
       (strcmp(pName, "vkCmdBindIndexBuffer2KHR") == 0 ||
        strcmp(pName, "vkCmdBindIndexBuffer2") == 0)) {
      WLOG("DXVM: emulating %s with vkCmdBindIndexBuffer", pName);
      return (PFN_vkVoidFunction) dxvm_emulated_CmdBindIndexBuffer2;
   }

   /* VK_KHR_maintenance6 is faked. DXVK 3.1.1 hard-requires it and routes every
    * descriptor-set bind through vkCmdBindDescriptorSets2 and every push
    * constant through vkCmdPushConstants2; forwarding those to the Mali blob
    * yields a black window plus stalls. Keep m6 advertised (otherwise DXVK
    * refuses the device) and emulate the two commands with their legacy
    * equivalents. DXVM_NO_MAINTENANCE6=1 hides m6 for diagnostics. */
   if (pName && CHECK_FLAG("DXVM_NO_MAINTENANCE6")) {
      static const char *dxvm_blocked_m6_entrypoints[] = {
         "vkCmdBindDescriptorSets2",
         "vkCmdBindDescriptorSets2KHR",
         "vkCmdPushConstants2",
         "vkCmdPushConstants2KHR",
         "vkCmdPushDescriptorSet2KHR",
         "vkCmdPushDescriptorSetWithTemplate2KHR",
         "vkCmdSetRenderingAttachmentLocationsKHR",
         "vkCmdSetRenderingInputAttachmentIndicesKHR",
      };
      for (unsigned i = 0; i < sizeof(dxvm_blocked_m6_entrypoints) / sizeof(dxvm_blocked_m6_entrypoints[0]); i++) {
         if (strcmp(pName, dxvm_blocked_m6_entrypoints[i]) == 0) {
            WLOG("DXVM_NO_MAINTENANCE6: hiding %s from vkGetDeviceProcAddr", pName);
            return NULL;
         }
      }
   }

   if (pName && !CHECK_FLAG("DXVM_NO_MAINTENANCE6") &&
       (strcmp(pName, "vkCmdBindDescriptorSets2") == 0 ||
        strcmp(pName, "vkCmdBindDescriptorSets2KHR") == 0)) {
      WLOG("DXVM: emulating %s with vkCmdBindDescriptorSets", pName);
      return (PFN_vkVoidFunction) dxvm_emulated_CmdBindDescriptorSets2;
   }

   if (pName && !CHECK_FLAG("DXVM_NO_MAINTENANCE6") &&
       (strcmp(pName, "vkCmdPushConstants2") == 0 ||
        strcmp(pName, "vkCmdPushConstants2KHR") == 0)) {
      WLOG("DXVM: emulating %s with vkCmdPushConstants", pName);
      return (PFN_vkVoidFunction) dxvm_emulated_CmdPushConstants2;
   }

   /* VK_KHR_pipeline_library is advertised without downstream support
    * (see dxvm_setup_device_extensions). Hide its entrypoints unless
    * the downstream really enumerated it, so apps that probe for them
    * (vkd3d-proton) fall back cleanly instead of calling a dispatch
    * entry that downstream vkCreateDevice never enabled. */
   if (pName && !device->physical->base_supported_extensions.KHR_pipeline_library &&
       (strcmp(pName, "vkCreatePipelineLibraryKHR") == 0 ||
        strcmp(pName, "vkDestroyPipelineLibraryKHR") == 0)) {
      WLOG("DXVM: hiding %s (pipeline library not forwarded)", pName);
      return NULL;
   }

   return vk_device_get_proc_addr(&device->vk, pName);
}

/* DXVM_BCN_ASTC_DIAG readback: image->buffer copies recorded right after
 * each transcoded upload in DXVM_CmdCopyBufferToImage; drained (and logged)
 * at the next queue submit so the bytes the GPU actually landed in the
 * image can be compared against the transcoded staging bytes. */
struct dxvm_bcn_rb_entry {
   struct dxvm_device *wdev;
   VkDeviceMemory memory;
   uint32_t bytes;
   int fmt;
   void *dst;
   char expect16[64];
   uint32_t base_layer;
   uint32_t layers;
   uint32_t depth;
   uint32_t slice_bytes;
   char expect16_slice1[64];
};
static struct dxvm_bcn_rb_entry dxvm_bcn_rb_pending[24];
static unsigned dxvm_bcn_rb_count;

static void dxvm_bcn_rb_drain(VkQueue queue)
{
   if (!dxvm_bcn_rb_count)
      return;
   CHECKV(QueueWaitIdle(queue));
   for (unsigned i = 0; i < dxvm_bcn_rb_count; i++) {
      struct dxvm_bcn_rb_entry *e = &dxvm_bcn_rb_pending[i];
      void *data = NULL;
      VkMemoryMapInfoKHR mapInfo = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
         .memory = e->memory,
         .offset = 0,
         .size = VK_WHOLE_SIZE,
      };
      if (WCHECK(MapMemory2((VkDevice) e->wdev, &mapInfo, &data)) != VK_SUCCESS || !data)
         continue;
      WCHECKV(InvalidateMappedMemoryRanges((VkDevice) e->wdev, 1, &(VkMappedMemoryRange){
         .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
         .memory = e->memory,
         .offset = 0,
         .size = VK_WHOLE_SIZE,
      }));
      char got32[96] = {};
      uint32_t n = e->bytes < 32 ? e->bytes : 32;
      for (uint32_t hb = 0; hb < n; hb++)
         snprintf(got32 + hb * 3, sizeof(got32) - hb * 3, "%02x ", ((const uint8_t *)data)[hb]);
      WLOGM("[BCN-RB] fmt=%d dst=%p bytes=%u base=%u layers=%u depth=%u expect16=%s got32=%s",
            e->fmt, e->dst, e->bytes, e->base_layer, e->layers, e->depth, e->expect16, got32);
      if (e->depth > 1 && e->slice_bytes && e->bytes > e->slice_bytes) {
         char got16s1[64] = {};
         uint32_t n1 = e->bytes - e->slice_bytes < 16 ? e->bytes - e->slice_bytes : 16;
         for (uint32_t hb = 0; hb < n1; hb++)
            snprintf(got16s1 + hb * 3, sizeof(got16s1) - hb * 3, "%02x ", ((const uint8_t *)data)[e->slice_bytes + hb]);
         WLOGM("[BCN-RB] fmt=%d dst=%p slice1 expect16=%s got16=%s",
               e->fmt, e->dst, e->expect16_slice1, got16s1);
      }
      WCHECKV(UnmapMemory2((VkDevice) e->wdev, &(VkMemoryUnmapInfoKHR){
         .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
         .memory = e->memory,
      }));
   }
   dxvm_bcn_rb_count = 0;
}

DXVM_QueueSubmit(VkQueue _queue, uint32_t submitCount,
                    const VkSubmitInfo* pSubmits, VkFence fence)
{
   VK_FROM_HANDLE(dxvm_queue, queue, _queue);
   struct dxvm_device *device = queue->device;

   /* This implementation replaces the generated trampoline to convert DXVM
    * semaphores to their downstream handles, so it must also unwrap the
    * command buffers the way the trampoline (CHECK(QueueSubmit(...))) did;
    * otherwise the downstream driver receives DXVM command-buffer pointers.
    * A wait semaphore whose active sync is a WSI temporary (acquire, dummy
    * "already signaled") is dropped from the wait list; its signal side
    * still goes through. */
   uint32_t cb_total = 0, sem_total = 0;
   for (uint32_t i = 0; i < submitCount; i++) {
      cb_total += pSubmits[i].commandBufferCount;
      sem_total += pSubmits[i].waitSemaphoreCount + pSubmits[i].signalSemaphoreCount;
   }

   VkSubmitInfo converted_stack[8];
   VkSubmitInfo *converted = NULL;
   if (submitCount > 0)
      converted = submitCount <= ARRAY_SIZE(converted_stack)
                     ? converted_stack
                     : malloc(sizeof(VkSubmitInfo) * submitCount);
   VkCommandBuffer *cmds = cb_total ? malloc(sizeof(VkCommandBuffer) * cb_total) : NULL;
   VkSemaphore *sems = sem_total ? malloc(sizeof(VkSemaphore) * sem_total) : NULL;
   if ((submitCount && !converted) || (cb_total && !cmds) || (sem_total && !sems)) {
      if (converted && converted != converted_stack)
         free(converted);
      free(cmds);
      free(sems);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }

   uint32_t cb_off = 0, sem_off = 0;
   for (uint32_t i = 0; i < submitCount; i++) {
      converted[i] = pSubmits[i];

      uint32_t cn = 0;
      for (uint32_t j = 0; j < pSubmits[i].commandBufferCount; j++) {
         VkCommandBuffer cb = pSubmits[i].pCommandBuffers[j];
         struct dxvm_command_buffer *wcb = cb ? dxvm_command_buffer_from_handle(cb) : NULL;
         cmds[cb_off + cn++] = wcb ? wcb->dispatch_handle : VK_NULL_HANDLE;
      }
      converted[i].pCommandBuffers = cn ? &cmds[cb_off] : NULL;
      converted[i].commandBufferCount = cn;
      cb_off += cn;

      uint32_t wn = 0;
      for (uint32_t j = 0; j < pSubmits[i].waitSemaphoreCount; j++) {
         if (dxvm_semaphore_is_temporary(pSubmits[i].pWaitSemaphores[j]))
            continue;
         VkSemaphore downstream =
            dxvm_semaphore_downstream(pSubmits[i].pWaitSemaphores[j]);
         if (downstream == VK_NULL_HANDLE)
            continue;
         sems[sem_off + wn++] = downstream;
      }
      converted[i].pWaitSemaphores = wn ? &sems[sem_off] : NULL;
      converted[i].waitSemaphoreCount = wn;
      sem_off += wn;

      uint32_t sn = 0;
      for (uint32_t j = 0; j < pSubmits[i].signalSemaphoreCount; j++) {
         VkSemaphore downstream =
            dxvm_semaphore_downstream(pSubmits[i].pSignalSemaphores[j]);
         if (downstream == VK_NULL_HANDLE)
            continue;
         sems[sem_off + sn++] = downstream;
      }
      converted[i].pSignalSemaphores = sn ? &sems[sem_off] : NULL;
      converted[i].signalSemaphoreCount = sn;
      sem_off += sn;
   }

   simple_mtx_lock(&queue->resource_mutex);
   VkResult result = device->dispatch_table.QueueSubmit(
      queue->dispatch_handle, submitCount, converted, dxvm_fence_downstream(fence));
   simple_mtx_unlock(&queue->resource_mutex);

   if (converted && converted != converted_stack)
      free(converted);
   free(cmds);
   free(sems);
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
      dxvm_bcn_rb_drain(_queue);
   return result;
}

DXVM_QueueSubmit2(VkQueue _queue, uint32_t submitCount,
                     const VkSubmitInfo2* pSubmits, VkFence fence)
{
   VK_FROM_HANDLE(dxvm_queue, queue, _queue);
   struct dxvm_device *device = queue->device;

   uint32_t cb_total = 0, sem_total = 0;
   for (uint32_t i = 0; i < submitCount; i++) {
      cb_total += pSubmits[i].commandBufferInfoCount;
      sem_total += pSubmits[i].waitSemaphoreInfoCount + pSubmits[i].signalSemaphoreInfoCount;
   }

   VkSubmitInfo2 converted_stack[8];
   VkSubmitInfo2 *converted = NULL;
   if (submitCount > 0)
      converted = submitCount <= ARRAY_SIZE(converted_stack)
                     ? converted_stack
                     : malloc(sizeof(VkSubmitInfo2) * submitCount);
   VkCommandBufferSubmitInfo *cmd_infos =
      cb_total ? malloc(sizeof(VkCommandBufferSubmitInfo) * cb_total) : NULL;
   VkSemaphoreSubmitInfo *sem_infos =
      sem_total ? malloc(sizeof(VkSemaphoreSubmitInfo) * sem_total) : NULL;
   if ((submitCount && !converted) || (cb_total && !cmd_infos) || (sem_total && !sem_infos)) {
      if (converted && converted != converted_stack)
         free(converted);
      free(cmd_infos);
      free(sem_infos);
      return VK_ERROR_OUT_OF_HOST_MEMORY;
   }

   uint32_t cb_off = 0, sem_off = 0;
   for (uint32_t i = 0; i < submitCount; i++) {
      converted[i] = pSubmits[i];

      uint32_t cn = 0;
      for (uint32_t j = 0; j < pSubmits[i].commandBufferInfoCount; j++) {
         cmd_infos[cb_off + cn] = pSubmits[i].pCommandBufferInfos[j];
         VkCommandBuffer cb = pSubmits[i].pCommandBufferInfos[j].commandBuffer;
         struct dxvm_command_buffer *wcb = cb ? dxvm_command_buffer_from_handle(cb) : NULL;
         cmd_infos[cb_off + cn].commandBuffer = wcb ? wcb->dispatch_handle : VK_NULL_HANDLE;
         cn++;
      }
      converted[i].pCommandBufferInfos = cn ? &cmd_infos[cb_off] : NULL;
      converted[i].commandBufferInfoCount = cn;
      cb_off += cn;

      uint32_t wn = 0;
      for (uint32_t j = 0; j < pSubmits[i].waitSemaphoreInfoCount; j++) {
         VkSemaphore sem = pSubmits[i].pWaitSemaphoreInfos[j].semaphore;
         if (dxvm_semaphore_is_temporary(sem))
            continue;
         VkSemaphore downstream = dxvm_semaphore_downstream(sem);
         if (downstream == VK_NULL_HANDLE)
            continue;
         sem_infos[sem_off + wn] = pSubmits[i].pWaitSemaphoreInfos[j];
         sem_infos[sem_off + wn].semaphore = downstream;
         wn++;
      }
      converted[i].pWaitSemaphoreInfos = wn ? &sem_infos[sem_off] : NULL;
      converted[i].waitSemaphoreInfoCount = wn;
      sem_off += wn;

      uint32_t sn = 0;
      for (uint32_t j = 0; j < pSubmits[i].signalSemaphoreInfoCount; j++) {
         VkSemaphore downstream = dxvm_semaphore_downstream(
            pSubmits[i].pSignalSemaphoreInfos[j].semaphore);
         if (downstream == VK_NULL_HANDLE)
            continue;
         sem_infos[sem_off + sn] = pSubmits[i].pSignalSemaphoreInfos[j];
         sem_infos[sem_off + sn].semaphore = downstream;
         sn++;
      }
      converted[i].pSignalSemaphoreInfos = sn ? &sem_infos[sem_off] : NULL;
      converted[i].signalSemaphoreInfoCount = sn;
      sem_off += sn;
   }

   simple_mtx_lock(&queue->resource_mutex);
   VkResult result = device->dispatch_table.QueueSubmit2(
      queue->dispatch_handle, submitCount, converted, dxvm_fence_downstream(fence));
   simple_mtx_unlock(&queue->resource_mutex);

   if (converted && converted != converted_stack)
      free(converted);
   free(cmd_infos);
   free(sem_infos);
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG"))
      dxvm_bcn_rb_drain(_queue);
   return result;
}



DXVM_CmdExecuteCommands(VkCommandBuffer commandBuffer,
                           uint32_t commandBufferCount,
                           const VkCommandBuffer* pCommandBuffers)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   VkCommandBuffer command_buffers[commandBufferCount];

   for (int i = 0; i < commandBufferCount; i++) {
      command_buffers[i] =
         dxvm_command_buffer_from_handle(pCommandBuffers[i])->dispatch_handle;
   }
   // TODO: unwrap wcbs
   wcb->device->dispatch_table.CmdExecuteCommands(
      wcb->dispatch_handle, commandBufferCount, command_buffers);
}

/* Mali says 'prefers dedicated allocation' for most images; DXVK 1.x then allocates one VkDeviceMemory
 * per texture (= one kbase allocation = one VMA each). Clear the preference so DXVK sub-allocates from its chunks;
 * requiresDedicatedAllocation is left untouched. */
static void clear_dedicated_preference(VkMemoryRequirements2* pMemoryRequirements)
{
   vk_foreach_struct(_stype, pnext, pMemoryRequirements->pNext) {
      if (((const VkBaseInStructure *) pnext)->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS) {
         VkMemoryDedicatedRequirements* d = (VkMemoryDedicatedRequirements*) pnext;
         if (!d->requiresDedicatedAllocation) d->prefersDedicatedAllocation = VK_FALSE;
      }
   }
}

DXVM_GetImageMemoryRequirements2(VkDevice device,
                                    const VkImageMemoryRequirementsInfo2* pInfo,
                                    VkMemoryRequirements2* pMemoryRequirements)
{
   CHECKV(GetImageMemoryRequirements2(device, pInfo, pMemoryRequirements));
   if (!CHECK_FLAG("DXVM_NO_DEDICATED_CLEAR"))
      clear_dedicated_preference(pMemoryRequirements);
}

DXVM_GetBufferMemoryRequirements2(VkDevice device,
                                     const VkBufferMemoryRequirementsInfo2* pInfo,
                                     VkMemoryRequirements2* pMemoryRequirements)
{
   CHECKV(GetBufferMemoryRequirements2(device, pInfo, pMemoryRequirements));
   if (!CHECK_FLAG("DXVM_NO_DEDICATED_CLEAR"))
      clear_dedicated_preference(pMemoryRequirements);
}

DXVM_AllocateCommandBuffers(VkDevice _device,
                               const VkCommandBufferAllocateInfo* pAllocateInfo,
                               VkCommandBuffer* pCommandBuffers)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   VkCommandBuffer dispatch_handles[pAllocateInfo->commandBufferCount];
   VkResult result;
   uint32_t i;
   
   result = CHECK(AllocateCommandBuffers(_device, pAllocateInfo, dispatch_handles));
   if (result != VK_SUCCESS)
      return result;

   simple_mtx_lock(&device->resource_mutex);

   for (i = 0; i < pAllocateInfo->commandBufferCount; i++) {
      result = dxvm_command_buffer_create(device,
                                             pAllocateInfo->commandPool,
                                             dispatch_handles[i],
                                             &pCommandBuffers[i]);
      if (result != VK_SUCCESS)
         break;
      
      VK_FROM_HANDLE(dxvm_command_buffer, wcb, pCommandBuffers[i]);
   }

   if (result != VK_SUCCESS) {
      WLOGE("Failed to allocate command buffers: %d", result);
      CHECKV(FreeCommandBuffers(_device,
                                 pAllocateInfo->commandPool,
                                 pAllocateInfo->commandBufferCount,
                                 dispatch_handles));
      for (int q = 0; q < i; q++) {
         VK_FROM_HANDLE(dxvm_command_buffer, wcb, pCommandBuffers[q]);
         dxvm_command_buffer_destroy(device, wcb);
      }

      for (i = 0; i < pAllocateInfo->commandBufferCount; i++) {
         pCommandBuffers[i] = VK_NULL_HANDLE;
      }
   }

   simple_mtx_unlock(&device->resource_mutex);

   return result;
}

DXVM_FreeCommandBuffers(VkDevice _device,
                           VkCommandPool commandPool,
                           uint32_t commandBufferCount,
                           const VkCommandBuffer* pCommandBuffers)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   if (!device) {
      return;
   }
   VkCommandBuffer dispatch_handles[commandBufferCount];

   simple_mtx_lock(&device->resource_mutex);

   for (int i = 0; i < commandBufferCount; i++) {
      VK_FROM_HANDLE(dxvm_command_buffer, wcb, pCommandBuffers[i]);
      if (!wcb) {
         continue;
      }
      dispatch_handles[i] = wcb->dispatch_handle;
      dxvm_command_buffer_destroy(device, wcb);
   }

   simple_mtx_unlock(&device->resource_mutex);

   CHECKV(FreeCommandBuffers(_device, commandPool, commandBufferCount, dispatch_handles));
}

DXVM_CreateCommandPool(VkDevice device,
    const VkCommandPoolCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkCommandPool* pCommandPool) {
   VK_FROM_HANDLE(dxvm_device, _device, device);
   VkResult result = CHECK(CreateCommandPool(device, pCreateInfo, pAllocator, pCommandPool));
   struct dxvm_command_pool *pool = dxvm_command_pool_create(_device, pCreateInfo, *pCommandPool);
   pool->queue_idx = pCreateInfo->queueFamilyIndex;
   return result;
}

DXVM_DestroyCommandPool(VkDevice _device, VkCommandPool commandPool,
                           const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);

   simple_mtx_lock(&device->resource_mutex);

   list_for_each_entry_safe(struct dxvm_command_buffer, wcb,
                            &device->command_buffer_list, link) {
      if (wcb->pool == commandPool) {
         dxvm_command_buffer_destroy(device, wcb);
      }
   }

   simple_mtx_unlock(&device->resource_mutex);

   struct dxvm_command_pool *pool = get_dxvm_command_pool(device, commandPool);
   if (pool) {
      dxvm_command_pool_destroy(device, pool);
   }

   CHECKV(DestroyCommandPool(_device, commandPool, pAllocator));
}

DXVM_DestroyDevice(VkDevice _device, const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=entry");
   simple_mtx_lock(&device->resource_mutex);

   list_for_each_entry_safe(struct dxvm_command_buffer, wcb,
                            &device->command_buffer_list, link) {
      dxvm_command_buffer_destroy(device, wcb);
   }
   simple_mtx_unlock(&device->resource_mutex);

   /* Drain staging graveyard before the device-memory sweep: staging
    * entries own tracked memories, and freeing those memories here
    * first would leave the drain holding dangling handles. */
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=pre-drain");
   dxvm_drain_staging_graveyard(device);
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=pre-drain-done");
   simple_mtx_lock(&device->resource_mutex);

   list_for_each_entry_safe(struct dxvm_device_memory, mem,
                            &device->device_memory_list, link) {
      dxvm_device_memory_destroy(mem);
   }

   simple_mtx_unlock(&device->resource_mutex);

   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=cmdbufs-done");
   hash_table_u64_foreach(device->image_map, entry) {
      struct dxvm_image *obj = (struct dxvm_image *) entry.data;
      dxvm_image_destroy(device, obj);
   }
   _mesa_hash_table_u64_destroy(device->image_map);

   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=images-done");
   hash_table_u64_foreach(device->buffer_map, entry) {
      struct dxvm_buffer *obj = (struct dxvm_buffer *) entry.data;
      dxvm_buffer_destroy(device, obj);
   }
   _mesa_hash_table_u64_destroy(device->buffer_map);

   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=buffers-done");
   hash_table_u64_foreach(device->command_pool_map, entry) {
      struct dxvm_command_pool *obj = (struct dxvm_command_pool *) entry.data;
      dxvm_command_pool_destroy(device, obj);
   }
   _mesa_hash_table_u64_destroy(device->command_pool_map);

   device->queues_alive = false;
   list_for_each_entry_safe(struct vk_queue, queue, &device->vk.queues, link) {
      vk_queue_finish(queue);
      vk_free2(&device->vk.alloc, pAllocator, queue);
   }

   if (device->query_pool_map) {
      hash_table_u64_foreach(device->query_pool_map, entry) {
         struct dxvm_query_pool *obj = (struct dxvm_query_pool *) entry.data;
         dxvm_query_pool_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->query_pool_map);
      device->query_pool_map = NULL;
   }
   if (device->event_map) {
      hash_table_u64_foreach(device->event_map, entry) {
         struct dxvm_event *obj = (struct dxvm_event *) entry.data;
         dxvm_event_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->event_map);
      device->event_map = NULL;
   }
   if (device->pipeline_map) {
      hash_table_u64_foreach(device->pipeline_map, entry) {
         struct dxvm_pipeline *obj = (struct dxvm_pipeline *) entry.data;
         dxvm_pipeline_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->pipeline_map);
      device->pipeline_map = NULL;
   }
   if (device->pipeline_cache_map) {
      hash_table_u64_foreach(device->pipeline_cache_map, entry) {
         struct dxvm_pipeline_cache *obj = (struct dxvm_pipeline_cache *) entry.data;
         dxvm_pipeline_cache_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->pipeline_cache_map);
      device->pipeline_cache_map = NULL;
   }
   if (device->shader_module_map) {
      hash_table_u64_foreach(device->shader_module_map, entry) {
         struct dxvm_shader_module *obj = (struct dxvm_shader_module *) entry.data;
         dxvm_shader_module_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->shader_module_map);
      device->shader_module_map = NULL;
   }
   if (device->descriptor_set_map) {
      hash_table_u64_foreach(device->descriptor_set_map, entry) {
         struct dxvm_descriptor_set *obj = (struct dxvm_descriptor_set *) entry.data;
         dxvm_descriptor_set_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->descriptor_set_map);
      device->descriptor_set_map = NULL;
   }
   if (device->descriptor_set_layout_map) {
      hash_table_u64_foreach(device->descriptor_set_layout_map, entry) {
         struct dxvm_descriptor_set_layout *obj = (struct dxvm_descriptor_set_layout *) entry.data;
         dxvm_descriptor_set_layout_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->descriptor_set_layout_map);
      device->descriptor_set_layout_map = NULL;
   }
   if (device->descriptor_pool_map) {
      hash_table_u64_foreach(device->descriptor_pool_map, entry) {
         struct dxvm_descriptor_pool *obj = (struct dxvm_descriptor_pool *) entry.data;
         dxvm_descriptor_pool_destroy(device, obj);
      }
      _mesa_hash_table_u64_destroy(device->descriptor_pool_map);
      device->descriptor_pool_map = NULL;
   }

   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY stage=pools-done queues-alive=%d", device->queues_alive);
   if (device->dispatch_handle != VK_NULL_HANDLE) {
      device->dispatch_table.DestroyDevice(device->
         dispatch_handle, pAllocator);
   }
   simple_mtx_destroy(&device->registry_mutex);
   simple_mtx_destroy(&device->resource_mutex);
   vk_device_finish(&device->vk);
   vk_free2(&device->vk.alloc, pAllocator, device);
}

static uint64_t
unwrap_device_object(VkObjectType objectType,
                     uint64_t objectHandle)
{
   switch(objectType) {
   case VK_OBJECT_TYPE_DEVICE:
      return (uint64_t)(uintptr_t)dxvm_device_from_handle((VkDevice)(uintptr_t)objectHandle)->dispatch_handle;
   case VK_OBJECT_TYPE_QUEUE:
      return (uint64_t)(uintptr_t)dxvm_queue_from_handle((VkQueue)(uintptr_t)objectHandle)->dispatch_handle;
   case VK_OBJECT_TYPE_COMMAND_BUFFER:
      return (uint64_t)(uintptr_t)dxvm_command_buffer_from_handle((VkCommandBuffer)(uintptr_t)objectHandle)->dispatch_handle;
   default:
      return objectHandle;
   }
}

DXVM_SetPrivateData(VkDevice _device, VkObjectType objectType,
                       uint64_t objectHandle,
                       VkPrivateDataSlot privateDataSlot,
                       uint64_t data) {
   uint64_t object_handle = unwrap_device_object(objectType, objectHandle);
   return CHECK(SetPrivateData(_device,
      objectType, object_handle, privateDataSlot, data));
}

DXVM_GetPrivateData(VkDevice _device, VkObjectType objectType,
                       uint64_t objectHandle,
                       VkPrivateDataSlot privateDataSlot,
                       uint64_t* pData) {
   uint64_t object_handle = unwrap_device_object(objectType, objectHandle);
   CHECKV(GetPrivateData(_device, objectType, object_handle, privateDataSlot, pData));
}

// Helper function to create and add a pool
static VkResult add_new_temp_pool_to_buffer(struct dxvm_buffer *wbuf) {
   // TODO: move this into our gc system
   struct dxvm_device *device = wbuf->device;
   VkDescriptorPool new_pool_handle;
   VkDescriptorPoolSize pool_sizes[3] = {
      {
         .type = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
         .descriptorCount = 32 // Sufficient for 32 sets, each needing one
      },
      {
         .type = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
         .descriptorCount = 32 // Sufficient for 32 sets, each needing one
      },
      {
         .type = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
         .descriptorCount = 32 // Sufficient for 32 sets, each needing one
      },
   };

   const VkDescriptorPoolCreateInfo create_info = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
      .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
      .maxSets = 32, // A reasonable number for one command buffer's temp usage
      .poolSizeCount = 3,
      .pPoolSizes = pool_sizes,
   };

   VkResult result = WCHECK(CreateDescriptorPool((VkDevice) device, &create_info, NULL, &new_pool_handle));
   if (result == VK_SUCCESS) {
      struct dxvm_buffer_descriptor_pool *new_pool_node =
         vk_alloc(&wbuf->device->vk.alloc, sizeof(struct dxvm_buffer_descriptor_pool), 8,
                  VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
      new_pool_node->pool = new_pool_handle;
      list_addtail(&new_pool_node->link, &wbuf->temp_descriptor_pools);
      WLOG("Total of %d temp descriptor pools created for buffer %d (%p)", list_length(&wbuf->temp_descriptor_pools), wbuf->obj_id, wbuf->dispatch_handle);
   }
   return result;
}

static void free_temp_pool_from_buffer(VkDevice device, struct dxvm_buffer* wbuf) {
   // // Clean up temporary descriptor pools associated with this command buffer
   if (!list_is_empty(&wbuf->temp_descriptor_pools)) {
      list_for_each_entry_safe(struct dxvm_buffer_descriptor_pool, pool_node, &wbuf->temp_descriptor_pools, link) {
         WCHECKV(DestroyDescriptorPool(device, pool_node->pool, NULL));
         list_del(&pool_node->link);
         vk_free(&wbuf->device->vk.alloc, pool_node);
      }
   }
}

DXVM_CreateBuffer(
   VkDevice device,
   const VkBufferCreateInfo* pCreateInfo,
   const VkAllocationCallbacks* pAllocator,
   VkBuffer* pBuffer)
{
   VK_FROM_HANDLE(dxvm_device, base, device);
   // Add storage bit to createInfo (diag: DXVM_NO_BUFFER_STORAGE=1 disables)
   VkBufferCreateInfo _pCreateInfo = *pCreateInfo;
   if (!CHECK_FLAG("DXVM_NO_BUFFER_STORAGE"))
      _pCreateInfo.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
   VkResult result = CHECK(CreateBuffer(device, &_pCreateInfo, pAllocator, pBuffer));
   /* Fase 4 slice 3: register only on success — a failed create must not
    * leave a tracked object for a handle that never existed. */
   if (result != VK_SUCCESS)
      return result;
   dxvm_buffer *wbuf = dxvm_buffer_create(base, &_pCreateInfo, *pBuffer);
   if (wbuf == NULL) {
      WLOGE("dxvm_buffer_create failed");
      return vk_error(&base->vk, VK_ERROR_OUT_OF_HOST_MEMORY);
   }
   list_inithead(&wbuf->temp_descriptor_pools);
   return result;
}

DXVM_DestroyBuffer(VkDevice device,
                      VkBuffer buffer,
                      const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, _device, device);
   // Also free up all of the intermediate resources

   if (buffer == VK_NULL_HANDLE) {
      WLOGE("dxvm_DestroyBuffer: null buffer");
      return;
   }

   CHECKV(DestroyBuffer(device, buffer, pAllocator));

   struct dxvm_buffer *wbuf = get_dxvm_buffer(_device, buffer);
   if (!wbuf) {
      WLOGE("dxvm_DestroyBuffer: Buffer not tracked");
      return;
   }
   // Destroy all staging resources
   free_temp_pool_from_buffer(device, wbuf);
   dxvm_buffer_destroy(_device, wbuf);
}

DXVM_BindBufferMemory(VkDevice device, 
   VkBuffer buffer,
   VkDeviceMemory memory,
   VkDeviceSize memoryOffset) {

   VkBindBufferMemoryInfo bind = {
      .sType         = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO,
      .buffer        = buffer,
      .memory        = memory,
      .memoryOffset  = memoryOffset,
   };

   return WCHECK(BindBufferMemory2(device, 1, &bind));
}

DXVM_BindBufferMemory2(
    VkDevice device,
    uint32_t bindInfoCount,
    const VkBindBufferMemoryInfo* pBindInfos)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);

   if (bindInfoCount == 0 || pBindInfos == NULL) {
      WLOGE("dxvm_BindBufferMemory2 called with no bind infos");
      return vk_error(&wdev->vk, VK_ERROR_INVALID_EXTERNAL_HANDLE);
   }

   // Track all of the bindInfos
   for (uint32_t i = 0; i < bindInfoCount; i++) {
      dxvm_buffer *_buffer = get_dxvm_buffer(wdev, pBindInfos[i].buffer);
      if (!_buffer) {
         WLOG("dxvm_BindBufferMemory2: buffer %p not tracked", pBindInfos[i].buffer);
         // return vk_error(&_device->vk, VK_ERROR_INVALID_EXTERNAL_HANDLE);
         // TODO(leegao): figure out what's going wrong here, but there are reports of this
         continue;
      }
      _buffer->memory = pBindInfos[i].memory;
      _buffer->memoryOffset = pBindInfos[i].memoryOffset;
   }

   return CHECK(BindBufferMemory2(device, bindInfoCount, pBindInfos));
}

// Helper function to find a suitable memory type
static uint32_t FindMemoryType(VkPhysicalDevice physicalDevice, uint32_t typeFilter, VkMemoryPropertyFlags properties) {
   VkPhysicalDeviceMemoryProperties memProperties;
   WPCHECKV(GetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties));

   for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
      if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
         return i;
      }
   }

   WLOGE("Failed to find suitable memory type for filter=%x and properties=%x\n", typeFilter, properties);
   return -1;
}

static VkResult CreateConstantsUniformBuffer(
   struct dxvm_device* _device,
   VkDeviceSize size,
   VkBuffer* buffer,
   VkDeviceMemory* bufferMemory) {
   VkDevice device = (VkDevice) _device;
   struct dxvm_physical_device* physicalDevice = _device->physical;

   VkResult result;
   VkBufferCreateInfo bufferInfo = {0};
   bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bufferInfo.size = size;
   bufferInfo.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
   bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

   result = WCHECK(CreateBuffer(device, &bufferInfo, NULL, buffer));
   if (result != VK_SUCCESS)
      return result;

   VkMemoryRequirements memRequirements;
   WCHECKV(GetBufferMemoryRequirements(device, *buffer, &memRequirements));

   VkMemoryAllocateInfo allocInfo = {0};
   allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   allocInfo.allocationSize = memRequirements.size;
   allocInfo.memoryTypeIndex = FindMemoryType((VkPhysicalDevice) physicalDevice, memRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);

   result = WCHECK(AllocateMemory(device, &allocInfo, NULL, bufferMemory));
   if (result != VK_SUCCESS) {
      return result;
   }

   return WCHECK(BindBufferMemory(device, *buffer, *bufferMemory, 0));
}

static VkResult InterceptorState_Init(InterceptorState* state, VkDevice device, size_t spv_size, const uint32_t* spv_code, bool use_image_view, int bc_mode) {
   VkResult result;
   VK_FROM_HANDLE(dxvm_device, _device, device);
   VkDescriptorSetLayoutBinding setLayoutBinding[3] = {
      {
         .binding = 0,
         .descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
      },
      {
         .binding = 1,
         .descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
      },
      {
         .binding = 2,
         .descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
      }
   };

   int bindingCount = 2;

   if (bc_mode == 7) {
      bindingCount = 3;

      CreateConstantsUniformBuffer(
         _device,
         sizeof(Bc7Constants),
         &state->constantsBuffer,      // Pass pointers to be filled
         &state->constantsBufferMemory // Pass pointers to be filled
      );

      void* data;
      VkMemoryMapInfoKHR mapInfoSrc = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
         .memory = state->constantsBufferMemory,
         .offset = 0,
         .size = sizeof(Bc7Constants),
      };
      VkResult result = WCHECK(MapMemory2(device, &mapInfoSrc, &data));
      if (result != VK_SUCCESS) {
         return result;
      }
      Bc7Constants bc7_uniform_constants;
      populate_bc7_decoding_constants(&bc7_uniform_constants);
      memcpy(data, &bc7_uniform_constants, sizeof(Bc7Constants));
      WCHECKV(UnmapMemory(device, state->constantsBufferMemory));
   } else if (bc_mode == 6) {
      bindingCount = 3;

      CreateConstantsUniformBuffer(
         _device,
         sizeof(Bc6Constants),
         &state->constantsBuffer,      // Pass pointers to be filled
         &state->constantsBufferMemory // Pass pointers to be filled
      );

      void* data;
      VkMemoryMapInfoKHR mapInfoSrc = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
         .memory = state->constantsBufferMemory,
         .offset = 0,
         .size = sizeof(Bc6Constants),
      };
      VkResult result = WCHECK(MapMemory2(device, &mapInfoSrc, &data));
      if (result != VK_SUCCESS) {
         return result;
      }
      Bc6Constants bc6_uniform_constants;
      populate_bc6_decoding_constants(&bc6_uniform_constants);
      memcpy(data, &bc6_uniform_constants, sizeof(Bc6Constants));
      WCHECKV(UnmapMemory(device, state->constantsBufferMemory));
   }

   if (use_image_view) {
      setLayoutBinding[1].descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
   }

   VkDescriptorSetLayoutCreateInfo setLayoutCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
      .bindingCount = bindingCount,
      .pBindings = setLayoutBinding,
   };
   result = WCHECK(CreateDescriptorSetLayout(device, &setLayoutCreateInfo, NULL, &state->descriptorSetLayout));
   if (result != VK_SUCCESS) return result;

   VkPushConstantRange pushConstantRange = {
      .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
      .offset = 0,
      .size = sizeof(PushConstantData),
   };

   VkPipelineLayoutCreateInfo pipelineLayoutCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
      .setLayoutCount = 1,
      .pSetLayouts = &state->descriptorSetLayout,
      .pushConstantRangeCount = 1,
      .pPushConstantRanges = &pushConstantRange,
   };
   result = WCHECK(CreatePipelineLayout(device, &pipelineLayoutCreateInfo, NULL, &state->pipelineLayout));
   if (result != VK_SUCCESS) return result;

   // TEST: run a debug run of the pass of the lowering pass on the compute shader
   if (CHECK_FLAG("OPT_SHADERS")) {
      struct SpirvCode spirv_code = { 0 };
      optimize_spirv_for_size(spv_code, spv_size / sizeof(uint32_t), &spirv_code);
      spv_size = spirv_code.spirv_word_count * 4;
      spv_code = spirv_code.spirv_code;
   }

   VkShaderModule computeShaderModule;
   VkShaderModuleCreateInfo shaderModuleCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
      .codeSize = spv_size,
      .pCode = (const uint32_t*)spv_code,
   };
   result = WCHECK(CreateShaderModule(device, &shaderModuleCreateInfo, NULL, &computeShaderModule));
   if (result != VK_SUCCESS) return result;

   VkComputePipelineCreateInfo pipelineCreateInfo = {
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .layout = state->pipelineLayout,
      .stage = {
         .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_COMPUTE_BIT,
         .module = computeShaderModule,
         .pName = "main",
      }
   };
   result = WCHECK(CreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineCreateInfo, NULL, &state->pipeline));
   WCHECKV(DestroyShaderModule(device, computeShaderModule, NULL));
   return result;
}

// TODO: deprecate this pass in the future
static VkResult CreateStagingBuffer(
   struct dxvm_device* _device,
   VkDeviceSize size,
   VkBufferUsageFlags usage,
   VkMemoryPropertyFlags properties,
   VkBuffer* buffer,
   VkDeviceMemory* bufferMemory) {
   VkDevice device = (VkDevice) _device;
   struct dxvm_physical_device* physicalDevice = _device->physical;

   VkResult result;
   VkBufferCreateInfo bufferInfo = {0};
   bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   bufferInfo.size = size;
   bufferInfo.usage = usage;
   bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

   result = WCHECK(CreateBuffer(device, &bufferInfo, NULL, buffer));
   if (result != VK_SUCCESS)
      return result;

   VkMemoryRequirements memRequirements;
   WCHECKV(GetBufferMemoryRequirements(device, *buffer, &memRequirements));

   VkMemoryAllocateInfo allocInfo = {0};
   allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   allocInfo.allocationSize = memRequirements.size;
   allocInfo.memoryTypeIndex = FindMemoryType((VkPhysicalDevice) physicalDevice, memRequirements.memoryTypeBits, properties);

   result = WCHECK(AllocateMemory(device, &allocInfo, NULL, bufferMemory));
   if (result != VK_SUCCESS) {
      return result;
   }

   return WCHECK(BindBufferMemory(device, *buffer, *bufferMemory, 0));
}

static int FindComputeQueueFamilies(struct dxvm_physical_device* physical_device) {
   // First, query the number of queue families available.
   uint32_t queueFamilyCount = 0;
   WPCHECKV(GetPhysicalDeviceQueueFamilyProperties(
   (VkPhysicalDevice) physical_device, &queueFamilyCount, NULL));

   VkQueueFamilyProperties queueFamilies[32];
   WPCHECKV(GetPhysicalDeviceQueueFamilyProperties(
   (VkPhysicalDevice) physical_device, &queueFamilyCount, queueFamilies));

   int i = 0;
   for (int i = 0; i < queueFamilyCount; i++) {
      if (queueFamilies[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
         return i;
      }
   }
   return -1; // No compute queue family found
}


static void GetQueueForCompute(struct dxvm_device* _device, struct dxvm_queue** pQueue) {
   // struct vk_device* device = &_device->vk;
   static int compute_index = -1; 
   if (compute_index < 0) {
      compute_index = FindComputeQueueFamilies(_device->physical);
   }

   if (compute_index < 0) {
      WLOG("ERROR: No compute queue family found");
      *pQueue = NULL;
      return;
   }

   struct vk_queue *queue = NULL;
   for (int i = 0; i < _device->queueCount; i++) {
      struct dxvm_queue *iter = _device->queues[i];
      if (iter->vk.queue_family_index == compute_index) {
         *pQueue = iter;
         return;
      }
   }

   *pQueue = NULL;
}

static VkResult SubmitOneTimeCommands(
   struct dxvm_device* _device,
   VkCommandPool commandPool,
   struct dxvm_queue* queue,
   void (*recordCommands)(struct dxvm_command_buffer*, void*),
   void* pUserData
) {
   _Atomic static int counter = 0;
   int id = counter++;
   WLOGD("Submitting one-time commands for id=%d", id);
   VkResult result;
   VkDevice device = (VkDevice) _device;
   VkCommandBufferAllocateInfo allocInfo = { 0 };
   allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
   allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
   allocInfo.commandPool = commandPool;
   allocInfo.commandBufferCount = 1;

   VkCommandBuffer commandBuffer;
   result = WCHECK(AllocateCommandBuffers(device, &allocInfo, &commandBuffer));
   if (result != VK_SUCCESS) {
      WLOGE("Failed to allocate command buffers");
      return result;
   }

   VkCommandBufferBeginInfo beginInfo = { 0 };
   beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

   result = WCHECK(BeginCommandBuffer(commandBuffer, &beginInfo));
   if (result != VK_SUCCESS) {
      return result;
   };

   recordCommands((struct dxvm_command_buffer*) commandBuffer, pUserData);

   result = WCHECK(EndCommandBuffer(commandBuffer));
   if (result != VK_SUCCESS) {
      return result;
   }

   VkSubmitInfo submitInfo = { 0 };
   submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   submitInfo.commandBufferCount = 1;
   submitInfo.pCommandBuffers = &commandBuffer;

   VkFence fence;
   VkFenceCreateInfo fenceInfo = { 0 };
   fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
   result = WCHECK(CreateFence(device, &fenceInfo, NULL, &fence));
   if (result != VK_SUCCESS) {
      return result;
   }

   WLOGD("Submitting command buffer to queue %p for id=%d", queue, id);
   result = WCHECK(QueueSubmit((VkQueue) queue, 1, &submitInfo, fence));
   if (result != VK_SUCCESS) {
      return result;
   }

   WLOGD("Waiting for fence %p for id=%d", fence, id);
   result = WCHECK(WaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
   if (result != VK_SUCCESS) {
      return result;
   }
   WLOGD("Command buffer execution completed for id=%d", id);

   WCHECKV(DestroyFence(device, fence, NULL));
   WCHECKV(FreeCommandBuffers(device, commandPool, 1, &commandBuffer));
   return VK_SUCCESS;
}

// Takes in the srcBuffer and decompresses it into a staging buffer
// Both buffers must be bound to memory and are host visible (for mapping)
// This is the software fallback for BCn decompression that aren't implemented by the compute shader
static VkResult HostSideDecompression(
      struct dxvm_device* _device,
      dxvm_buffer* srcBuffer,
      VkDeviceMemory dstMemory,
      const VkBufferImageCopy* region,
      VkFormat in_format,
      bool is_striped
) {
   // Map the source buffer
   void* srcData;
   VkMemoryMapInfoKHR mapInfoSrc = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
      .memory = srcBuffer->memory,
      .offset = srcBuffer->memoryOffset,
      .size = VK_WHOLE_SIZE,
   }; 
   VkResult result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoSrc, &srcData)); 
   if (result != VK_SUCCESS) {
      WLOGE("ERROR: Failed to map source buffer memory: %d", result);
      return result;
   }

   // Map the destination memory
   void* dstData;
   VkMemoryMapInfoKHR mapInfoDst = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
      .memory = dstMemory,
      .offset = 0,
      .size = region->imageExtent.width * region->imageExtent.height * get_bc_target_size(_device->physical, in_format),
   };
   result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoDst, &dstData));
   if (result != VK_SUCCESS) {
      goto final;
   }

   // Decompress the data from srcData to dstData
   BCnDecompression(
      in_format,
      srcData,
      dstData,
      region,
      is_striped
   );

   // Upload a magenta color for debugging
   // uint32_t* dstPixels = (uint32_t*) dstData;
   // size_t pixelCount = region->imageExtent.width * region->imageExtent.height;
   // for (size_t i = 0; i < pixelCount; ++i) {
   //    dstPixels[i] = 0xFFFF00FF; // Magenta color in RGBA format
   // }

   VkMappedMemoryRange flushRange = {
      .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
      .memory = dstMemory,
      .offset = 0,
      .size = VK_WHOLE_SIZE,
   };
   result = WCHECK(FlushMappedMemoryRanges((VkDevice) _device, 1, &flushRange));

   WCHECKV(UnmapMemory((VkDevice) _device, dstMemory));
final:
   // TODO: this breaks some applications that maps the srcBuffer, e.g. 32bit emulated placeAddr
   // WCHECKV(UnmapMemory((VkDevice) _device, srcBuffer->memory));
   return result;
}

static VkDeviceSize calculate_bc_copy_size(const VkBufferImageCopy* region, uint32_t block_size_in_bytes) {
    // For BC1 (and other BC formats), the block dimensions are 4x4 texels.
    uint32_t copy_extent_in_blocks_x = (region->imageExtent.width + 3) / 4;
    uint32_t copy_extent_in_blocks_y = (region->imageExtent.height + 3) / 4;

    VkDeviceSize row_pitch_in_bytes;
    if (region->bufferRowLength == 0) {
        row_pitch_in_bytes = copy_extent_in_blocks_x * block_size_in_bytes;
    } else {
        uint32_t row_length_in_blocks = region->bufferRowLength / 4;
        row_pitch_in_bytes = row_length_in_blocks * block_size_in_bytes;
    }
    VkDeviceSize last_row_size_in_bytes = copy_extent_in_blocks_x * block_size_in_bytes;
    VkDeviceSize offset_to_last_row = (copy_extent_in_blocks_y - 1) * row_pitch_in_bytes;

    return offset_to_last_row + last_row_size_in_bytes;
}

struct CmdComputeShaderForDecompressionArgs {
   struct dxvm_device* _device;
   struct dxvm_image* wimg;
   VkBuffer srcBuffer;
   VkImage dstImage;
   VkImageLayout dstImageLayout;
   VkBuffer stagingBuffer;
   const VkBufferImageCopy* region;
   struct InterceptorState* state;
   bool use_image_view;
};

static void CmdComputeShaderForDecompression(
    struct dxvm_command_buffer* _commandBuffer,
    struct CmdComputeShaderForDecompressionArgs* pArgs)
{
   struct dxvm_device* _device = pArgs->_device;
   struct dxvm_image* wimg = pArgs->wimg;
   VkBuffer srcBuffer = pArgs->srcBuffer;
   VkImageLayout dstImageLayout = pArgs->dstImageLayout;
   VkBuffer stagingBuffer = pArgs->stagingBuffer;
   const VkBufferImageCopy* region = pArgs->region;
   VkImage dstImage = wimg->dispatch_handle;
   struct InterceptorState* state = pArgs->state;
   VkCommandBuffer commandBuffer = _commandBuffer->dispatch_handle;
   bool use_image_view = pArgs->use_image_view;
   VkResult result;

   WLOG("CmdComputeShaderForDecompression: srcBuffer = %p, dstImage = %p", srcBuffer, dstImage);
   struct dxvm_buffer* wbuf = get_dxvm_buffer(_device, srcBuffer);
   if (!wbuf) {
      WLOGE("CmdComputeShaderForDecompression: srcBuffer not tracked");
      return;
   }

   // If using image view output, we need to transition the image to the appropriate layout
   if (use_image_view) {   
      VkImageMemoryBarrier imageBarrier = {
         .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_NONE,
         .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .newLayout = VK_IMAGE_LAYOUT_GENERAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = dstImage,
         .subresourceRange = {
            .aspectMask = region->imageSubresource.aspectMask,
            .baseMipLevel = region->imageSubresource.mipLevel,
            .levelCount = 1,
            .baseArrayLayer = region->imageSubresource.baseArrayLayer,
            .layerCount = region->imageSubresource.layerCount,
         }
      };

      WCHECKV(CmdPipelineBarrier((VkCommandBuffer) _commandBuffer,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 0, NULL, 0, NULL, 1, &imageBarrier));
   }

   // Use the descriptor pool from this buffer
   simple_mtx_lock(&wbuf->resource_mutex);
   VkDescriptorSet descriptorSet;
   if (list_is_empty(&wbuf->temp_descriptor_pools)) {
      // The current pool is full or fragmented, create a new one for this command buffer
      result = add_new_temp_pool_to_buffer(wbuf);
      if (result != VK_SUCCESS) {
         WLOGE("Failed to allocate temp descriptor pool for buffer %d: %d", wbuf->obj_id, result);
         simple_mtx_unlock(&wbuf->resource_mutex);
         return;
      }
   }
   struct dxvm_buffer_descriptor_pool *last_pool_node =
      list_last_entry(&wbuf->temp_descriptor_pools, struct dxvm_buffer_descriptor_pool, link);

   VkDescriptorSetAllocateInfo allocInfo = {
      .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
      .descriptorPool = last_pool_node->pool,
      .descriptorSetCount = 1,
      .pSetLayouts = &state->descriptorSetLayout,
   };
   result = dxvm_device_trampolines.AllocateDescriptorSets((VkDevice) _device, &allocInfo, &descriptorSet);
   if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL) {
      // The current pool is full or fragmented, create a new one for this command buffer
      WLOG("Descriptor pool exhausted, creating a new one for buffer %d", wbuf->obj_id);
      result = add_new_temp_pool_to_buffer(wbuf);
      if (result != VK_SUCCESS) {
         WLOGE("Failed to allocate temp descriptor pool for buffer %d: %d", wbuf->obj_id, result);
         simple_mtx_unlock(&wbuf->resource_mutex);
         return;
      }
      last_pool_node = list_last_entry(&wbuf->temp_descriptor_pools, struct dxvm_buffer_descriptor_pool, link);
      allocInfo.descriptorPool = last_pool_node->pool;
      result = dxvm_device_trampolines.AllocateDescriptorSets((VkDevice) _device, &allocInfo, &descriptorSet);
   }
   simple_mtx_unlock(&wbuf->resource_mutex);

   // If it still fails, there's a bigger problem.
   if (result != VK_SUCCESS) {
      WLOGE("Failed to allocate descriptor set for BCn decompression: %d", result);
      return;
   }

   bool is_bc1 = wimg->original_format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && wimg->original_format <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
   bool is_bc4 = wimg->original_format == VK_FORMAT_BC4_UNORM_BLOCK || wimg->original_format == VK_FORMAT_BC4_SNORM_BLOCK;
   bool is_bc6 = wimg->original_format == VK_FORMAT_BC6H_UFLOAT_BLOCK || wimg->original_format == VK_FORMAT_BC6H_SFLOAT_BLOCK;
   bool is_bc7 = wimg->original_format == VK_FORMAT_BC7_UNORM_BLOCK || wimg->original_format == VK_FORMAT_BC7_SRGB_BLOCK;

   VkDescriptorType dstDescriptorType;

   // Calculate the buffer size for an image
   // Normally 4x4 block is compressed to 16 bytes (1bpp), except for BC1 and BC4 (0.5 bpp)
   uint32_t srcBufferSize = calculate_bc_copy_size(region, 16);
   if (is_bc1 || is_bc4) {
      srcBufferSize = calculate_bc_copy_size(region, 8);
   }

   VkDescriptorBufferInfo srcBufferInfo = {
      .buffer = srcBuffer,
      .offset = region->bufferOffset,
      .range = VK_WHOLE_SIZE,
   };

   VkDescriptorBufferInfo uniformConstantBufferInfo = {
      .buffer = state->constantsBuffer,
      .offset = 0,
      .range = is_bc7 ? sizeof(Bc7Constants) : (is_bc6 ? sizeof(Bc6Constants) : 0),
   };

   VkWriteDescriptorSet writeSet[3] = {
      {
         .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = descriptorSet,
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
         .pBufferInfo = &srcBufferInfo,
      },
      {
         .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = descriptorSet,
         .dstBinding = 1,
         .descriptorCount = 1,
      },
      {
         .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = descriptorSet,
         .dstBinding = 2,
         .descriptorCount = 1,
         .descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
         .pBufferInfo = &uniformConstantBufferInfo,
      }
   };

   VkDescriptorImageInfo dstImageInfo = { 0 };
   VkDescriptorBufferInfo dstBufferInfo = { 0 };

   if (use_image_view) {
      VkImageViewCreateInfo viewCreateInfo = {
         .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
         .image = dstImage,
         .viewType = VK_IMAGE_VIEW_TYPE_2D,
         .format = unwrap_vk_format(_device, wimg->original_format),
         .subresourceRange = {
            .aspectMask = region->imageSubresource.aspectMask,
            .baseMipLevel = region->imageSubresource.mipLevel,
            .levelCount = 1,
            .baseArrayLayer = region->imageSubresource.baseArrayLayer,
            .layerCount = region->imageSubresource.layerCount,
         },
      };
      
      VkImageView dstImageView;
      result = WCHECK(CreateImageView((VkDevice) _device, &viewCreateInfo, NULL, &dstImageView));
      if (result != VK_SUCCESS) {
         return;
      }

      // Track this image view so it can be cleaned up when the image is cleaned up
      WLOGD("Tracking stagingImageView (%p) for %d", dstImageView, wimg->obj_id);
      TRACK_STAGING(_device, IMAGE_VIEW, dstImageView, wimg);

      dstImageInfo.imageView = dstImageView;
      dstImageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
      writeSet[1].pImageInfo = &dstImageInfo;
      writeSet[1].descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
   } else {
      dstBufferInfo.buffer = stagingBuffer;
      dstBufferInfo.offset = 0;
      dstBufferInfo.range = VK_WHOLE_SIZE;
      writeSet[1].pBufferInfo = &dstBufferInfo;
      writeSet[1].descriptorType = (VkDescriptorType)dxvm_desc_type_to_app(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
   }

   int writeSetCount = is_bc6 || is_bc7 ? 3 : 2;
   WCHECKV(UpdateDescriptorSets((VkDevice) _device, writeSetCount, writeSet, 0, NULL));

   WCHECKV(CmdBindPipeline((VkCommandBuffer) _commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, state->pipeline));

   WCHECKV(CmdBindDescriptorSets((VkCommandBuffer) _commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                           state->pipelineLayout, 0, 1, &descriptorSet, 0, NULL));

   PushConstantData pushConstants = {
         .srcFormat = wimg->original_format,
         .srcRowLength = (region->bufferRowLength == 0) ? region->imageExtent.width : region->bufferRowLength,
         .srcImageHeight = (region->bufferImageHeight == 0) ? region->imageExtent.height : region->bufferImageHeight,
         .imageOffsetX = region->imageOffset.x,
         .imageOffsetY = region->imageOffset.y,
         .imageExtentX = region->imageExtent.width,
         .imageExtentY = region->imageExtent.height,
         .srcBufferSize = srcBufferSize,
         .unsupportedBitsBc = get_unsupported_bcn_masks(),
         .watercoloredBitsBc = get_watermarked_bcn_masks(),
         .watermarkerSize = get_watermark_size(),
   };

   WCHECKV(CmdPushConstants((VkCommandBuffer) _commandBuffer, state->pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                     0, sizeof(PushConstantData), &pushConstants));

   uint32_t groupCountX = (region->imageExtent.width + 7) / 8;
   uint32_t groupCountY = (region->imageExtent.height + 7) / 8;
   WCHECKV(CmdDispatch((VkCommandBuffer) _commandBuffer, groupCountX, groupCountY, 1));


   // If using image view output, we need to transition the image back to the destination layout
   if (use_image_view) {   
      VkImageMemoryBarrier imageBarrier = {
         .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
         .newLayout = dstImageLayout,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = dstImage,
         .subresourceRange = {
            .aspectMask = region->imageSubresource.aspectMask,
            .baseMipLevel = region->imageSubresource.mipLevel,
            .levelCount = 1,
            .baseArrayLayer = region->imageSubresource.baseArrayLayer,
            .layerCount = region->imageSubresource.layerCount,
         }
      };

      WCHECKV(CmdPipelineBarrier((VkCommandBuffer) _commandBuffer,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           0, 0, NULL, 0, NULL, 1, &imageBarrier));
   }
}

static VkResult CreateBcnCommandBuffer(struct dxvm_device* device, struct dxvm_command_buffer* wcb) {
   VkResult result;
   VkCommandBufferAllocateInfo allocInfo = { 0 };
   allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
   allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
   allocInfo.commandPool = device->computePool;
   allocInfo.commandBufferCount = 1;

   VkCommandBuffer bcnBuffer;
   VkFence bcnBufferFinished;
   VkSemaphore bcnBufferFinishedSemaphore;

   result = WCHECK(AllocateCommandBuffers((VkDevice) device, &allocInfo, &bcnBuffer));
   if (result != VK_SUCCESS) {
      WLOGE("Failed to allocate bcnBuffer command buffers");
      goto failure;
   }

   VkCommandBufferBeginInfo beginInfo = { 0 };
   beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

   VkFenceCreateInfo fenceInfo = { 0 };
   fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
   result = WCHECK(CreateFence((VkDevice) device, &fenceInfo, NULL, &bcnBufferFinished));
   if (result != VK_SUCCESS) {
      goto failure;
   }

   VkSemaphoreCreateInfo semaphoreInfo = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
   };
   result = WCHECK(CreateSemaphore((VkDevice) device, &semaphoreInfo, NULL, &bcnBufferFinishedSemaphore));
   if (result != VK_SUCCESS) {
      goto failure;
   }

   simple_mtx_lock(&wcb->resource_mutex);
   // wcb->bcnBuffer = bcnBuffer;
   // wcb->bcnBufferFinished = bcnBufferFinished;
   // wcb->bcnBufferFinishedSemaphore = bcnBufferFinishedSemaphore;
   wcb->bcnCommands = 0;
   simple_mtx_unlock(&wcb->resource_mutex);

   result = WCHECK(BeginCommandBuffer(bcnBuffer, &beginInfo));
failure:
   return result;
}

/* Diag only (DXVM_BCN_ASTC_DIAG): scan small/medium buffer-copy payloads
 * for the verify shader's constant-buffer signature (texSize.x == texSize.y,
 * a plausible mode and slice word after it) so a cbuffer buried inside a
 * coalesced DXVK staging-ring flush is still caught at record time. */
static void dxvm_diag_hex(const uint8_t *data, uint32_t n, char *out, size_t outsz)
{
   size_t pos = 0;
   if (n > 32) n = 32;
   for (uint32_t i = 0; i < n && pos + 3 < outsz; i++) {
      int w = snprintf(out + pos, outsz - pos, "%02x ", data[i]);
      if (w < 0) break;
      pos += (size_t)w;
   }
   if (outsz) out[outsz - 1] = '\0';
}

DXVM_CmdUpdateBuffer(VkCommandBuffer commandBuffer,
                       VkBuffer dstBuffer,
                       VkDeviceSize dstOffset,
                       VkDeviceSize dataSize,
                       const uint32_t* pData)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && dataSize > 0 && dataSize <= 64) {
      static unsigned upd_count = 0;
      if (upd_count++ < 200) {
         char hex[100] = {};
         dxvm_diag_hex((const uint8_t*)pData, (uint32_t)dataSize, hex, sizeof(hex));
         WLOGM("[BCN-CB] via=update dst=%p off=%llu size=%llu data=%s",
               (void*)dstBuffer, (unsigned long long)dstOffset,
               (unsigned long long)dataSize, hex);
      }
   }
   CHECKV(CmdUpdateBuffer(commandBuffer, dstBuffer, dstOffset, dataSize, pData));
}

static void dxvm_diag_cb_scan(struct dxvm_device *wdev, VkBuffer srcBuffer,
                              VkDeviceSize srcOff, VkBuffer dstBuffer,
                              VkDeviceSize dstOff, VkDeviceSize size,
                              const char *via)
{
   static unsigned scan_count = 0;
   struct dxvm_buffer *swbuf = get_dxvm_buffer(wdev, srcBuffer);
   if (!swbuf || swbuf->memory == VK_NULL_HANDLE)
      return;
   uint32_t scan = size < 512 ? (uint32_t)size : 512;
   if (scan < 32)
      return;
   VkDeviceSize off = swbuf->memoryOffset + srcOff;
   WCHECKV(InvalidateMappedMemoryRanges((VkDevice) wdev, 1, &(VkMappedMemoryRange){
      .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
      .memory = swbuf->memory, .offset = off, .size = scan }));
   void *srcData = NULL;
   VkMemoryMapInfoKHR mapInfo = {
      .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
      .memory = swbuf->memory, .offset = off, .size = scan };
   if (WCHECK(MapMemory2((VkDevice) wdev, &mapInfo, &srcData)) != VK_SUCCESS || !srcData)
      return;
   const uint32_t *w = (const uint32_t *)srcData;
   for (uint32_t i = 0; i + 4 <= scan / 4; i++) {
      uint32_t a = w[i], b = w[i + 1], mode = w[i + 2], slice = w[i + 3];
      if (a == b && a >= 1 && a <= 8192 && mode <= 2 && slice <= 4) {
         if (scan_count++ < 100) {
            char hex[100] = {};
            dxvm_diag_hex((const uint8_t*)srcData + i * 4, 32, hex, sizeof(hex));
            WLOGM("[BCN-CB] via=%s HIT=texsize dst=%p+%llu src=%p+%llu size=%llu at=+%u texsize=%u mode=%u slice=%u data=%s",
                  via, (void*)dstBuffer, (unsigned long long)(dstOff + i * 4),
                  (void*)srcBuffer, (unsigned long long)(srcOff + i * 4),
                  (unsigned long long)size, i * 4, a, mode, slice, hex);
         }
         break;
      }
   }
   WCHECKV(UnmapMemory2((VkDevice) wdev, &(VkMemoryUnmapInfoKHR){
      .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR, .memory = swbuf->memory }));
}

DXVM_CmdCopyBuffer(VkCommandBuffer commandBuffer,
                     VkBuffer srcBuffer,
                     VkBuffer dstBuffer,
                     uint32_t regionCount,
                     const VkBufferCopy* pRegions)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      static unsigned size_count = 0;
      VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
      for (uint32_t i = 0; i < regionCount; i++) {
         if (pRegions[i].size < 32)
            continue;
         if (size_count++ < 20) {
            WLOGM("[BCN-CBSIZE] via=copy src=%p+%llu dst=%p+%llu size=%llu",
                  (void*)srcBuffer, (unsigned long long)pRegions[i].srcOffset,
                  (void*)dstBuffer, (unsigned long long)pRegions[i].dstOffset,
                  (unsigned long long)pRegions[i].size);
         }
         if (wcb)
            dxvm_diag_cb_scan(wcb->device, srcBuffer, pRegions[i].srcOffset,
                              dstBuffer, pRegions[i].dstOffset, pRegions[i].size, "copy");
      }
   }
   CHECKV(CmdCopyBuffer(commandBuffer, srcBuffer, dstBuffer, regionCount, pRegions));
}

DXVM_CmdCopyBuffer2(VkCommandBuffer commandBuffer,
                      const VkCopyBufferInfo2* pCopyBufferInfo)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
      static unsigned size2_count = 0;
      VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
      for (uint32_t i = 0; i < pCopyBufferInfo->regionCount; i++) {
         const VkBufferCopy2 *r = &pCopyBufferInfo->pRegions[i];
         if (r->size < 32)
            continue;
         if (size2_count++ < 20) {
            WLOGM("[BCN-CBSIZE] via=copy2 src=%p+%llu dst=%p+%llu size=%llu",
                  (void*)pCopyBufferInfo->srcBuffer, (unsigned long long)r->srcOffset,
                  (void*)pCopyBufferInfo->dstBuffer, (unsigned long long)r->dstOffset,
                  (unsigned long long)r->size);
         }
         if (wcb)
            dxvm_diag_cb_scan(wcb->device, pCopyBufferInfo->srcBuffer, r->srcOffset,
                              pCopyBufferInfo->dstBuffer, r->dstOffset, r->size, "copy2");
      }
   }
   CHECKV(CmdCopyBuffer2(commandBuffer, pCopyBufferInfo));
}

/* Diag101: dump the staging head actually about to be copied (PanVK
 * only, DXVM_STAGE_DUMP_DIAG). Reads only through the existing DXVM-side
 * mapping (map_address + buffer memoryOffset from BindBufferMemory2);
 * adds no downstream call and changes no behavior when disabled. */
static void
dxvm_dump_staging_head(struct dxvm_device *_device,
                       VkBuffer srcBuffer,
                       struct dxvm_image *wimg,
                       const VkBufferImageCopy *pRegions,
                       uint32_t regionCount,
                       int decode_id)
{
   if (!CHECK_FLAG("DXVM_STAGE_DUMP_DIAG") ||
       _device->physical->driver != DXVM_DRIVER_PANVK)
      return;
   struct dxvm_buffer *wbuf = get_dxvm_buffer(_device, srcBuffer);
   struct dxvm_device_memory *wmem =
      wbuf ? dxvm_device_memory_from_handle(_device, wbuf->memory) : NULL;
   if (wbuf && wmem && wmem->map_address) {
      const uint8_t *base = (const uint8_t *) wmem->map_address;
      for (uint32_t ri = 0; ri < regionCount && ri < 4; ri++) {
         const VkBufferImageCopy *r = &pRegions[ri];
         uint64_t off = (uint64_t) wbuf->memoryOffset + r->bufferOffset;
         if (off + 32 <= wmem->map_size) {
            char hex[100] = {};
            for (int hb = 0; hb < 32; hb++)
               snprintf(hex + hb * 3, sizeof(hex) - hb * 3, "%02x ", base[off + hb]);
            WLOGM("[STAGE-DUMP] fmt=%d decode=%d region=%u buf_off=%llu data=%s",
                  (int) wimg->original_format, decode_id, ri,
                  (unsigned long long) r->bufferOffset, hex);
         }
      }
   } else {
      WLOGM("[STAGE-DUMP] fmt=%d decode=%d NO-MAP wbuf=%p wmem=%p",
            (int) wimg->original_format, decode_id, (void *) wbuf, (void *) wmem);
   }
}

DXVM_CmdCopyBufferToImage(VkCommandBuffer commandBuffer,
                      VkBuffer srcBuffer,
                      VkImage dstImage,
                      VkImageLayout dstImageLayout,
                      uint32_t regionCount,
                      const VkBufferImageCopy* pRegions)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   if (!wcb) {
      WLOGE("dxvm_CmdCopyBufferToImage: null commandBuffer");
      return;
   }
   struct dxvm_device *_device = wcb->device;
   VkDevice device = _device->dispatch_handle;
   VkResult result;

   struct dxvm_image* wimg = get_dxvm_image(_device, dstImage);
   if (!wimg) {
      WLOGE("dxvm_CmdCopyBufferToImage: dstImage not tracked");
      return;
   }

   _Atomic static int counter = 0;
   int decode_id = counter++;

   bool dump_src_bcn = (get_dump_src_bcn_masks() & (1 << (wimg->original_format - 131))) != 0;
   if (dump_src_bcn) {
      WLOGD("Dumping bcn src artifacts for format=%d, decode_id=%d", wimg->original_format, decode_id);
      RecordBCnSrcArtifacts(_device, wimg->original_format, pRegions, srcBuffer, decode_id);
   }

   if (!wimg->is_bcn_emulated) {
      dxvm_dump_staging_head(_device, srcBuffer, wimg, pRegions, regionCount, decode_id);
      // If no BCn emulation needed, just fall-through
      CHECKV(CmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions));
      return;
   }

   // --- ASTC Transcode Path (BCn -> ASTC) ---
   if (wimg->is_bcn_astc) {
      // DXVM_BCN_ASTC_DIAG diagnostic marker
      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
         const char *format_str = "UNKNOWN";
         switch (wimg->original_format) {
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
      }

      WLOG("Transcoding BCn to ASTC for format=%d, decode_id=%d", wimg->original_format, decode_id);
      VK_CMD_LOG("\nTranscoding BCn to ASTC for format=%d, decode_id=%d", wimg->original_format, decode_id);
      print_input_params_CmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions, decode_id);

      // Disable compute shader and image view paths for ASTC transcode
      bool astc_use_compute_shader = false;
      bool astc_use_image_view = false;

      struct dxvm_buffer* astc_wbuf = get_dxvm_buffer(_device, srcBuffer);
      if (!astc_wbuf || astc_wbuf->memory == VK_NULL_HANDLE) {
         WLOGE("dxvm_CmdCopyBufferToImage: srcBuffer not tracked or unbound, skipping ASTC transcode");
         return;
      }

      for (uint32_t i = 0; i < regionCount; ++i) {
         const VkBufferImageCopy* region = &pRegions[i];

         // Source block layout. bufferRowLength/bufferImageHeight are in
         // texels (not blocks) even for block-compressed formats, so the
         // helper converts them to blocks.
         //
         // KHR_maintenance5 lets the application pass
         // VK_REMAINING_ARRAY_LAYERS; resolve it against the image before
         // sizing the staging buffer.
         uint32_t layer_count = region->imageSubresource.layerCount;
         if (layer_count == VK_REMAINING_ARRAY_LAYERS) {
            layer_count = wimg->vk.array_layers -
                          region->imageSubresource.baseArrayLayer;
         }


         struct dxvm_bcn_copy_layout layout = dxvm_bcn_copy_layout(
            region->imageExtent,
            layer_count,
            region->bufferRowLength,
            region->bufferImageHeight,
            get_bc_block_size(wimg->original_format));

         uint32_t blocks_x = layout.blocks_x;
         uint32_t block_count = dxvm_bcn_astc_block_count(region->imageExtent.width, region->imageExtent.height);

         // Allocate staging buffer for ASTC blocks (16 bytes per 4x4 block)
         VkDeviceSize staging_size = layout.staging_bytes;
         VkBuffer stagingBuffer;
         VkDeviceMemory stagingBufferMemory;
         result = CreateStagingBuffer(
            _device,
            staging_size,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &stagingBuffer, &stagingBufferMemory);
      if (result != VK_SUCCESS) {
         WLOGE("CreateStagingBuffer failed with %d", result);
         return;
      }

      // Track staging buffer
      WLOGD("Tracking ASTC staging buffer for image %d", wimg->obj_id);
      TRACK_STAGING(_device, BUFFER, stagingBuffer, wimg);
      TRACK_STAGING(_device, DEVICE_MEMORY, stagingBufferMemory, wimg);

      /* Read through the wrapper-cached (placed) mapping when present: it is
       * the alias DXVK wrote through. Otherwise mmap the dmabuf ourselves:
       * a second driver-created alias on this driver can read back stale
       * zeros (patch 0071), and DXVK 3.x may fill its staging chunk after
       * recording this copy; only a direct CPU mapping of the same dma-buf
       * the app wrote through is a coherent source. MapMemory2 remains as
       * the last-resort fallback. */
      void* srcData = NULL;
      const char* src_via = "cached";
      void* src_own_map = NULL;
      size_t src_own_size = 0;
      struct dxvm_device_memory *src_mem =
         dxvm_device_memory_from_handle(_device, astc_wbuf->memory);
      const bool src_cached = src_mem && src_mem->map_address != NULL;
      if (src_cached) {
         srcData = (char *) src_mem->map_address +
                   astc_wbuf->memoryOffset + region->bufferOffset;
      } else {
         if (src_mem && src_mem->dmabuf_fd >= 0) {
            off_t src_size = lseek(src_mem->dmabuf_fd, 0, SEEK_END);
            if (src_size > 0) {
               src_own_size = (size_t)src_size;
               src_own_map = mmap(NULL, src_own_size, PROT_READ,
                                  MAP_SHARED, src_mem->dmabuf_fd, 0);
               if (src_own_map != MAP_FAILED) {
                  src_via = "own-mmap";
                  srcData = (char *) src_own_map +
                            astc_wbuf->memoryOffset + region->bufferOffset;
               } else {
                  src_own_map = NULL;
               }
            }
         }
         if (!srcData) {
            src_via = "mapmemory2";
            VkMemoryMapInfoKHR mapInfoSrc = {
               .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
               .memory = astc_wbuf->memory,
               .offset = astc_wbuf->memoryOffset + region->bufferOffset,
               .size = VK_WHOLE_SIZE,
            };
            result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoSrc, &srcData));
            if (result != VK_SUCCESS) {
               WLOGE("Failed to map srcBuffer memory: %d", result);
               return;
            }
         }
      }

      // Map staging buffer for writing ASTC blocks
      VkMemoryMapInfoKHR mapInfoDst = {
         .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
         .memory = stagingBufferMemory,
         .offset = 0,
         .size = VK_WHOLE_SIZE,
      };
      void* dstData;
      result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoDst, &dstData));
      if (result != VK_SUCCESS) {
         WLOGE("Failed to map staging buffer memory: %d", result);
         if (src_own_map)
            munmap(src_own_map, src_own_size);
         return;
      }

      /* The source may have been written through the GPU timeline (DXVK
       * staging ring buffer); make host reads coherent before transcoding. */
      WCHECKV(InvalidateMappedMemoryRanges((VkDevice) _device, 1, &(VkMappedMemoryRange){
         .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
         .memory = astc_wbuf->memory,
         .offset = astc_wbuf->memoryOffset + region->bufferOffset,
         .size = VK_WHOLE_SIZE,
      }));
      // Transcode BCn to ASTC for every array layer and depth slice
      bool transcode_ok = true;
      uint32_t slices = layout.layers * layout.depth;
      for (uint32_t slice = 0; slice < slices; slice++) {
         const uint8_t *src_slice = (const uint8_t *)srcData +
                                    dxvm_bcn_slice_offset(&layout, slice);
         uint8_t *dst_slice = (uint8_t *)dstData +
                              (uint64_t)slice * layout.blocks_x * layout.blocks_y * 16;
         transcode_ok &= dxvm_transcode_bcn_to_astc(
            wimg->original_format, src_slice, dst_slice,
            layout.blocks_x, layout.blocks_y, layout.row_stride_blocks);
      }

       /* Diag: multi-slice copies (texture arrays / 3D) bypass the
        * per-format log caps above because they occur late in a run. */
       if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") &&
           (layer_count > 1 || region->imageExtent.depth > 1)) {
          WLOGM("[BCN-SLICE] fmt=%d extent=%ux%ux%u layerCount=%u baseLayer=%u slices=%u blocks=%ux%u staging=%llu transcode=%s",
                (int)wimg->original_format,
                region->imageExtent.width, region->imageExtent.height, region->imageExtent.depth,
                layer_count, region->imageSubresource.baseArrayLayer, slices,
                layout.blocks_x, layout.blocks_y,
                (unsigned long long)layout.staging_bytes,
                transcode_ok ? "ok" : "fail");
       }

      /* Diag readback eligibility: first two copies per format, plus
       * every multi-slice copy (base layer > 0, layerCount > 1 or
       * depth > 1) whose per-format cap was long exhausted. */
      bool bcn_rb_record = false;
      char bcn_rb_expect16[64] = {};
      char bcn_rb_expect16_s1[64] = {};
      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && dxvm_bcn_rb_count < 24) {
         static unsigned rb_per_fmt[32] = {};
         unsigned rb_fmt = (unsigned)wimg->original_format - 131u;
         bool rb_multi = region->imageSubresource.baseArrayLayer > 0 ||
                         layer_count > 1 || region->imageExtent.depth > 1;
         if (rb_fmt < 32 && (rb_multi || rb_per_fmt[rb_fmt]++ < 2)) {
            bcn_rb_record = true;
            for (int hb = 0; hb < 16; hb++)
               snprintf(bcn_rb_expect16 + hb * 3, sizeof(bcn_rb_expect16) - hb * 3, "%02x ", ((const uint8_t*)dstData)[hb]);
            if (slices > 1) {
               const uint8_t *s1 = (const uint8_t*)dstData + (uint64_t)layout.blocks_x * layout.blocks_y * 16;
               for (int hb = 0; hb < 16; hb++)
                  snprintf(bcn_rb_expect16_s1 + hb * 3, sizeof(bcn_rb_expect16_s1) - hb * 3, "%02x ", s1[hb]);
            }
         }
      }

      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
         static unsigned diag_per_fmt[32] = {};
         unsigned diag_fmt = (unsigned)wimg->original_format - 131u;
         if (diag_fmt < 32 && diag_per_fmt[diag_fmt]++ < 2) {
            char src_hex[64] = {};
            char dst_hex[64] = {};
            for (int hb = 0; hb < 16; hb++) {
               snprintf(src_hex + hb * 3, sizeof(src_hex) - hb * 3, "%02x ", ((const uint8_t*)srcData)[hb]);
               snprintf(dst_hex + hb * 3, sizeof(dst_hex) - hb * 3, "%02x ", ((const uint8_t*)dstData)[hb]);
            }
            WLOGM("[BCN-SRC] via=%s fmt=%d dst=%p extent=%ux%ux%u layer=%u bufRowLen=%u src16=%s dst16=%s",
                  src_via, (int)wimg->original_format, (void*)dstImage,
                  region->imageExtent.width, region->imageExtent.height, region->imageExtent.depth,
                  (unsigned)region->imageSubresource.layerCount, (unsigned)region->bufferRowLength,
                  src_hex, dst_hex);
         }
      }

      if (src_own_map)
         munmap(src_own_map, src_own_size);

      // Diagnostic marker
      if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
         const char *format_str = "UNKNOWN";
         switch (wimg->original_format) {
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

         VkFormat astc_format = dxvm_bcn_to_astc_format(wimg->original_format);
         const char *astc_format_str = "UNKNOWN";
         switch (astc_format) {
            case VK_FORMAT_ASTC_4x4_UNORM_BLOCK: astc_format_str = "ASTC_4x4_UNORM"; break;
            case VK_FORMAT_ASTC_4x4_SRGB_BLOCK: astc_format_str = "ASTC_4x4_SRGB"; break;
            case VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK: astc_format_str = "ASTC_4x4_SFLOAT"; break;
            default: break;
         }

         WLOGM("[BCN-ASTC] format=%s blocks=%u staging=%llu slices=%u stride=%u transcode=%s",
               format_str, block_count,
               (unsigned long long)layout.staging_bytes,
               layout.layers * layout.depth, blocks_x,
               transcode_ok ? "ok" : "fail");
      }

      /* Check transcode result. On failure, zero-fill the staging buffer
       * and still record the copy below: dropping it silently would leave
       * the image with stale contents and no trace in the stream.
       * Staging buffers are tracked via TRACK_STAGING and released by
       * free_staging_resources_final() when the image is destroyed, so
       * they must not be destroyed here (would double-free / race). */
      if (!transcode_ok) {
         WLOGE("dxvm_transcode_bcn_to_astc failed for format=%d (zero-filling staging)", wimg->original_format);
         memset(dstData, 0, (size_t)layout.staging_bytes);
      }

      // Flush CPU writes before unmapping so the transfer copy sees the
      // transcoded blocks even on non-coherent memory types.
      WCHECKV(FlushMappedMemoryRanges((VkDevice) _device, 1, &(VkMappedMemoryRange){
         .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
         .memory = stagingBufferMemory,
         .offset = 0,
         .size = VK_WHOLE_SIZE,
      }));

      // Unmap the DXVM-owned staging buffer.  The source buffer and its memory
      // belong to the application (DXVK keeps its own persistent mapping), so
      // it must not be unmapped here or the application's pointer goes stale.
      WCHECKV(UnmapMemory2((VkDevice) _device, &(VkMemoryUnmapInfoKHR){
         .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
         .memory = stagingBufferMemory,
      }));

      // Flush staging buffer with VK_ACCESS_HOST_WRITE_BIT
      VkBufferMemoryBarrier bufferBarrier = {
         .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .buffer = stagingBuffer,
         .offset = 0,
         .size = VK_WHOLE_SIZE
      };

      WCHECKV(CmdPipelineBarrier(
         commandBuffer,
         VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         0,
         0, NULL,
         1, &bufferBarrier,
         0, NULL
      ));

      // Copy ASTC blocks to image with tightly packed stride (bufferRowLength = 0)
      VkBufferImageCopy local_region = *region;
      local_region.bufferOffset = 0;
      local_region.bufferRowLength = 0;
      local_region.bufferImageHeight = 0;
      local_region.imageSubresource.layerCount = layer_count;
      CHECKV(CmdCopyBufferToImage(commandBuffer, stagingBuffer, dstImage, dstImageLayout, 1, &local_region));

      /* Diag only: read the landed bytes back in the same command buffer so
       * [BCN-RB] (drained at submit) can prove whether the GPU copy landed
       * ASTC data, raw BCn data, or nothing. Layout is restored before
       * returning so the caller's own barrier state stays consistent. */
      if (bcn_rb_record) {
         VkBuffer rbBuffer;
         VkDeviceMemory rbMemory;
         VkResult rb_result = CreateStagingBuffer(
            _device, staging_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &rbBuffer, &rbMemory);
         if (rb_result != VK_SUCCESS) {
            WLOGE("[BCN-RB] readback staging alloc failed %d", rb_result);
         } else {
            TRACK_STAGING(_device, BUFFER, rbBuffer, wimg);
            TRACK_STAGING(_device, DEVICE_MEMORY, rbMemory, wimg);

            VkImageMemoryBarrier to_src = {
               .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
               .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
               .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
               .oldLayout = dstImageLayout,
               .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
               .image = dstImage,
               .subresourceRange = {
                  .aspectMask = local_region.imageSubresource.aspectMask,
                  .baseMipLevel = local_region.imageSubresource.mipLevel,
                  .levelCount = 1,
                  .baseArrayLayer = local_region.imageSubresource.baseArrayLayer,
                  .layerCount = local_region.imageSubresource.layerCount,
               },
            };
            CHECKV(CmdPipelineBarrier(commandBuffer,
               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
               0, NULL, 0, NULL, 1, &to_src));

            CHECKV(CmdCopyImageToBuffer(commandBuffer, dstImage,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbBuffer, 1, &local_region));

            VkImageMemoryBarrier back = to_src;
            back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            back.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            back.newLayout = dstImageLayout;
            CHECKV(CmdPipelineBarrier(commandBuffer,
               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
               0, NULL, 0, NULL, 1, &back));

            struct dxvm_bcn_rb_entry *e = &dxvm_bcn_rb_pending[dxvm_bcn_rb_count++];
            e->wdev = _device;
            e->memory = rbMemory;
            e->bytes = (uint32_t)staging_size;
            e->fmt = (int)wimg->original_format;
            e->dst = (void*)dstImage;
            e->base_layer = region->imageSubresource.baseArrayLayer;
            e->layers = layer_count;
            e->depth = region->imageExtent.depth;
            e->slice_bytes = slices > 1 ? (uint32_t)((uint64_t)layout.blocks_x * layout.blocks_y * 16) : 0;
            snprintf(e->expect16, sizeof(e->expect16), "%s", bcn_rb_expect16);
            snprintf(e->expect16_slice1, sizeof(e->expect16_slice1), "%s", bcn_rb_expect16_s1);
         }
      }

      // Staging buffer is tracked via TRACK_STAGING and released with the image.

      // Dump artifacts if enabled
      bool dump_artifacts = (get_dump_bcn_masks() & (1 << (wimg->original_format - 131))) != 0;
      if (dump_artifacts) {
         RecordBCnArtifacts(_device, wimg, region, srcBuffer, stagingBuffer, decode_id, false);
      }

   }
   return;
}

   // --- Array/3D RGBA8 Path (BCn -> RGBA8 for arrayed/3D images) ---
   if (wimg->is_bcn_array_rgba) {
      struct dxvm_buffer* arr_wbuf = get_dxvm_buffer(_device, srcBuffer);
      if (!arr_wbuf || arr_wbuf->memory == VK_NULL_HANDLE) {
         WLOGE("dxvm_CmdCopyBufferToImage: srcBuffer not tracked or unbound, skipping RGBA array decode");
         return;
      }
      struct dxvm_device_memory *arr_src_mem =
         dxvm_device_memory_from_handle(_device, arr_wbuf->memory);
      const bool arr_src_cached = arr_src_mem && arr_src_mem->map_address != NULL;
      const bool arr_is_3d = wimg->vk.image_type == VK_IMAGE_TYPE_3D;
      for (uint32_t i = 0; i < regionCount; ++i) {
         const VkBufferImageCopy *region = &pRegions[i];
         uint32_t layer_count = region->imageSubresource.layerCount;
         if (layer_count == VK_REMAINING_ARRAY_LAYERS)
            layer_count = wimg->vk.array_layers - region->imageSubresource.baseArrayLayer;
         struct dxvm_bcn_copy_layout layout = dxvm_bcn_copy_layout(
            region->imageExtent, layer_count, region->bufferRowLength,
            region->bufferImageHeight, get_bc_block_size(wimg->original_format));
         const uint32_t slices = layout.layers * layout.depth;
         const uint32_t padded_w = layout.blocks_x * 4;
         const uint32_t slice_bytes = padded_w * layout.blocks_y * 4 * 4;
         VkDeviceSize staging_size = (VkDeviceSize)slice_bytes * slices;
         VkBuffer stagingBuffer;
         VkDeviceMemory stagingBufferMemory;
         result = CreateStagingBuffer(
            _device, staging_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            &stagingBuffer, &stagingBufferMemory);
         if (result != VK_SUCCESS) {
            WLOGE("CreateStagingBuffer (array RGBA) failed with %d", result);
            return;
         }
         TRACK_STAGING(_device, BUFFER, stagingBuffer, wimg);
         TRACK_STAGING(_device, DEVICE_MEMORY, stagingBufferMemory, wimg);

         void *srcData = NULL;
         bool mapped_via_mapmemory2 = false;
         if (arr_src_cached) {
            srcData = (char *)arr_src_mem->map_address +
                      arr_wbuf->memoryOffset + region->bufferOffset;
         } else {
            VkMemoryMapInfoKHR mapInfoSrc = {
               .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
               .memory = arr_wbuf->memory,
               .offset = arr_wbuf->memoryOffset + region->bufferOffset,
               .size = VK_WHOLE_SIZE,
            };
            result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoSrc, &srcData));
            if (result != VK_SUCCESS || !srcData) {
               WLOGE("Failed to map srcBuffer memory (array RGBA): %d", result);
               return;
            }
            mapped_via_mapmemory2 = true;
         }
         void *dstData = NULL;
         {
            VkMemoryMapInfoKHR mapInfoDst = {
               .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
               .memory = stagingBufferMemory,
               .offset = 0,
               .size = VK_WHOLE_SIZE,
            };
            result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoDst, &dstData));
            if (result != VK_SUCCESS || !dstData) {
               WLOGE("Failed to map staging buffer memory (array RGBA): %d", result);
               if (mapped_via_mapmemory2) {
                  WCHECKV(UnmapMemory2((VkDevice) _device, &(VkMemoryUnmapInfoKHR){
                     .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
                     .memory = arr_wbuf->memory,
                  }));
               }
               return;
            }
         }
         WCHECKV(InvalidateMappedMemoryRanges((VkDevice) _device, 1, &(VkMappedMemoryRange){
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = arr_wbuf->memory,
            .offset = arr_wbuf->memoryOffset + region->bufferOffset,
            .size = VK_WHOLE_SIZE,
         }));

         bool decode_ok = true;
         for (uint32_t slice = 0; slice < slices; slice++) {
            const uint8_t *src_slice = (const uint8_t *)srcData +
                                       dxvm_bcn_slice_offset(&layout, slice);
            uint8_t *dst_slice = (uint8_t *)dstData + (uint64_t)slice * slice_bytes;
            for (uint32_t by = 0; by < layout.blocks_y; by++) {
               for (uint32_t bx = 0; bx < layout.blocks_x; bx++) {
                  const uint8_t *src_block = src_slice +
                     (uint64_t)(by * layout.row_stride_blocks + bx) * layout.block_size;
                  uint8_t tmp[64];
                  if (!dxvm_bcn_decode_block_rgba8(wimg->original_format, src_block, tmp)) {
                     decode_ok = false;
                     continue;
                  }
                  for (uint32_t row = 0; row < 4; row++) {
                     memcpy(dst_slice + ((size_t)(by * 4 + row) * padded_w + bx * 4) * 4,
                            tmp + row * 16, 16);
                  }
               }
            }
         }
         if (!decode_ok) {
            WLOGE("BCn->RGBA8 decode failed for format=%d (zero-filling staging)", wimg->original_format);
            memset(dstData, 0, (size_t)staging_size);
         }
         char arr_rb_expect[64] = {};
         if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
            for (int hb = 0; hb < 16; hb++)
               snprintf(arr_rb_expect + hb * 3, sizeof(arr_rb_expect) - hb * 3, "%02x ", ((const uint8_t *)dstData)[hb]);
         }
         WLOGM("[BCN-ARRAYRGBA] fmt=%d slices=%u staging=%llu ok=%d",
               (int)wimg->original_format, slices, (unsigned long long)staging_size,
               decode_ok ? 1 : 0);
         WCHECKV(FlushMappedMemoryRanges((VkDevice) _device, 1, &(VkMappedMemoryRange){
            .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
            .memory = stagingBufferMemory,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
         }));
         WCHECKV(UnmapMemory2((VkDevice) _device, &(VkMemoryUnmapInfoKHR){
            .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
            .memory = stagingBufferMemory,
         }));
         if (mapped_via_mapmemory2) {
            WCHECKV(UnmapMemory2((VkDevice) _device, &(VkMemoryUnmapInfoKHR){
               .sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
               .memory = arr_wbuf->memory,
            }));
         }
         VkBufferMemoryBarrier bufferBarrier = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = stagingBuffer,
            .offset = 0,
            .size = VK_WHOLE_SIZE
         };
         WCHECKV(CmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, NULL, 1, &bufferBarrier, 0, NULL));
         VkBufferImageCopy local_region = *region;
         local_region.bufferOffset = 0;
         local_region.bufferRowLength = 0;
         local_region.bufferImageHeight = 0;
         if (arr_is_3d) {
            local_region.imageExtent.depth = slices;
            local_region.imageSubresource.layerCount = 1;
         } else {
            local_region.imageExtent.depth = 1;
            local_region.imageSubresource.layerCount = slices;
         }
         CHECKV(CmdCopyBufferToImage(commandBuffer, stagingBuffer, dstImage, dstImageLayout, 1, &local_region));
         if (wimg->layer_image_count > 0) {
            for (uint32_t slice = 0; slice < slices; slice++) {
               uint32_t dst_layer = region->imageSubresource.baseArrayLayer + slice;
               if (dst_layer >= wimg->layer_image_count)
                  break;
               VkBufferImageCopy lr = local_region;
               lr.bufferOffset = (VkDeviceSize)slice * slice_bytes;
               lr.imageSubresource.baseArrayLayer = 0;
               lr.imageSubresource.layerCount = 1;
               lr.imageExtent.depth = 1;
               WLOGM("[BCN-SPLIT] layer copy L=%u img=%p off=%llu fmt=%d", dst_layer, (void *)wimg->layer_images[dst_layer], (unsigned long long)lr.bufferOffset, (int)wimg->format);
               CHECKV(CmdCopyBufferToImage(commandBuffer, stagingBuffer, wimg->layer_images[dst_layer], dstImageLayout, 1, &lr));
            }
         }
         if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && wimg->layer_image_count > 0 && dxvm_bcn_rb_count < 24) {
            VkImage layer_img0 = wimg->layer_images[region->imageSubresource.baseArrayLayer];
            VkBuffer rbBuffer;
            VkDeviceMemory rbMemory;
            if (CreateStagingBuffer(_device, slice_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    &rbBuffer, &rbMemory) == VK_SUCCESS) {
               TRACK_STAGING(_device, BUFFER, rbBuffer, wimg);
               TRACK_STAGING(_device, DEVICE_MEMORY, rbMemory, wimg);
               VkImageMemoryBarrier to_src = {
                  .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                  .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                  .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                  .oldLayout = dstImageLayout,
                  .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                  .image = layer_img0,
                  .subresourceRange = {
                     .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                     .baseMipLevel = region->imageSubresource.mipLevel,
                     .levelCount = 1,
                     .baseArrayLayer = 0,
                     .layerCount = 1,
                  },
               };
               CHECKV(CmdPipelineBarrier(commandBuffer,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                  0, NULL, 0, NULL, 1, &to_src));
               VkBufferImageCopy rb_region = { 0 };
               rb_region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
               rb_region.imageSubresource.mipLevel = region->imageSubresource.mipLevel;
               rb_region.imageSubresource.baseArrayLayer = 0;
               rb_region.imageSubresource.layerCount = 1;
               rb_region.imageExtent.width = region->imageExtent.width;
               rb_region.imageExtent.height = region->imageExtent.height;
               rb_region.imageExtent.depth = 1;
               CHECKV(CmdCopyImageToBuffer(commandBuffer, layer_img0,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbBuffer, 1, &rb_region));
               VkImageMemoryBarrier back = to_src;
               back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
               back.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
               back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
               back.newLayout = dstImageLayout;
               CHECKV(CmdPipelineBarrier(commandBuffer,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                  0, NULL, 0, NULL, 1, &back));
               struct dxvm_bcn_rb_entry *e = &dxvm_bcn_rb_pending[dxvm_bcn_rb_count++];
               e->wdev = _device;
               e->memory = rbMemory;
               e->bytes = slice_bytes;
               e->fmt = (int)wimg->original_format;
               e->dst = (void *)layer_img0;
               e->base_layer = region->imageSubresource.baseArrayLayer;
               e->layers = 1;
               e->depth = 1;
               e->slice_bytes = 0;
               snprintf(e->expect16, sizeof(e->expect16), "%s", arr_rb_expect);
               e->expect16_slice1[0] = '\0';
            }
         }
      }
      return;
   }

// --- Decompression Path (Legacy BCn Emulation) ---
// Only run legacy path if DXVM_BCN_LEGACY is explicitly set
if (dxvm_bcn_path() != DXVM_BCN_PATH_PURE) {
   WLOGE("BCn emulation requires a pure path (DXVM_BCN_LEGACY=1 or DXVM_BCN_PATH=pure)");
   return;
}

// --- Decompression Path (Legacy BCn Emulation) ---
   WLOG("Emulating support for format=%d, decode_id=%d", wimg->original_format, decode_id);
   VK_CMD_LOG("\nEmulating BCn for format=%d, decode_id=%d", wimg->original_format, decode_id);
   print_input_params_CmdCopyBufferToImage(commandBuffer, srcBuffer, dstImage, dstImageLayout, regionCount, pRegions, decode_id);

   bool validate_bcn = (get_validate_bcn_masks() & (1 << (wimg->original_format - 131))) != 0;
   bool dump_artifacts = ((get_dump_bcn_masks() & (1 << (wimg->original_format - 131))) != 0) || validate_bcn;
   bool use_cpu_bcn = (get_host_decoding_bcn_masks() & (1 << (wimg->original_format - 131))) != 0;
   bool use_compute_shader = use_compute_shader_mode() && !use_cpu_bcn;
   bool use_image_view = use_image_view_mode() && !use_cpu_bcn && get_validate_bcn_masks() == 0 && get_dump_bcn_masks() == 0;
   bool check_for_striping = CHECK_FLAG("CHECK_FOR_STRIPING");
   // Check if the queues are the same
   struct dxvm_command_pool *pool = get_dxvm_command_pool(_device, wcb->pool);
   if (!pool) {
      WLOGE("dxvm_CmdCopyBufferToImage: wcb->pool not tracked");
   } else {
      if (pool->queue_idx != _device->graphics_queue_idx) {
         // TODO: do queue migration in the future
         WLOGE("[FATAL!] Device is not using the same queue as the command buffer, cannot use compute shader");
         use_compute_shader = false;
      }
      wcb->bcnCommands++;
   }

   struct dxvm_buffer* wbuf = get_dxvm_buffer(_device, srcBuffer);
   if (!wbuf) {
      WLOG("dxvm_CmdCopyBufferToImage: srcBuffer not tracked");
   }

   for (uint32_t i = 0; i < regionCount; ++i) {
      const VkBufferImageCopy* region = &pRegions[i];
      bool striped = false;
      if (check_for_striping) {
         if (!wbuf) {
            WLOGE("srcBuffer not tracked, skipping (decode_id=%d)", decode_id);
            return;
         } else if (wbuf->memory == VK_NULL_HANDLE) {
            WLOGE("srcBuffer not bound, skipping (decode_id=%d)", decode_id);
            return;
         }
         VkMemoryMapInfoKHR mapInfoSrc = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
            .memory = wbuf->memory,
            .offset = wbuf->memoryOffset,
            .size = VK_WHOLE_SIZE,
         };
         void* srcData;
         result = WCHECK(MapMemory2((VkDevice) _device, &mapInfoSrc, &srcData));
         if (result != VK_SUCCESS) {
            WLOGE("Failed to map srcBuffer memory: %d", result);
            return;
         }
         // Check if we have enough space
         int block_size = get_bc_block_size(wimg->original_format);
         int buffer_size = block_size * ((region->imageExtent.width + 3) / 4) * ((region->imageExtent.height + 3) / 4);
         // TODO: figure out the right boundary size
         striped = is_striped(wimg->original_format, srcData, region) && wbuf->vk.size >= 4 * buffer_size;
         if (striped) {
            WLOG("WARN: BCn Buffer %p (fmt=%d) is striped (decode_id=%d)", srcBuffer, wimg->original_format, decode_id);
            // TODO: Compute shader de-striping not supported
            use_compute_shader = false;
            use_image_view = false;
         }
         // TODO: cleanup memory mapping when dxvm_device_memory is virtualized
      }

      WLOGD("use_compute_shader=%d, use_image_view=%d", use_compute_shader, use_image_view);
      /* Pure-path repair: the compute-shader decoders silently produce
       * nothing for BC6H (float storage writes unsupported on Mali) and
       * BC7, and mishandle non-multiple-of-4 extents. The CPU bcdec path
       * handles all of them; force it for those cases. */
      bool region_use_compute = use_compute_shader;
      if (wimg->original_format == VK_FORMAT_BC6H_UFLOAT_BLOCK ||
          wimg->original_format == VK_FORMAT_BC6H_SFLOAT_BLOCK ||
          wimg->original_format == VK_FORMAT_BC7_UNORM_BLOCK ||
          wimg->original_format == VK_FORMAT_BC7_SRGB_BLOCK ||
          (region->imageExtent.width % 4) != 0 || (region->imageExtent.height % 4) != 0)
         region_use_compute = false;

      VkBuffer stagingBuffer;
      VkDeviceMemory stagingBufferMemory;
      if (!use_image_view || !region_use_compute) {
         result = CreateStagingBuffer(
            _device, 
            region->imageExtent.width * region->imageExtent.height * get_bc_target_size(_device->physical, wimg->original_format),
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
            &stagingBuffer, &stagingBufferMemory);
         if (result != VK_SUCCESS) {
            WLOGE("CreateStagingBuffer failed with %d", result);
            return;
         }

         // TODO: track these using the fence/semaphore for the submitted queue
         // This should be safe to do now with the queue synchronization, check with vvl
         WLOGD("Tracking new staging buffer for image %d", wimg->obj_id);
         TRACK_STAGING(_device, BUFFER, stagingBuffer, wimg);
         TRACK_STAGING(_device, DEVICE_MEMORY, stagingBufferMemory, wimg);
      }

      if (region_use_compute) {
         struct InterceptorState* state = &_device->s3tc;
         if (wimg->original_format == VK_FORMAT_BC7_UNORM_BLOCK 
            || wimg->original_format == VK_FORMAT_BC7_SRGB_BLOCK) {
            state = &_device->bc7;
         } else if (wimg->original_format == VK_FORMAT_BC6H_SFLOAT_BLOCK 
            || wimg->original_format == VK_FORMAT_BC6H_UFLOAT_BLOCK) {
            state = &_device->bc6;
         }
         struct CmdComputeShaderForDecompressionArgs args = {
            ._device = _device,
            .wimg = wimg,
            .srcBuffer = srcBuffer,
            .region = region,
            .state = state,
            .use_image_view = use_image_view,
         };

         if (use_image_view) {
            args.dstImage = dstImage;
            args.dstImageLayout = dstImageLayout;
         } else {
            args.stagingBuffer = stagingBuffer;
         }

         if (CHECK_FLAG("DXVM_ONE_BY_ONE") || dump_artifacts) {
            WLOGD("Submitting decode_id %d", decode_id);
            result = SubmitOneTimeCommands(
               _device, 
               wcb->pool, 
               _device->graphics_queue, 
               (void (*)(struct dxvm_command_buffer*, void*)) &CmdComputeShaderForDecompression,
               &args);
            if (result != VK_SUCCESS) {
               WLOGE("GPU BCn decompression failed, expect visual glitches.");
               return;
            }
         } else {
            CmdComputeShaderForDecompression(wcb, &args);
         }
      } else {
         result = HostSideDecompression(_device, wbuf, stagingBufferMemory, region, wimg->original_format, striped);
         if (result != VK_SUCCESS) {
            WLOGE("Host BCn decompression failed, expect visual glitches.");
            return;
         }
      }

      if (dump_artifacts) {
         // Invariant: srcBuffer contains the BCn blocks, stagingBuffer contains the output
         RecordBCnArtifacts(_device, wimg, region, srcBuffer, stagingBuffer, decode_id, validate_bcn);
      }

      if (!use_image_view || !region_use_compute) {
         VkBufferMemoryBarrier bufferBarrier = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, // Source access mask for shader write
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, // Destination access mask for transfer read
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = stagingBuffer,
            .offset = 0,
            .size = VK_WHOLE_SIZE
         };

         WCHECKV(CmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,
            0, NULL,
            1, &bufferBarrier,
            0, NULL
         ));

         VkBufferImageCopy local_region = *region;
         // Adjust the bufferOffset to point to the start of the staging buffer and tightly packed src stride
         local_region.bufferOffset = 0;
         local_region.bufferRowLength = 0;
         local_region.bufferImageHeight = 0;
         CHECKV(CmdCopyBufferToImage(commandBuffer, stagingBuffer, dstImage, dstImageLayout, 1, &local_region));
      }

      // Speculatively flush the Bcn emulation commands if the buffer is full by calling 
      // TODO: fix the synchronization scheme here to have n-way buffering needed to properly support this
      // if (wcb->bcnCommands >= 64) {
      //    WLOGD("Preemptively flushing BCn emulation command buffer for %d images", wcb->bcnCommands);
      //    result = SubmitSecondaryBcnCommandBuffer((VkQueue) _device->graphics_queue, wcb);
      //    if (result != VK_SUCCESS) {
      //       WLOGE("Failed to pre-emptively submit secondary BCn command buffer.");
      //    }
      // }
   }
}

/* DXVK 2.x/3.x record every buffer-to-image upload through
 * vkCmdCopyBufferToImage2, so the BCn -> ASTC transcode in the legacy
 * entrypoint above would never run and the ASTC image would receive raw BCn
 * blocks (same 16 byte block size, so the copy succeeds silently and only the
 * picture is wrong).  Flatten the v2 regions and reuse the legacy path. */
DXVM_CmdCopyBufferToImage2(VkCommandBuffer commandBuffer,
                           const VkCopyBufferToImageInfo2* pCopyBufferToImageInfo)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   if (!wcb) {
      WLOGE("dxvm_CmdCopyBufferToImage2: null commandBuffer");
      return;
   }

   const uint32_t regionCount = pCopyBufferToImageInfo->regionCount;
   struct temporary_objects temp;
   list_inithead(&temp.objects);

   VkBufferImageCopy* regions = NULL;
   if (regionCount > 0) {
      regions = TEMP_ALLOC(wcb->device, &temp, VkBufferImageCopy,
                           sizeof(VkBufferImageCopy) * regionCount);
      for (uint32_t i = 0; i < regionCount; i++) {
         const VkBufferImageCopy2* src = &pCopyBufferToImageInfo->pRegions[i];
         regions[i].bufferOffset = src->bufferOffset;
         regions[i].bufferRowLength = src->bufferRowLength;
         regions[i].bufferImageHeight = src->bufferImageHeight;
         regions[i].imageSubresource = src->imageSubresource;
         regions[i].imageOffset = src->imageOffset;
         regions[i].imageExtent = src->imageExtent;
      }
   }

   __dxvm_CmdCopyBufferToImage(commandBuffer,
                               pCopyBufferToImageInfo->srcBuffer,
                               pCopyBufferToImageInfo->dstImage,
                               pCopyBufferToImageInfo->dstImageLayout,
                               regionCount, regions);

   free_temp_objects(&temp);
}

DXVM_CmdPushConstants(VkCommandBuffer commandBuffer,
                          VkPipelineLayout layout,
                          VkShaderStageFlags stageFlags,
                          uint32_t offset,
                          uint32_t size,
                          const void* pValues)
{
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && size >= 16) {
      static unsigned push_count = 0;
      if (push_count++ < 30) {
         char hex[160] = {};
         uint32_t n = size < 48 ? size : 48;
         for (uint32_t i = 0; i < n; i++)
            snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", ((const uint8_t*)pValues)[i]);
         WLOGM("[BCN-PUSH] stage=0x%x off=%u size=%u data=%s",
               stageFlags, offset, size, hex);
      }
   }
   CHECKV(CmdPushConstants(commandBuffer, layout, stageFlags, offset, size, pValues));
}

/* Experiment (DXVM_BCN_ASTC_DIAG): convert sampled-image bindings (raw
 * type 2 in the app's renumbered scheme) to combined-image-sampler (1) in
 * layouts/pools, matching the combined BCn writes in UpdateDescriptorSets. */
DXVM_CreateDescriptorSetLayout(VkDevice device,
                                 const VkDescriptorSetLayoutCreateInfo* pCreateInfo,
                                 const VkAllocationCallbacks* pAllocator,
                                 VkDescriptorSetLayout* pSetLayout)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkDescriptorSetLayoutCreateInfo ci = *pCreateInfo;
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && pCreateInfo->bindingCount > 0) {
      VkDescriptorSetLayoutBinding *bindings = TEMP_ARRAY(wdev, &temp, VkDescriptorSetLayoutBinding,
                                                          pCreateInfo->bindingCount, pCreateInfo->pBindings);
      for (uint32_t i = 0; i < pCreateInfo->bindingCount; i++)
         if ((int)bindings[i].descriptorType == 6)
            bindings[i].descriptorType = (VkDescriptorType)5;
      ci.pBindings = bindings;
   }
   VkResult result = CHECK(CreateDescriptorSetLayout(device, &ci, pAllocator, pSetLayout));
   if (result == VK_SUCCESS && pSetLayout && *pSetLayout)
      dxvm_descriptor_set_layout_create(wdev, &ci, *pSetLayout);
   free_temp_objects(&temp);
   return result;
}

DXVM_DestroyDescriptorSetLayout(VkDevice device,
                                VkDescriptorSetLayout descriptorSetLayout,
                                const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!descriptorSetLayout)
      return;
   struct dxvm_descriptor_set_layout *wlayout =
      get_dxvm_descriptor_set_layout(wdev, descriptorSetLayout);
   if (wlayout)
      dxvm_descriptor_set_layout_destroy(wdev, wlayout);
   wdev->dispatch_table.DestroyDescriptorSetLayout(wdev->dispatch_handle,
                                                    descriptorSetLayout, pAllocator);
}

DXVM_CreateDescriptorPool(VkDevice device,
                            const VkDescriptorPoolCreateInfo* pCreateInfo,
                            const VkAllocationCallbacks* pAllocator,
                            VkDescriptorPool* pDescriptorPool)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkDescriptorPoolCreateInfo ci = *pCreateInfo;
   if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && pCreateInfo->poolSizeCount > 0) {
      VkDescriptorPoolSize *sizes = TEMP_ARRAY(wdev, &temp, VkDescriptorPoolSize,
                                               pCreateInfo->poolSizeCount, pCreateInfo->pPoolSizes);
      for (uint32_t i = 0; i < pCreateInfo->poolSizeCount; i++)
         if ((int)sizes[i].type == 6)
            sizes[i].type = (VkDescriptorType)5;
      ci.pPoolSizes = sizes;
   }
   VkResult result = CHECK(CreateDescriptorPool(device, &ci, pAllocator, pDescriptorPool));
   if (result == VK_SUCCESS && pDescriptorPool && *pDescriptorPool) {
      /* Fase 2 slice 1: track the pool as a DXVM object keyed by its
       * downstream handle. App-visible handle semantics are unchanged. */
      struct dxvm_descriptor_pool *wpool =
         dxvm_descriptor_pool_create(wdev, &ci, *pDescriptorPool);
      if (wpool)
         wpool->flags = ci.flags;
   }
   free_temp_objects(&temp);
   return result;
}

/* Fase 2 slice 4: own allocate/free/reset for descriptor sets. Allocation
 * forwards to the downstream dispatch (the app's layout names a DXVM
 * set-layout object whose downstream handle is in dispatch_handle) and
 * records each returned set as a tracked object. Free/reset only forget
 * tracking; the downstream call owns the actual set lifetime. The pool
 * retire list and reset-pool drain in dxvm_free_push_pools keep using
 * their existing downstream calls. */
DXVM_AllocateDescriptorSets(VkDevice device,
                            const VkDescriptorSetAllocateInfo* pAllocateInfo,
                            VkDescriptorSet* pDescriptorSets)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkDescriptorSetAllocateInfo ai = *pAllocateInfo;
   if (ai.descriptorSetCount > 0) {
      VkDescriptorSetLayout *layouts = TEMP_ARRAY(wdev, &temp, VkDescriptorSetLayout,
                                                  ai.descriptorSetCount, ai.pSetLayouts);
      for (uint32_t i = 0; i < ai.descriptorSetCount; i++) {
         struct dxvm_descriptor_set_layout *wl = get_dxvm_descriptor_set_layout(wdev, layouts[i]);
         if (wl)
            layouts[i] = wl->dispatch_handle;
      }
      ai.pSetLayouts = layouts;
   }
   VkDescriptorPool pool_handle = ai.descriptorPool;
   struct dxvm_descriptor_pool *wpool = get_dxvm_descriptor_pool(wdev, pool_handle);
   if (wpool)
      ai.descriptorPool = wpool->dispatch_handle;
   VkResult result = wdev->dispatch_table.AllocateDescriptorSets(wdev->dispatch_handle, &ai, pDescriptorSets);
   if (result == VK_SUCCESS && pDescriptorSets) {
      for (uint32_t i = 0; i < ai.descriptorSetCount; i++) {
         if (pDescriptorSets[i])
            dxvm_descriptor_set_create(wdev, ai.descriptorPool, ai.pSetLayouts[i], pDescriptorSets[i]);
      }
   }
   free_temp_objects(&temp);
   return result;
}

DXVM_FreeDescriptorSets(VkDevice device,
                        VkDescriptorPool descriptorPool,
                        uint32_t descriptorSetCount,
                        const VkDescriptorSet* pDescriptorSets)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   for (uint32_t i = 0; i < descriptorSetCount; i++) {
      struct dxvm_descriptor_set *wset = get_dxvm_descriptor_set(wdev, pDescriptorSets[i]);
      if (wset)
         dxvm_descriptor_set_destroy(wdev, wset);
   }
   VkDescriptorPool pool_handle = descriptorPool;
   struct dxvm_descriptor_pool *wpool = get_dxvm_descriptor_pool(wdev, pool_handle);
   if (wpool)
      pool_handle = wpool->dispatch_handle;
   return wdev->dispatch_table.FreeDescriptorSets(wdev->dispatch_handle, pool_handle,
                                                  descriptorSetCount, pDescriptorSets);
}

DXVM_ResetDescriptorPool(VkDevice device,
                         VkDescriptorPool descriptorPool,
                         VkDescriptorPoolResetFlags flags)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct dxvm_descriptor_pool *wpool = get_dxvm_descriptor_pool(wdev, descriptorPool);
   VkDescriptorPool pool_handle = wpool ? wpool->dispatch_handle : descriptorPool;
   /* Sets from this pool are invalidated by the reset; forget their
    * tracking objects first (collect handles, destroy outside the pool
    * mutex order used by the macro helpers). */
   VkDescriptorSet *stale = NULL;
   uint32_t stale_count = 0;
   if (wpool) {
      simple_mtx_lock(&wdev->resource_mutex);
      hash_table_u64_foreach(wdev->descriptor_set_map, entry) {
         struct dxvm_descriptor_set *obj = (struct dxvm_descriptor_set *) entry.data;
         if (obj->pool == pool_handle)
            stale_count++;
      }
      if (stale_count) {
         stale = vk_alloc(&wdev->vk.alloc, stale_count * sizeof(VkDescriptorSet), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
         uint32_t n = 0;
         hash_table_u64_foreach(wdev->descriptor_set_map, entry) {
            struct dxvm_descriptor_set *obj = (struct dxvm_descriptor_set *) entry.data;
            if (obj->pool == pool_handle)
               stale[n++] = obj->dispatch_handle;
         }
      }
      simple_mtx_unlock(&wdev->resource_mutex);
   }
   VkResult result = wdev->dispatch_table.ResetDescriptorPool(wdev->dispatch_handle, pool_handle, flags);
   if (result == VK_SUCCESS && stale) {
      for (uint32_t i = 0; i < stale_count; i++) {
         struct dxvm_descriptor_set *wset = get_dxvm_descriptor_set(wdev, stale[i]);
         if (wset)
            dxvm_descriptor_set_destroy(wdev, wset);
      }
   }
   if (stale)
      vk_free(&wdev->vk.alloc, stale);
   return result;
}

DXVM_DestroyDescriptorPool(VkDevice device,
                            VkDescriptorPool descriptorPool,
                            const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!descriptorPool)
      return;
   struct dxvm_descriptor_pool *wpool =
      get_dxvm_descriptor_pool(wdev, descriptorPool);
   if (wpool)
      dxvm_descriptor_pool_destroy(wdev, wpool);
   wdev->dispatch_table.DestroyDescriptorPool(wdev->dispatch_handle,
                                               descriptorPool, pAllocator);
}

/* Diag: GPU-path sentinel for tracked UBO texSize slots. Written via a
 * one-time CmdUpdateBuffer submit right before the application's submit,
 * so the update is guaranteed GPU-visible regardless of CPU alias
 * coherence. If the sampled result still ignores texSize, the GPU never
 * reads texSize from this slot (record-time snapshot by DXVK). */
struct dxvm_ubo_slot {
   VkBuffer buffer;
   VkDeviceMemory memory;
   VkDeviceSize offset;
};
static struct dxvm_ubo_slot dxvm_ubo_slots[64];
static unsigned dxvm_ubo_slots_count = 0;
static simple_mtx_t dxvm_ubo_mutex = SIMPLE_MTX_INITIALIZER;

void dxvm_diag_track_ubo_slot(VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize buffer_offset)
{
   simple_mtx_lock(&dxvm_ubo_mutex);
   if (dxvm_ubo_slots_count < 64) {
      dxvm_ubo_slots[dxvm_ubo_slots_count].buffer = buffer;
      dxvm_ubo_slots[dxvm_ubo_slots_count].memory = memory;
      dxvm_ubo_slots[dxvm_ubo_slots_count].offset = buffer_offset;
      dxvm_ubo_slots_count++;
   }
   simple_mtx_unlock(&dxvm_ubo_mutex);
}

/* Uniform-buffer descriptor writes keyed by (set, binding), used by
 * the CmdBindDescriptorSets2 shim to re-issue descriptors right
 * before forwarding a bind (the Mali driver snapshots descriptor
 * sets at bind time, and DXVK updates cbuffer sets asynchronously
 * after the bind has been recorded). */
struct dxvm_ubo_desc {
   VkDescriptorSet set;
   uint32_t binding;
   int descriptor_type;
   VkBuffer buffer;
   VkDeviceSize offset;
   VkDeviceSize range;
};
static struct dxvm_ubo_desc dxvm_ubo_descs[128];
static unsigned dxvm_ubo_descs_count = 0;

void dxvm_track_ubo_desc(VkDescriptorSet set, uint32_t binding, int descriptor_type,
                         VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range)
{
   simple_mtx_lock(&dxvm_ubo_mutex);
   for (unsigned i = 0; i < dxvm_ubo_descs_count; i++) {
      if (dxvm_ubo_descs[i].set == set && dxvm_ubo_descs[i].binding == binding) {
         dxvm_ubo_descs[i].descriptor_type = descriptor_type;
         dxvm_ubo_descs[i].buffer = buffer;
         dxvm_ubo_descs[i].offset = offset;
         dxvm_ubo_descs[i].range = range;
         simple_mtx_unlock(&dxvm_ubo_mutex);
         return;
      }
   }
   if (dxvm_ubo_descs_count < 128) {
      struct dxvm_ubo_desc *e = &dxvm_ubo_descs[dxvm_ubo_descs_count++];
      e->set = set;
      e->binding = binding;
      e->descriptor_type = descriptor_type;
      e->buffer = buffer;
      e->offset = offset;
      e->range = range;
   }
   simple_mtx_unlock(&dxvm_ubo_mutex);
}

unsigned dxvm_flush_tracked_ubos(VkDevice device, VkDescriptorSet set)
{
   struct dxvm_ubo_desc snapshot[128];
   unsigned count = 0;
   simple_mtx_lock(&dxvm_ubo_mutex);
   for (unsigned i = 0; i < dxvm_ubo_descs_count; i++)
      if (dxvm_ubo_descs[i].set == set)
         snapshot[count++] = dxvm_ubo_descs[i];
   simple_mtx_unlock(&dxvm_ubo_mutex);
   for (unsigned i = 0; i < count; i++) {
      VkDescriptorBufferInfo bufInfo = { snapshot[i].buffer, snapshot[i].offset, snapshot[i].range };
      VkWriteDescriptorSet write = {
         VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL,
         set, snapshot[i].binding, 0, 1,
         (VkDescriptorType)snapshot[i].descriptor_type, NULL, &bufInfo, NULL
      };
      CHECKV(UpdateDescriptorSets(device, 1, &write, 0, NULL));
   }
   return count;
}

struct dxvm_ubo_sentinel_args {
   const struct dxvm_ubo_slot *slots;
   unsigned count;
};

static void dxvm_record_sentinel_updates(struct dxvm_command_buffer *cb, void *data)
{
   struct dxvm_ubo_sentinel_args *args = (struct dxvm_ubo_sentinel_args*)data;
   const uint32_t words[2] = { 128, 128 };
   for (unsigned i = 0; i < args->count; i++) {
      CHECKV(CmdUpdateBuffer((VkCommandBuffer)cb, args->slots[i].buffer,
                             args->slots[i].offset, sizeof(words), words));
   }
}

void dxvm_diag_apply_ubo_sentinel(struct dxvm_device *wdev, VkCommandPool pool, struct dxvm_queue *queue)
{
   struct dxvm_ubo_slot snapshot[64];
   unsigned count = 0;
   simple_mtx_lock(&dxvm_ubo_mutex);
   count = dxvm_ubo_slots_count;
   memcpy(snapshot, dxvm_ubo_slots, sizeof(snapshot[0]) * count);
   dxvm_ubo_slots_count = 0;
   simple_mtx_unlock(&dxvm_ubo_mutex);
   if (!count)
      return;
   static unsigned sentinel_log_count = 0;
   bool log_it = sentinel_log_count++ < 40;
   if (log_it) {
      WLOGM("[BCN-UBO-SENTINEL3] enter count=%u pool=%p queue=%p", count, (void*)pool, (void*)queue);
   }
   if (!pool || !queue) {
      if (log_it) WLOGM("[BCN-UBO-SENTINEL3] missing pool/queue, skipping");
      return;
   }
   struct dxvm_ubo_sentinel_args args = { snapshot, count };
   VkResult result = SubmitOneTimeCommands(wdev, pool, queue,
                                           dxvm_record_sentinel_updates, &args);
   if (log_it) {
      WLOGM("[BCN-UBO-SENTINEL3] submit result=%d count=%u", (int)result, count);
   }
}

DXVM_CreateShaderModule(VkDevice device,
    const VkShaderModuleCreateInfo* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkShaderModule* pShaderModule) {
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   bool needs_clip_distance_emulation = !wdev->physical->base_supported_features.shaderClipDistance
                                        && !CHECK_FLAG("DISABLE_CLIP_DISTANCE");
   bool needs_spec_composite_constants_emulation = wdev->physical->driver_properties.driverID == VK_DRIVER_ID_ARM_PROPRIETARY
                                                   && !CHECK_FLAG("DISABLE_SPEC_COMPOSITE_CONSTANTS");
   bool needs_optimization_barriers = (wdev->physical->driver_properties.driverID == VK_DRIVER_ID_ARM_PROPRIETARY
                                       || wdev->physical->driver_properties.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
                                          && !CHECK_FLAG("DISABLE_OPTIMIZATION_BARRIERS");
   if (CHECK_FLAG("FORCE_CLIP_DISTANCE")) {
      needs_clip_distance_emulation = true;
   }
   if (CHECK_FLAG("FORCE_SPEC_COMPOSITE_CONSTANTS")) {
      needs_spec_composite_constants_emulation = true;
   }
   if (CHECK_FLAG("FORCE_OPTIMIZATION_BARRIERS")) {
      needs_optimization_barriers = true;
   }

   VkShaderModuleCreateInfo ci = *pCreateInfo;
   void* spirv1 = NULL;
   if (needs_spec_composite_constants_emulation) {
      SpirvCode lowered_spirv = { 0 };
      if (fix_mali_spec_composite_constants(ci.pCode, ci.codeSize / 4, &lowered_spirv)) {
         WLOGE("fix_mali_spec_composite_constants failed");
      } else {
         ci.codeSize = lowered_spirv.spirv_word_count * 4;
         ci.pCode = lowered_spirv.spirv_code;
         spirv1 = lowered_spirv.spirv_code;
      }
   }

   void* spirv2 = NULL;
   if (needs_optimization_barriers) {
      SpirvCode lowered_spirv = { 0 };
      if (add_optimization_barriers(ci.pCode, ci.codeSize / 4, &lowered_spirv)) {
         WLOGE("add_optimization_barriers failed");
      } else {
         ci.codeSize = lowered_spirv.spirv_word_count * 4;
         ci.pCode = lowered_spirv.spirv_code;
         spirv2 = lowered_spirv.spirv_code;
      }
   }

   void* spirv3 = NULL;
   if (needs_clip_distance_emulation) {
      SpirvCode lowered_spirv = { 0 };
      if (lower_eliminate_clip_distance(ci.pCode, ci.codeSize / 4, &lowered_spirv)) {
         WLOGE("lower_eliminate_clip_distance failed");
      } else {
         ci.codeSize = lowered_spirv.spirv_word_count * 4;
         ci.pCode = lowered_spirv.spirv_code;
         spirv3 = lowered_spirv.spirv_code;
      }
   }

       /* Diag experiment: DXVK heap-mode shaders declare sampled textures as
     * storage images (OpTypeImage Sampled=1) while sampling them with
     * OpImageSample*. Mesa drivers tolerate the mismatch; the Mali blob
     * returns flat/black. Rewrite Sampled=1 -> 0 for image types actually
     * consumed through OpSampledImage. */
    uint32_t *patched_spirv = NULL;
    if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && ci.codeSize > 20) {
       uint32_t words = ci.codeSize / 4;
       uint32_t bound = (words > 3) ? ci.pCode[3] : 0;
       if (words > 5 && ci.pCode[0] == 0x07230203u && bound > 0 && bound < 1000000) {
          uint32_t *ptr_base = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
          uint32_t *var_type = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
          uint32_t *load_ptr = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
          uint32_t sampled_img_types[64];
          unsigned sampled_img_count = 0;
          if (ptr_base && var_type && load_ptr) {
             for (uint32_t wi = 5; wi < words;) {
                uint32_t w0 = ci.pCode[wi];
                uint32_t wc = w0 >> 16;
                if (wc == 0) break;
                uint32_t opc = w0 & 0xFFFF;
                if (opc == 32 && wc > 3 && ci.pCode[wi + 1] <= bound)
                   ptr_base[ci.pCode[wi + 1]] = ci.pCode[wi + 3];
                else if (opc == 59 && wc > 2 && ci.pCode[wi + 2] <= bound)
                   var_type[ci.pCode[wi + 2]] = ci.pCode[wi + 1];
                else if (opc == 61 && wc > 3 && ci.pCode[wi + 2] <= bound)
                   load_ptr[ci.pCode[wi + 2]] = ci.pCode[wi + 3];
                wi += wc;
             }
             for (uint32_t wi = 5; wi < words;) {
                uint32_t w0 = ci.pCode[wi];
                uint32_t wc = w0 >> 16;
                if (wc == 0) break;
                if ((w0 & 0xFFFF) == 86 && wc > 4) {
                   uint32_t image_id = ci.pCode[wi + 3];
                   uint32_t base_type = 0;
                   if (image_id <= bound && load_ptr[image_id])
                      image_id = load_ptr[image_id];
                   if (image_id <= bound && var_type[image_id]) {
                      uint32_t ptype = var_type[image_id];
                      if (ptype <= bound)
                         base_type = ptr_base[ptype];
                   }
                   if (base_type && sampled_img_count < 64) {
                      bool seen = false;
                      for (unsigned k = 0; k < sampled_img_count; k++)
                         if (sampled_img_types[k] == base_type) seen = true;
                      if (!seen) sampled_img_types[sampled_img_count++] = base_type;
                   }
                }
                wi += wc;
             }
          }
          free(ptr_base);
          free(var_type);
          free(load_ptr);
          if (sampled_img_count) {
             patched_spirv = (uint32_t*)malloc(ci.codeSize);
             if (patched_spirv) {
                memcpy(patched_spirv, ci.pCode, ci.codeSize);
                unsigned patched_count = 0;
                for (uint32_t wi = 5; wi < words;) {
                   uint32_t w0 = patched_spirv[wi];
                   uint32_t wc = w0 >> 16;
                   if (wc == 0) break;
                   if ((w0 & 0xFFFF) == 25 && wc > 7) {
                      for (unsigned k = 0; k < sampled_img_count; k++) {
                         if (patched_spirv[wi + 1] == sampled_img_types[k] &&
                             (patched_spirv[wi + 7] & 0xFFFF) == 1) {
                            patched_spirv[wi + 7] = (patched_spirv[wi + 7] & 0xFFFF0000u);
                            patched_count++;
                         }
                      }
                   }
                   wi += wc;
                }
                if (patched_count && patched_count <= 64) {
                   WLOGM("[BCN-SPIRV-PATCH] sampled image types=%u", patched_count);
                   ci.pCode = patched_spirv;
                } else {
                   free(patched_spirv);
                   patched_spirv = NULL;
                }
             }
          }
       }
    }

   /* Diag experiment (DXVM_BCN_DIMPS_DIAG): Mali sampled reads of
    * arrayed ASTC images return zero. Downgrade arrayed sampled image
    * types to plain 2D (Arrayed=0) and rewrite sample coordinates
    * from vec3 to vec2 via OpCompositeExtract; paired with the
    * 2D_ARRAY->2D view downgrade in CreateImageView. */
   uint32_t *dimps_spirv = NULL;
   if (CHECK_FLAG("DXVM_BCN_DIMPS_DIAG") && ci.codeSize > 20) {
      uint32_t words = ci.codeSize / 4;
      uint32_t bound = (words > 3) ? ci.pCode[3] : 0;
      if (words > 5 && ci.pCode[0] == 0x07230203u && bound > 0 && bound < 1000000) {
         uint32_t *ptr_base = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint32_t *var_type = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint32_t *load_ptr = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint32_t *samp_img = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint32_t *samp_res = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint32_t *samp_imgop = (uint32_t*)calloc(bound + 1, sizeof(uint32_t));
         uint8_t *is_f32 = (uint8_t*)calloc(bound + 1, 1);
         uint32_t arr_types[64];
         unsigned arr_count = 0;
         uint32_t vec2_type = 0;
         if (ptr_base && var_type && load_ptr && samp_img && samp_res && samp_imgop && is_f32) {
            for (uint32_t wi = 5; wi < words;) {
               uint32_t w0 = ci.pCode[wi];
               uint32_t wc = w0 >> 16;
               if (wc == 0) break;
               uint32_t opc = w0 & 0xFFFF;
               if (opc == 22 && wc > 2 && ci.pCode[wi + 1] <= bound && ci.pCode[wi + 2] == 32)
                  is_f32[ci.pCode[wi + 1]] = 1;
               else if (opc == 32 && wc > 3 && ci.pCode[wi + 1] <= bound)
                  ptr_base[ci.pCode[wi + 1]] = ci.pCode[wi + 3];
               else if (opc == 59 && wc > 2 && ci.pCode[wi + 2] <= bound)
                  var_type[ci.pCode[wi + 2]] = ci.pCode[wi + 1];
               else if (opc == 61 && wc > 3 && ci.pCode[wi + 2] <= bound)
                  load_ptr[ci.pCode[wi + 2]] = ci.pCode[wi + 3];
               else if (opc == 27 && wc > 2 && ci.pCode[wi + 1] <= bound && ci.pCode[wi + 2] <= bound)
                  samp_img[ci.pCode[wi + 1]] = ci.pCode[wi + 2];
               else if (opc == 86 && wc > 3 && ci.pCode[wi + 2] <= bound) {
                  samp_res[ci.pCode[wi + 2]] = ci.pCode[wi + 1];
                  samp_imgop[ci.pCode[wi + 2]] = ci.pCode[wi + 3];
               }
               else if (opc == 25 && wc > 7 && ci.pCode[wi + 1] <= bound) {
                  if ((ci.pCode[wi + 3] & 0xFFFF) == 1 && (ci.pCode[wi + 5] & 0xFFFF) == 1 &&
                      arr_count < 64)
                     arr_types[arr_count++] = ci.pCode[wi + 1];
               }
               else if (opc == 23 && wc > 3 && !vec2_type &&
                        ci.pCode[wi + 2] <= bound && is_f32[ci.pCode[wi + 2]] &&
                        (ci.pCode[wi + 3] & 0xFFFF) == 2)
                  vec2_type = ci.pCode[wi + 1];
               wi += wc;
            }
         }
         if (arr_count)
            WLOGM("[BCN-DIMPS] arr=%u vec2=%u", arr_count, vec2_type ? 1u : 0u);
         if (arr_count && vec2_type) {
            uint32_t cap_words = words + 1024;
            dimps_spirv = (uint32_t*)malloc((size_t)cap_words * 4);
            if (dimps_spirv) {
               uint32_t next_id = bound;
               uint32_t out = 0;
               unsigned patched_samples = 0;
               for (uint32_t h = 0; h < 5 && h < words; h++)
                  dimps_spirv[out++] = ci.pCode[h];
               for (uint32_t wi = 5; wi < words;) {
                  uint32_t w0 = ci.pCode[wi];
                  uint32_t wc = w0 >> 16;
                  if (wc == 0) break;
                  uint32_t opc = w0 & 0xFFFF;
                  bool is_sample = (opc == 87 || opc == 88 || opc == 95) && wc > 4;
                  uint32_t itype = 0;
                  if (is_sample) {
                     uint32_t sid = ci.pCode[wi + 3];
                     uint32_t stype = (sid <= bound) ? samp_res[sid] : 0;
                     itype = (stype && stype <= bound) ? samp_img[stype] : 0;
                     if (!itype && sid <= bound) {
                        uint32_t imgop = samp_imgop[sid];
                        uint32_t var = (imgop && imgop <= bound) ? load_ptr[imgop] : load_ptr[sid];
                        if (var && var <= bound) {
                           uint32_t ptype = var_type[var];
                           if (ptype && ptype <= bound) itype = ptr_base[ptype];
                        }
                     }
                  }
                  bool patched_type = false;
                  for (unsigned k = 0; itype && k < arr_count; k++)
                     if (arr_types[k] == itype) patched_type = true;
                  if (patched_type) {
                     if (out + 6 + wc > cap_words) {
                        uint32_t *nb = (uint32_t*)realloc(dimps_spirv, (size_t)(cap_words + words + 6) * 4);
                        if (!nb) break;
                        dimps_spirv = nb;
                        cap_words += words + 6;
                     }
                     uint32_t new_id = next_id++;
                     dimps_spirv[out++] = (6u << 16) | 81u;
                     dimps_spirv[out++] = vec2_type;
                     dimps_spirv[out++] = new_id;
                     dimps_spirv[out++] = ci.pCode[wi + 4];
                     dimps_spirv[out++] = 0;
                     dimps_spirv[out++] = 1;
                     for (uint32_t k = 0; k < wc; k++)
                        dimps_spirv[out++] = (k == 4) ? new_id : ci.pCode[wi + k];
                     patched_samples++;
                  } else if (opc == 25 && wc > 7) {
                     bool is_arr = false;
                     for (unsigned k = 0; k < arr_count; k++)
                        if (arr_types[k] == ci.pCode[wi + 1]) is_arr = true;
                     for (uint32_t k = 0; k < wc; k++) {
                        uint32_t wv = ci.pCode[wi + k];
                        if (is_arr && k == 5)
                           wv &= 0xFFFF0000u;
                        dimps_spirv[out++] = wv;
                     }
                  } else {
                     for (uint32_t k = 0; k < wc; k++)
                        dimps_spirv[out++] = ci.pCode[wi + k];
                  }
                  wi += wc;
               }
               dimps_spirv[3] = next_id;
               if (arr_count)
                  WLOGM("[BCN-DIMPS] arr=%u vec2=%u patched=%u", arr_count, vec2_type ? 1u : 0u, patched_samples);
               if (patched_samples) {
                  ci.pCode = dimps_spirv;
                  ci.codeSize = out * 4;
               } else {
                  free(dimps_spirv);
                  dimps_spirv = NULL;
               }
            }
         }
         free(ptr_base);
         free(var_type);
         free(load_ptr);
         free(samp_img);
         free(samp_res);
         free(samp_imgop);
         free(is_f32);
      }
   }

if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG")) {
       static unsigned spirv_log_count = 0;
       unsigned nSample = 0, nFetch = 0, nRead = 0, nWrite = 0;
       unsigned nVarUniform = 0, nVarPush = 0, nVarStorage = 0, nVarUniformConst = 0;
       unsigned nImgSampled = 0, nImgStorage = 0, nImgSampledNoSampler = 0;
       uint32_t words = ci.codeSize / 4;
       if (words > 5) {
          for (uint32_t wi = 5; wi < words;) {
             uint32_t w0 = ci.pCode[wi];
             uint32_t wc = w0 >> 16;
             if (wc == 0) break;
             switch (w0 & 0xFFFF) {
                case 87: nSample++; break;
                case 88: nSample++; break;
                case 95: nFetch++; break;
                case 98: nRead++; break;
                case 99: nWrite++; break;
                case 59: /* OpVariable: storage class is operand 3 */
                   if (wc > 3) {
                      switch (ci.pCode[wi + 3] & 0xFFFF) {
                         case 0: nVarUniformConst++; break;
                         case 2: nVarUniform++; break;
                         case 9: nVarPush++; break;
                         case 12: nVarStorage++; break;
                         default: break;
                      }
                   }
                   break;
                case 19: /* OpTypeImage: Sampled operand is word 7 */
                   if (wc > 7) {
                      switch (ci.pCode[wi + 7] & 0xFFFF) {
                         case 0: nImgSampled++; break;
                         case 1: nImgStorage++; break;
                         case 2: nImgSampledNoSampler++; break;
                         default: break;
                      }
                   }
                   break;
                default: break;
             }
             wi += wc;
          }
       }
       if ((nSample || nFetch || nRead || nWrite) && spirv_log_count++ < 20) {
          WLOGM("[BCN-SPIRV] sampleImplicitLod=%u fetch=%u read=%u write=%u words=%u",
                nSample, nFetch, nRead, nWrite, words);
          WLOGM("[BCN-SPIRV2] vars uniform=%u push=%u storage=%u uniformConst=%u imgSampled=%u imgStorage=%u imgSampledNoSampler=%u",
                nVarUniform, nVarPush, nVarStorage, nVarUniformConst,
                nImgSampled, nImgStorage, nImgSampledNoSampler);
          static bool dumped_ps = false;
          if (!dumped_ps && nSample > 0) {
             dumped_ps = true;
             dxvm_dump_artifact("bcn_verify_ps", ci.pCode, ci.codeSize);
          }
       }
    }

   const VkResult result = CHECK(CreateShaderModule(device, &ci, pAllocator, pShaderModule));
   if (patched_spirv) free(patched_spirv);
   if (dimps_spirv) free(dimps_spirv);

   if (spirv1) free(spirv1);
   if (spirv2) free(spirv2);
   if (spirv3) free(spirv3);

   if (result == VK_SUCCESS && pShaderModule && *pShaderModule) {
      /* Fase 3 slice 1: record the module object. The base is initialized
       * from the ORIGINAL create info (pre-lowering bytecode), matching
       * how a native Mesa driver hashes/stores its module; lowering only
       * affected the copy sent downstream above. */
      dxvm_shader_module_create(wdev, pCreateInfo, *pShaderModule);
   }

   return result;
}

DXVM_CreatePipelineCache(VkDevice device,
                         const VkPipelineCacheCreateInfo* pCreateInfo,
                         const VkAllocationCallbacks* pAllocator,
                         VkPipelineCache* pPipelineCache)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   VkResult result = wdev->dispatch_table.CreatePipelineCache(wdev->dispatch_handle, pCreateInfo, pAllocator, pPipelineCache);
   if (result == VK_SUCCESS && pPipelineCache && *pPipelineCache)
      dxvm_pipeline_cache_create(wdev, pCreateInfo, *pPipelineCache);
   return result;
}

DXVM_DestroyPipelineCache(VkDevice device,
                          VkPipelineCache pipelineCache,
                          const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!pipelineCache)
      return;
   struct dxvm_pipeline_cache *wcache = get_dxvm_pipeline_cache(wdev, pipelineCache);
   if (wcache)
      dxvm_pipeline_cache_destroy(wdev, wcache);
   wdev->dispatch_table.DestroyPipelineCache(wdev->dispatch_handle, pipelineCache, pAllocator);
}

/* Fase 5 slice 2: pipeline-cache data entrypoints as own impls that
 * unwrap the DXVM tracking handle to its downstream backing. */
static VkPipelineCache
dxvm_unwrap_pipeline_cache(struct dxvm_device *wdev, VkPipelineCache pipelineCache)
{
   if (!pipelineCache)
      return VK_NULL_HANDLE;
   struct dxvm_pipeline_cache *wcache = get_dxvm_pipeline_cache(wdev, pipelineCache);
   return wcache ? wcache->dispatch_handle : pipelineCache;
}

DXVM_GetPipelineCacheData(VkDevice device,
                          VkPipelineCache pipelineCache,
                          size_t* pDataSize,
                          void* pData)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   return wdev->dispatch_table.GetPipelineCacheData(wdev->dispatch_handle,
                                                    dxvm_unwrap_pipeline_cache(wdev, pipelineCache),
                                                    pDataSize, pData);
}

DXVM_MergePipelineCaches(VkDevice device,
                         VkPipelineCache dstCache,
                         uint32_t srcCacheCount,
                         const VkPipelineCache* pSrcCaches)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkPipelineCache downstream_dst = dxvm_unwrap_pipeline_cache(wdev, dstCache);
   const VkPipelineCache *downstream_srcs = pSrcCaches;
   if (srcCacheCount > 0 && pSrcCaches) {
      VkPipelineCache *srcs = TEMP_ARRAY(wdev, &temp, VkPipelineCache, srcCacheCount, pSrcCaches);
      for (uint32_t i = 0; i < srcCacheCount; i++)
         srcs[i] = dxvm_unwrap_pipeline_cache(wdev, srcs[i]);
      downstream_srcs = srcs;
   }
   VkResult result = wdev->dispatch_table.MergePipelineCaches(wdev->dispatch_handle,
                                                              downstream_dst, srcCacheCount,
                                                              downstream_srcs);
   free_temp_objects(&temp);
   return result;
}

DXVM_DestroyShaderModule(VkDevice device,
                         VkShaderModule shaderModule,
                         const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!shaderModule)
      return;
   struct dxvm_shader_module *wmod = get_dxvm_shader_module(wdev, shaderModule);
   if (wmod)
      dxvm_shader_module_destroy(wdev, wmod);
   wdev->dispatch_table.DestroyShaderModule(wdev->dispatch_handle, shaderModule, pAllocator);
}

/* --- DXVK 3.x compatibility helpers ------------------------------------- */

static VkAttachmentLoadOp
dxvm_load_op(VkAttachmentLoadOp op)
{
   return op == VK_ATTACHMENT_LOAD_OP_NONE ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : op;
}

static VkAttachmentStoreOp
dxvm_store_op(VkAttachmentStoreOp op)
{
   return op == VK_ATTACHMENT_STORE_OP_NONE ? VK_ATTACHMENT_STORE_OP_DONT_CARE : op;
}

static void
dxvm_patch_load_store_none(VkAttachmentDescription2 *attachments, uint32_t count)
{
   for (uint32_t i = 0; i < count; i++) {
      attachments[i].loadOp = dxvm_load_op(attachments[i].loadOp);
      attachments[i].stencilLoadOp = dxvm_load_op(attachments[i].stencilLoadOp);
      attachments[i].storeOp = dxvm_store_op(attachments[i].storeOp);
      attachments[i].stencilStoreOp = dxvm_store_op(attachments[i].stencilStoreOp);
   }
}

/* DXVK 3.x chains maintenance5's VkPipelineCreateFlags2CreateInfo into the
 * pipeline create info. The Mali blob has no maintenance5, so hand it a copy of
 * the chain without that struct. Flags2 is only logged: the bits DXVK sets here
 * (library/descriptor-heap) have no legacy equivalent and are not used on this
 * path. */
static void
dxvm_strip_pipeline_flags2(struct dxvm_device *wdev,
                           struct temporary_objects *temp,
                           VkBaseInStructure **head_ptr)
{
   VkBaseInStructure *head = NULL;
   VkBaseInStructure *tail = NULL;
   bool removed = false;

   for (const VkBaseInStructure *item = *head_ptr; item; item = item->pNext) {
      if (item->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO) {
         const VkPipelineCreateFlags2CreateInfo *flags2 =
            (const VkPipelineCreateFlags2CreateInfo *) item;
         WLOG("Stripping VkPipelineCreateFlags2CreateInfo (flags=0x%llx)",
              (unsigned long long) flags2->flags);
         removed = true;
         continue;
      }
      size_t item_size = vk_structure_type_size(item->sType);
      if (item_size == 0) {
         continue;
      }
      VkBaseInStructure *copy = TEMP_ALLOC(wdev, temp, VkBaseInStructure, item_size);
      if (!copy)
         return;
      memcpy(copy, item, item_size);
      copy->pNext = NULL;
      if (!head)
         head = copy;
      else
         tail->pNext = copy;
      tail = copy;
   }

   if (removed)
      *head_ptr = head;
}


/* VK_KHR_maintenance5 lets an application chain VkShaderModuleCreateInfo into
 * VkPipelineShaderStageCreateInfo::pNext instead of creating a separate shader
 * module. DXVM advertises maintenance5 for DXVK 3.x, but the Mali blob does not
 * implement it. Fase 3 slice 2: materialize the chained struct through the
 * native shader-module create path (dxvm_CreateShaderModule, which applies
 * the per-driver SPIR-V lowering and records the dxvm_shader_module object),
 * then drop the chained struct from the copied chain before the driver call.
 * The caller destroys the module once pipeline creation finished. */

static VkResult
dxvm_materialize_chained_shader_module(struct dxvm_device *wdev,
                                   struct temporary_objects *temp,
                                   VkPipelineShaderStageCreateInfo *stage,
                                   VkShaderModule *module_out)
{
   *module_out = VK_NULL_HANDLE;
   if (stage->module != VK_NULL_HANDLE || !stage->pNext)
      return VK_SUCCESS;

   const VkShaderModuleCreateInfo *module_ci = NULL;
   for (const VkBaseInStructure *item = stage->pNext; item; item = item->pNext) {
      if (item->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) {
         module_ci = (const VkShaderModuleCreateInfo *) item;
         break;
      }
   }
   if (!module_ci)
      return VK_SUCCESS;

   VkBaseInStructure *head = NULL;
   VkBaseInStructure *tail = NULL;
   for (const VkBaseInStructure *item = stage->pNext; item; item = item->pNext) {
      if (item->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO)
         continue;
      size_t item_size = vk_structure_type_size(item->sType);
      if (item_size == 0) {
         WLOGE("Dropping unknown pNext struct %d while emulating maintenance5",
               (int) item->sType);
         continue;
      }
      VkBaseInStructure *copy =
         TEMP_ALLOC(wdev, temp, VkBaseInStructure, item_size);
      if (!copy)
         return VK_ERROR_OUT_OF_HOST_MEMORY;
      memcpy(copy, item, item_size);
      copy->pNext = NULL;
      if (!head)
         head = copy;
      else
         tail->pNext = copy;
      tail = copy;
   }

   VkShaderModule module = VK_NULL_HANDLE;
   VkResult result = dxvm_CreateShaderModule((VkDevice) wdev, module_ci, NULL, &module);
   if (result != VK_SUCCESS) {
      WLOGE("Failed to materialize chained shader module: %d", result);
      return result;
   }

   stage->pNext = head;
   stage->module = module;
   *module_out = module;
   return VK_SUCCESS;
}

static void
dxvm_patch_pipeline_dxvk3(struct dxvm_device *wdev,
                          struct temporary_objects *temp,
                          VkGraphicsPipelineCreateInfo *ci)
{
   /* VK_EXT_depth_clip_enable: core depthClampEnable is the closest match for
    * depthClipEnable=false (clamp instead of clip). Never edit the caller's
    * pNext chain or rasterization state; DXVK reuses them across pipelines.
    * Deep-copy the entire chain first, then patch only our own copies. */
   VkBaseInStructure *head = NULL;
   VkBaseInStructure *tail = NULL;
   for (const VkBaseInStructure *item = ci->pNext; item; item = item->pNext) {
      size_t item_size = vk_structure_type_size(item->sType);
      if (item_size == 0)
         continue;
      VkBaseInStructure *copy =
         TEMP_ALLOC(wdev, temp, VkBaseInStructure, item_size);
      if (!copy)
         continue;
      memcpy(copy, item, item_size);
      copy->pNext = NULL;
      if (!head)
         head = copy;
      else
         tail->pNext = copy;
      tail = copy;
   }
   ci->pNext = head;

   for (VkBaseInStructure *pnext = head; pnext;
        pnext = (VkBaseInStructure *)pnext->pNext) {
      if (pnext->sType ==
          VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT) {
         VkPipelineRasterizationDepthClipStateCreateInfoEXT *dc =
            (VkPipelineRasterizationDepthClipStateCreateInfoEXT *) pnext;
         if (dc->depthClipEnable == VK_FALSE && ci->pRasterizationState) {
            VkPipelineRasterizationStateCreateInfo *rs =
               TEMP_OBJECT(wdev, temp, VkPipelineRasterizationStateCreateInfo,
                           ci->pRasterizationState);
            WLOG("Emulating depthClipEnable=false with depthClampEnable=true");
            rs->depthClampEnable = VK_TRUE;
            dc->depthClipEnable = VK_TRUE;
            ci->pRasterizationState = rs;
         }
         break;
      }
   }

   /* dualSrcBlend: rewrite dual-source factors to a single-source
    * approximation rather than handing unsupported factors to the driver.
    * Copy the blend state and attachments so DXVK's structs stay untouched. */
   if (!ci->pColorBlendState || !ci->pColorBlendState->pAttachments)
      return;
   VkPipelineColorBlendStateCreateInfo *cbs =
      TEMP_OBJECT(wdev, temp, VkPipelineColorBlendStateCreateInfo,
                  ci->pColorBlendState);
   VkPipelineColorBlendAttachmentState *atts =
      TEMP_ARRAY(wdev, temp, VkPipelineColorBlendAttachmentState,
                 cbs->attachmentCount, cbs->pAttachments);
   cbs->pAttachments = atts;
   ci->pColorBlendState = cbs;

   for (uint32_t i = 0; i < cbs->attachmentCount; i++) {
      bool dual = atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_SRC1_COLOR ||
                  atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR ||
                  atts[i].srcAlphaBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA ||
                  atts[i].srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA ||
                  atts[i].dstColorBlendFactor == VK_BLEND_FACTOR_SRC1_COLOR ||
                  atts[i].dstAlphaBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA;
      if (!dual)
         continue;
      WLOG("Dual-source blend factors requested; approximating with SRC_ALPHA/ONE_MINUS_SRC_ALPHA");
      if (atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_SRC1_COLOR ||
          atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA)
         atts[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      if (atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR ||
          atts[i].srcColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA)
         atts[i].srcColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      if (atts[i].dstColorBlendFactor == VK_BLEND_FACTOR_SRC1_COLOR ||
          atts[i].dstColorBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA)
         atts[i].dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      if (atts[i].srcAlphaBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA)
         atts[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
      if (atts[i].srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA)
         atts[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      if (atts[i].dstAlphaBlendFactor == VK_BLEND_FACTOR_SRC1_ALPHA)
         atts[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
   }
}

DXVM_CreateQueryPool(VkDevice device,
                     const VkQueryPoolCreateInfo* pCreateInfo,
                     const VkAllocationCallbacks* pAllocator,
                     VkQueryPool* pQueryPool)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   VkResult result = wdev->dispatch_table.CreateQueryPool(wdev->dispatch_handle, pCreateInfo, pAllocator, pQueryPool);
   if (result == VK_SUCCESS && pQueryPool && *pQueryPool)
      dxvm_query_pool_create(wdev, pCreateInfo, *pQueryPool);
   return result;
}

DXVM_DestroyQueryPool(VkDevice device,
                      VkQueryPool queryPool,
                      const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!queryPool)
      return;
   struct dxvm_query_pool *wpool = get_dxvm_query_pool(wdev, queryPool);
   if (wpool)
      dxvm_query_pool_destroy(wdev, wpool);
   wdev->dispatch_table.DestroyQueryPool(wdev->dispatch_handle, queryPool, pAllocator);
}

DXVM_CreateEvent(VkDevice device,
                 const VkEventCreateInfo* pCreateInfo,
                 const VkAllocationCallbacks* pAllocator,
                 VkEvent* pEvent)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   VkResult result = wdev->dispatch_table.CreateEvent(wdev->dispatch_handle, pCreateInfo, pAllocator, pEvent);
   if (result == VK_SUCCESS && pEvent && *pEvent)
      dxvm_event_create(wdev, pCreateInfo, *pEvent);
   return result;
}

DXVM_DestroyEvent(VkDevice device,
                  VkEvent event,
                  const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!event)
      return;
   struct dxvm_event *we = get_dxvm_event(wdev, event);
   if (we)
      dxvm_event_destroy(wdev, we);
   wdev->dispatch_table.DestroyEvent(wdev->dispatch_handle, event, pAllocator);
}

/* Fase 5 slice 1: query/event command entrypoints as own impls that
 * unwrap the DXVM tracking handle to its downstream backing before
 * forwarding (previously generated passthrough trampolines). */
static VkQueryPool
dxvm_unwrap_query_pool(struct dxvm_device *wdev, VkQueryPool queryPool)
{
   if (!queryPool)
      return VK_NULL_HANDLE;
   struct dxvm_query_pool *wpool = get_dxvm_query_pool(wdev, queryPool);
   return wpool ? wpool->dispatch_handle : queryPool;
}

static VkEvent
dxvm_unwrap_event(struct dxvm_device *wdev, VkEvent event)
{
   if (!event)
      return VK_NULL_HANDLE;
   struct dxvm_event *we = get_dxvm_event(wdev, event);
   return we ? we->dispatch_handle : event;
}

DXVM_GetQueryPoolResults(VkDevice device,
                         VkQueryPool queryPool,
                         uint32_t firstQuery,
                         uint32_t queryCount,
                         size_t dataSize,
                         void* pData,
                         VkDeviceSize stride,
                         VkQueryResultFlags flags)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   return wdev->dispatch_table.GetQueryPoolResults(wdev->dispatch_handle,
                                                    dxvm_unwrap_query_pool(wdev, queryPool),
                                                    firstQuery, queryCount, dataSize,
                                                    pData, stride, flags);
}

DXVM_CmdBeginQuery(VkCommandBuffer commandBuffer,
                   VkQueryPool queryPool,
                   uint32_t query,
                   VkQueryControlFlags flags)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   wcb->device->dispatch_table.CmdBeginQuery(wcb->dispatch_handle,
                                              dxvm_unwrap_query_pool(wcb->device, queryPool),
                                              query, flags);
}

DXVM_CmdEndQuery(VkCommandBuffer commandBuffer,
                 VkQueryPool queryPool,
                 uint32_t query)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   wcb->device->dispatch_table.CmdEndQuery(wcb->dispatch_handle,
                                            dxvm_unwrap_query_pool(wcb->device, queryPool),
                                            query);
}

DXVM_CmdResetQueryPool(VkCommandBuffer commandBuffer,
                       VkQueryPool queryPool,
                       uint32_t firstQuery,
                       uint32_t queryCount)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   wcb->device->dispatch_table.CmdResetQueryPool(wcb->dispatch_handle,
                                                  dxvm_unwrap_query_pool(wcb->device, queryPool),
                                                  firstQuery, queryCount);
}

DXVM_CmdWriteTimestamp(VkCommandBuffer commandBuffer,
                       VkPipelineStageFlagBits pipelineStage,
                       VkQueryPool queryPool,
                       uint32_t query)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   wcb->device->dispatch_table.CmdWriteTimestamp(wcb->dispatch_handle, pipelineStage,
                                                  dxvm_unwrap_query_pool(wcb->device, queryPool),
                                                  query);
}

DXVM_CmdCopyQueryPoolResults(VkCommandBuffer commandBuffer,
                             VkQueryPool queryPool,
                             uint32_t firstQuery,
                             uint32_t queryCount,
                             VkBuffer dstBuffer,
                             VkDeviceSize dstOffset,
                             VkDeviceSize stride,
                             VkQueryResultFlags flags)
{
   VK_FROM_HANDLE(dxvm_command_buffer, wcb, commandBuffer);
   VkBuffer downstream_buf = dstBuffer;
   if (dstBuffer) {
      struct dxvm_buffer *wbuf = get_dxvm_buffer(wcb->device, dstBuffer);
      if (wbuf)
         downstream_buf = wbuf->dispatch_handle;
   }
   wcb->device->dispatch_table.CmdCopyQueryPoolResults(wcb->dispatch_handle,
                                                       dxvm_unwrap_query_pool(wcb->device, queryPool),
                                                       firstQuery, queryCount,
                                                       downstream_buf, dstOffset, stride, flags);
}

DXVM_GetEventStatus(VkDevice device,
                    VkEvent event)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   return wdev->dispatch_table.GetEventStatus(wdev->dispatch_handle,
                                               dxvm_unwrap_event(wdev, event));
}

DXVM_DestroyPipeline(VkDevice device,
                     VkPipeline pipeline,
                     const VkAllocationCallbacks* pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (!pipeline)
      return;
   struct dxvm_pipeline *wp = get_dxvm_pipeline(wdev, pipeline);
   if (wp)
      dxvm_pipeline_destroy(wdev, wp);
   wdev->dispatch_table.DestroyPipeline(wdev->dispatch_handle, pipeline, pAllocator);
}

DXVM_CreateGraphicsPipelines(
    VkDevice device,
    VkPipelineCache pipelineCache,
    uint32_t createInfoCount,
    const VkGraphicsPipelineCreateInfo* pCreateInfos,
    const VkAllocationCallbacks* pAllocator,
    VkPipeline* pPipelines) {
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkGraphicsPipelineCreateInfo* create_infos = TEMP_ARRAY(wdev, &temp, VkGraphicsPipelineCreateInfo, createInfoCount, pCreateInfos);

   for (uint32_t i = 0; i < createInfoCount; i++) {
      dxvm_patch_pipeline_dxvk3(wdev, &temp, &create_infos[i]);
      if (CHECK_FLAG("DXVM_STRIP_M5_PIPELINE_STRUCTS"))
         dxvm_strip_pipeline_flags2(wdev, &temp, (VkBaseInStructure **) &create_infos[i].pNext);
   }

   VkShaderModule* chained_modules = TEMP_ALLOC(
      wdev, &temp, VkShaderModule,
      sizeof(VkShaderModule) * (createInfoCount * 5 + 1));
   uint32_t chained_module_count = 0;
   VkResult result = chained_modules ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;

   for (uint32_t i = 0; i < createInfoCount && result == VK_SUCCESS; i++) {
      VkGraphicsPipelineCreateInfo* ci = &create_infos[i];
      VkPipelineShaderStageCreateInfo* stages = TEMP_ARRAY(
         wdev, &temp, VkPipelineShaderStageCreateInfo,
         ci->stageCount, ci->pStages);
      if (!stages) {
         result = VK_ERROR_OUT_OF_HOST_MEMORY;
         break;
      }
      ci->pStages = stages;
      for (uint32_t j = 0; j < ci->stageCount; j++) {
         VkShaderModule module = VK_NULL_HANDLE;
         result = dxvm_materialize_chained_shader_module(
            wdev, &temp, &stages[j], &module);
         if (result != VK_SUCCESS)
            break;
         if (module != VK_NULL_HANDLE)
            chained_modules[chained_module_count++] = module;
      }
   }

   // Check for fillModeNonSolid support
   if (!wdev->physical->base_supported_features.fillModeNonSolid) {
      for (int i = 0; i < createInfoCount; i++) {
         if (!create_infos[i].pRasterizationState || create_infos[i].pRasterizationState->polygonMode != VK_POLYGON_MODE_LINE) {
            continue;
         }
         WLOG("VK_POLYGON_MODE_LINE requested, but fillModeNonSolid is not supported on this device, using VK_POLYGON_MODE_FILL instead");
         ((VkPipelineRasterizationStateCreateInfo*) create_infos[i].pRasterizationState)->polygonMode = VK_POLYGON_MODE_FILL;
      }
   }

   // Check for geometryShader support, needed for PVR GPUs
   // See https://gist.github.com/leegao/e24afbb5f55fe678139197d703d7f600#file-gistfile1-txt-L69
   if (!wdev->physical->base_supported_features.geometryShader) {
      for (int i = 0; i < createInfoCount; i++) {
         VkGraphicsPipelineCreateInfo* ci = &create_infos[i];
         // Get the number of non-geometryShader stages
         int stageCount = 0;
         for (int j = 0; j < ci->stageCount; j++) {
            if ((ci->pStages[j].stage & VK_SHADER_STAGE_GEOMETRY_BIT) == 0) {
               stageCount++;
            }
         }
         if (stageCount != ci->stageCount) {
            continue;
         }
         int idx = 0;
         VkPipelineShaderStageCreateInfo* stages = TEMP_ALLOC(
            wdev, &temp, VkPipelineShaderStageCreateInfo, sizeof(VkPipelineShaderStageCreateInfo) * stageCount);
         for (int j = 0; j < ci->stageCount; j++) {
            if ((ci->pStages[j].stage & VK_SHADER_STAGE_GEOMETRY_BIT) == 0) {
               stages[idx++] = ci->pStages[j];
            }
         }
         WLOG("A VK_SHADER_STAGE_GEOMETRY stage requested, but geometryShader not supported, disabling it instead.");
         ci->stageCount = stageCount;
         ci->pStages = stages;
      }
   }

   /* The Mali blob compiler access-violates (null+0x40) inside
    * vkCreateGraphicsPipelines for DXVK-d3d9 FFP pipelines whose
    * vertex input has instance-rate bindings but no
    * VkPipelineVertexInputDivisorStateCreateInfoEXT in the chain
    * (the extension is faked by DXVM; the blob does not expose
    * it). Device dumps show the crashing signature carries many
    * stride-0 dummy attributes on the instance binding (13 in
    * sim_d9_phase1_ffp_sm3), while healthy DXVK-d3d11 template
    * pipelines declare the instance binding with no attributes
    * on it and compile fine — so require >= 8 attributes on
    * instance-rate bindings. Pipelines carrying the divisor
    * struct (vkd3d-proton) are unaffected. DXVK tolerates the
    * error and the affected draws simply fail instead of the
    * process dying. DXVM_NO_DX9_PIPE_GUARD=1 opts out. */
   /* Mali-blob crash workaround: PanVK compiles these pipelines fine,
    * and rejecting them there breaks DXVK's GPL vertex-input library
    * creation instead of failing gracefully. Fail-safe direction:
    * guard stays on for Mali and every unknown downstream, and is
    * only skipped for the proven-safe PanVK. */
   if (result == VK_SUCCESS && wdev->physical->driver != DXVM_DRIVER_PANVK &&
       !CHECK_FLAG("DXVM_NO_DX9_PIPE_GUARD")) {
      for (uint32_t i = 0; i < createInfoCount && result == VK_SUCCESS; i++) {
         const VkPipelineVertexInputStateCreateInfo *vis = pCreateInfos[i].pVertexInputState;
         bool instanced = false;
         bool hasDivisor = false;
         uint32_t instAttrs = 0;
         if (vis) {
            for (uint32_t b = 0; b < vis->vertexBindingDescriptionCount; b++) {
               if (vis->pVertexBindingDescriptions[b].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE)
                  instanced = true;
            }
            for (uint32_t a = 0; a < vis->vertexAttributeDescriptionCount; a++) {
               for (uint32_t b = 0; b < vis->vertexBindingDescriptionCount; b++) {
                  if (vis->pVertexBindingDescriptions[b].binding == vis->pVertexAttributeDescriptions[a].binding &&
                      vis->pVertexBindingDescriptions[b].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE)
                     instAttrs++;
               }
            }
         }
         for (const VkBaseInStructure *item = pCreateInfos[i].pNext; item; item = item->pNext) {
            if (item->sType == VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT)
               hasDivisor = true;
         }
         if (instanced && !hasDivisor && instAttrs >= 8) {
            WLOGM("[DX9PIPE-GUARD] rejecting pipeline%u with %u instance attrs and no divisor state", i, instAttrs);
            result = VK_ERROR_VALIDATION_FAILED_EXT;
         }
      }
   }
   if (result == VK_SUCCESS) {
      /* Fase 3 slice 3: forward the downstream backing cache handle. */
      VkPipelineCache downstream_cache = pipelineCache;
      if (pipelineCache) {
         struct dxvm_pipeline_cache *wcache = get_dxvm_pipeline_cache(wdev, pipelineCache);
         if (wcache)
            downstream_cache = wcache->dispatch_handle;
      }
      for (uint32_t i = 0; i < createInfoCount; i++)
      result = CHECK(CreateGraphicsPipelines(device, downstream_cache, createInfoCount, create_infos, pAllocator, pPipelines));
      if (result == VK_SUCCESS && pPipelines) {
         for (uint32_t i = 0; i < createInfoCount; i++) {
            if (pPipelines[i])
               dxvm_pipeline_create(wdev, VK_PIPELINE_BIND_POINT_GRAPHICS, downstream_cache, pPipelines[i]);
         }
      }
   }

   for (uint32_t i = 0; i < chained_module_count; i++)
      CHECKV(DestroyShaderModule(device, chained_modules[i], NULL));

   free_temp_objects(&temp);
   return result;
}

DXVM_CreateComputePipelines(
    VkDevice device,
    VkPipelineCache pipelineCache,
    uint32_t createInfoCount,
    const VkComputePipelineCreateInfo* pCreateInfos,
    const VkAllocationCallbacks* pAllocator,
    VkPipeline* pPipelines) {
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   struct temporary_objects temp;
   list_inithead(&temp.objects);
   VkComputePipelineCreateInfo* create_infos = TEMP_ARRAY(
      wdev, &temp, VkComputePipelineCreateInfo, createInfoCount, pCreateInfos);
   VkShaderModule* chained_modules = TEMP_ALLOC(
      wdev, &temp, VkShaderModule, sizeof(VkShaderModule) * (createInfoCount + 1));
   uint32_t chained_module_count = 0;
   VkResult result = (create_infos && chained_modules)
      ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;

   for (uint32_t i = 0; i < createInfoCount && result == VK_SUCCESS; i++) {
      VkShaderModule module = VK_NULL_HANDLE;
      if (CHECK_FLAG("DXVM_STRIP_M5_PIPELINE_STRUCTS"))
         dxvm_strip_pipeline_flags2(wdev, &temp, (VkBaseInStructure **) &create_infos[i].pNext);
      result = dxvm_materialize_chained_shader_module(
         wdev, &temp, &create_infos[i].stage, &module);
      if (result != VK_SUCCESS)
         break;
      if (module != VK_NULL_HANDLE)
         chained_modules[chained_module_count++] = module;
   }

   if (result == VK_SUCCESS) {
      /* Fase 3 slice 3: forward the downstream backing cache handle. */
      VkPipelineCache downstream_cache = pipelineCache;
      if (pipelineCache) {
         struct dxvm_pipeline_cache *wcache = get_dxvm_pipeline_cache(wdev, pipelineCache);
         if (wcache)
            downstream_cache = wcache->dispatch_handle;
      }
      result = CHECK(CreateComputePipelines(device, downstream_cache, createInfoCount, create_infos, pAllocator, pPipelines));
      if (result == VK_SUCCESS && pPipelines) {
         for (uint32_t i = 0; i < createInfoCount; i++) {
            if (pPipelines[i])
               dxvm_pipeline_create(wdev, VK_PIPELINE_BIND_POINT_COMPUTE, downstream_cache, pPipelines[i]);
         }
      }
   }

   for (uint32_t i = 0; i < chained_module_count; i++)
      CHECKV(DestroyShaderModule(device, chained_modules[i], NULL));

   free_temp_objects(&temp);
   return result;
}

DXVM_CreateRenderPass(VkDevice device,
                         const VkRenderPassCreateInfo* pCreateInfo,
                         const VkAllocationCallbacks* pAllocator,
                         VkRenderPass* pRenderPass)
{
   VK_FROM_HANDLE(dxvm_device, wdev, device);
   if (wdev->depth_override_mode == OVERRIDE_NONE) {
      return CHECK(CreateRenderPass(device, pCreateInfo, pAllocator, pRenderPass));
   }

   struct temporary_objects temp;
   list_inithead(&temp.objects);

   VkRenderPassCreateInfo *ci = TEMP_OBJECT(wdev, &temp, VkRenderPassCreateInfo, pCreateInfo);
   VkAttachmentDescription *attachments = TEMP_ARRAY(wdev, &temp, VkAttachmentDescription,
                                                     pCreateInfo->attachmentCount, pCreateInfo->pAttachments);
   ci->pAttachments = attachments;

   for (uint32_t i = 0; i < pCreateInfo->attachmentCount; i++) {
      attachments[i].loadOp = dxvm_load_op(attachments[i].loadOp);
      attachments[i].stencilLoadOp = dxvm_load_op(attachments[i].stencilLoadOp);
      attachments[i].storeOp = dxvm_store_op(attachments[i].storeOp);
      attachments[i].stencilStoreOp = dxvm_store_op(attachments[i].stencilStoreOp);

      VkFormat original_format = attachments[i].format;
      VkFormat new_format = get_depth_stencil_vk_format(wdev, original_format);
      if (new_format != original_format) {
         WLOGD("Patching RenderPass attachment[%d] from %d to %d", i, original_format, new_format);
         attachments[i].format = new_format;

         // Remove the stencil layout for OVERRIDE_D16
         bool had_stencil = HAS_STENCIL(original_format);
         bool has_stencil = HAS_STENCIL(new_format);

         if (had_stencil && !has_stencil) {
            WLOGD(" + Patching RenderPass attachment[%d] layout due to stencil removal", i);
            if (attachments[i].initialLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
               attachments[i].initialLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            if (attachments[i].finalLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
               attachments[i].finalLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            if (attachments[i].initialLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL)
               attachments[i].initialLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
            if (attachments[i].finalLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL)
               attachments[i].finalLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
         }
      }
   }

   VkResult result = CHECK(CreateRenderPass(device, ci, pAllocator, pRenderPass));
   free_temp_objects(&temp);
   return result;
}

DXVM_CmdPipelineBarrier(
    VkCommandBuffer commandBuffer,
    VkPipelineStageFlags srcStageMask,
    VkPipelineStageFlags dstStageMask,
    VkDependencyFlags dependencyFlags,
    uint32_t memoryBarrierCount,
    const VkMemoryBarrier* pMemoryBarriers,
    uint32_t bufferMemoryBarrierCount,
    const VkBufferMemoryBarrier* pBufferMemoryBarriers,
    uint32_t imageMemoryBarrierCount,
    const VkImageMemoryBarrier* pImageMemoryBarriers)
{
    VK_FROM_HANDLE(dxvm_command_buffer, base, commandBuffer);
    VkImageMemoryBarrier* barriers = (VkImageMemoryBarrier*) pImageMemoryBarriers;
    struct temporary_objects temp;
    list_inithead(&temp.objects);
    if (imageMemoryBarrierCount > 0) {
        barriers = TEMP_ARRAY(base->device, &temp, VkImageMemoryBarrier, imageMemoryBarrierCount, pImageMemoryBarriers);
        for (int i = 0; i < imageMemoryBarrierCount; i++) {
            struct dxvm_image* wimg = get_dxvm_image(base->device, barriers[i].image);
            if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && wimg && wimg->is_bcn_astc) {
                static unsigned bar_count = 0;
                if (bar_count++ < 300) {
                    WLOGM("[BCN-BAR] img=%p layout=%d->%d aspect=%u mip=%u+%u layer=%u+%u stages=%u->%u access=0x%x->0x%x",
                          (void*)barriers[i].image, (int)barriers[i].oldLayout, (int)barriers[i].newLayout,
                          barriers[i].subresourceRange.aspectMask,
                          barriers[i].subresourceRange.baseMipLevel, barriers[i].subresourceRange.levelCount,
                          barriers[i].subresourceRange.baseArrayLayer, barriers[i].subresourceRange.layerCount,
                          srcStageMask, dstStageMask,
                          barriers[i].srcAccessMask, barriers[i].dstAccessMask);
                }
            }
            // VUID-VkImageMemoryBarrier-subresourceRange-09601
            if (wimg && !HAS_STENCIL(wimg->format) && (barriers[i].subresourceRange.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                barriers[i].subresourceRange.aspectMask &= ~VK_IMAGE_ASPECT_STENCIL_BIT;
            }
        }
    }
    CHECKV(CmdPipelineBarrier(commandBuffer, srcStageMask, dstStageMask, dependencyFlags,
        memoryBarrierCount, pMemoryBarriers,
        bufferMemoryBarrierCount, pBufferMemoryBarriers,
        imageMemoryBarrierCount, barriers));
    free_temp_objects(&temp);
}

/* DXVK 3.x records every barrier through vkCmdPipelineBarrier2, so the same
 * stencil-aspect fixup the v1 entrypoint above applies must run here too.
 * Deep-copy only the image barriers and patch our own copies. */
DXVM_CmdPipelineBarrier2(
    VkCommandBuffer commandBuffer,
    const VkDependencyInfo* pDependencyInfo)
{
    VK_FROM_HANDLE(dxvm_command_buffer, base, commandBuffer);
    struct temporary_objects temp;
    list_inithead(&temp.objects);
    VkDependencyInfo info = *pDependencyInfo;
    if (info.imageMemoryBarrierCount > 0) {
        VkImageMemoryBarrier2* barriers = TEMP_ARRAY(base->device, &temp, VkImageMemoryBarrier2,
                                                     info.imageMemoryBarrierCount,
                                                     pDependencyInfo->pImageMemoryBarriers);
        info.pImageMemoryBarriers = barriers;
        for (uint32_t i = 0; i < info.imageMemoryBarrierCount; i++) {
            struct dxvm_image* wimg = get_dxvm_image(base->device, barriers[i].image);
            if (CHECK_FLAG("DXVM_BCN_ASTC_DIAG") && wimg && wimg->is_bcn_astc) {
                static unsigned bar_count = 0;
                if (bar_count++ < 300) {
                    WLOGM("[BCN-BAR2] img=%p layout=%d->%d aspect=%u mip=%u+%u layer=%u+%u stages=%llu->%llu access=0x%llx->0x%llx",
                          (void*)barriers[i].image, (int)barriers[i].oldLayout, (int)barriers[i].newLayout,
                          barriers[i].subresourceRange.aspectMask,
                          barriers[i].subresourceRange.baseMipLevel, barriers[i].subresourceRange.levelCount,
                          barriers[i].subresourceRange.baseArrayLayer, barriers[i].subresourceRange.layerCount,
                          (unsigned long long)barriers[i].srcStageMask, (unsigned long long)barriers[i].dstStageMask,
                          (unsigned long long)barriers[i].srcAccessMask, (unsigned long long)barriers[i].dstAccessMask);
                }
            }
            // VUID-VkImageMemoryBarrier2-subresourceRange-09601
            if (wimg && !HAS_STENCIL(wimg->format) && (barriers[i].subresourceRange.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0) {
                barriers[i].subresourceRange.aspectMask &= ~VK_IMAGE_ASPECT_STENCIL_BIT;
            }
        }
    }
    {
        VkImageMemoryBarrier2 *barriers = (VkImageMemoryBarrier2 *)info.pImageMemoryBarriers;
        uint32_t extra = 0;
        for (uint32_t i = 0; i < info.imageMemoryBarrierCount; i++) {
            struct dxvm_image *wimg = get_dxvm_image(base->device, barriers[i].image);
            if (wimg && wimg->layer_image_count > 0) {
                uint32_t baseL = barriers[i].subresourceRange.baseArrayLayer;
                uint32_t cnt = barriers[i].subresourceRange.layerCount;
                if (cnt == VK_REMAINING_ARRAY_LAYERS)
                    cnt = wimg->vk.array_layers - baseL;
                if (baseL < wimg->layer_image_count) {
                    uint32_t avail = wimg->layer_image_count - baseL;
                    extra += cnt < avail ? cnt : avail;
                }
            }
        }
        if (extra > 0) {
            uint32_t total = info.imageMemoryBarrierCount + extra;
            VkImageMemoryBarrier2 *expanded = TEMP_ALLOC(base->device, &temp, VkImageMemoryBarrier2, total * sizeof(VkImageMemoryBarrier2));
            if (expanded) {
                uint32_t wpos = 0;
                for (uint32_t i = 0; i < info.imageMemoryBarrierCount; i++) {
                    expanded[wpos++] = barriers[i];
                    struct dxvm_image *wimg = get_dxvm_image(base->device, barriers[i].image);
                    if (wimg && wimg->layer_image_count > 0) {
                        uint32_t baseL = barriers[i].subresourceRange.baseArrayLayer;
                        uint32_t cnt = barriers[i].subresourceRange.layerCount;
                        if (cnt == VK_REMAINING_ARRAY_LAYERS)
                            cnt = wimg->vk.array_layers - baseL;
                        for (uint32_t li = 0; li < cnt && baseL + li < wimg->layer_image_count; li++) {
                            VkImageMemoryBarrier2 nb = barriers[i];
                            nb.image = wimg->layer_images[baseL + li];
                            nb.subresourceRange.baseArrayLayer = 0;
                            nb.subresourceRange.layerCount = 1;
                            expanded[wpos++] = nb;
                        }
                    }
                }
                info.pImageMemoryBarriers = expanded;
                info.imageMemoryBarrierCount = total;
                {
                   static unsigned split_bar_log;
                   if (split_bar_log++ < 40)
                      WLOGM("[BCN-SPLIT] barrier2 expanded +%u barriers (total %u)", extra, total);
                }
            }
        }
    }
    CHECKV(CmdPipelineBarrier2(commandBuffer, &info));
    free_temp_objects(&temp);
}