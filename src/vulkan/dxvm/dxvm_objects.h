#pragma once


#include "util/simple_mtx.h"
#include "vulkan/runtime/vk_instance.h"
#include "vulkan/runtime/vk_physical_device.h"
#include "vulkan/runtime/vk_device.h"
#include "vulkan/runtime/vk_queue.h"
#include "vulkan/runtime/vk_command_buffer.h"
#include "vulkan/runtime/vk_command_pool.h"
#include "vulkan/runtime/vk_buffer.h"
#include "vulkan/runtime/vk_descriptor_set_layout.h"
#include "vulkan/runtime/vk_device_memory.h"
#include "vulkan/runtime/vk_pipeline_cache.h"
#include "vulkan/runtime/vk_query_pool.h"
#include "vulkan/runtime/vk_shader_module.h"
#include "vulkan/runtime/vk_image.h"
#include "vulkan/runtime/vk_log.h"
#include "vulkan/runtime/vk_render_pass.h"
#include "vulkan/runtime/vk_framebuffer.h"
#include "vulkan/util/vk_dispatch_table.h"
#include "vulkan/wsi/wsi_common.h"

#include "dxvm_trampolines.h"
#include "dxvm_debug.h"

#ifdef __cplusplus
extern "C" {
#endif

struct dxvm_instance {
   struct vk_instance vk;

   VkInstance dispatch_handle;
   struct vk_instance_dispatch_table dispatch_table;
   struct vk_debug_utils_messenger* internal_debug_messenger;
   /* DXVM_WSI_AHB=1 skips the capability probe and requires native AHB WSI. */
   bool force_ahb;
   /* DXVM_WSI_DMABUF=1 requires the standard Mesa DRM WSI dma-buf path. */
   bool force_dmabuf;
};

VK_DEFINE_HANDLE_CASTS(dxvm_instance, vk.base, VkInstance,
                       VK_OBJECT_TYPE_INSTANCE)

enum dxvm_driver {
   DXVM_DRIVER_MALI,
   DXVM_DRIVER_PANVK,
   DXVM_DRIVER_OTHER,
};

struct dxvm_physical_device {
   struct vk_physical_device vk;

   enum dxvm_driver driver;
   int dma_heap_fd;
   VkPhysicalDevice dispatch_handle;
   VkPhysicalDeviceProperties2 properties2;
   VkPhysicalDeviceDriverProperties driver_properties;
   VkPhysicalDeviceMemoryProperties memory_properties;
   VkFormatProperties bc1_format_properties;
   VkFormatProperties bc4_format_properties;
   bool needs_bc1_emulation;
   bool needs_bc4_emulation;
   struct wsi_device wsi_device;
   struct dxvm_instance *instance;
   struct vk_features base_supported_features;
   struct vk_device_extension_table base_supported_extensions;
   struct vk_physical_device_dispatch_table dispatch_table;
};

VK_DEFINE_HANDLE_CASTS(dxvm_physical_device, vk.base, VkPhysicalDevice,
                       VK_OBJECT_TYPE_PHYSICAL_DEVICE)

#define COMMON_FIELDS(T) \
   struct dxvm_device *device; \
   T dispatch_handle; \
   simple_mtx_t resource_mutex; \
   struct list_head staging_resources; \
   uint32_t obj_id

struct dxvm_queue {
   struct vk_queue vk;
   COMMON_FIELDS(VkQueue);

   bool is_gfx; // TODO
};

VK_DEFINE_HANDLE_CASTS(dxvm_queue, vk.base, VkQueue,
                       VK_OBJECT_TYPE_QUEUE)

/* Native sync objects (phase 1, docs/architecture-native-driver.md).
 * VkSemaphore/VkFence are Mesa objects owned by DXVM; the helpers map an
 * app handle to the downstream handle of its permanent sync, or to
 * VK_NULL_HANDLE when the active sync is a WSI temporary (already
 * signaled). */
struct vk_sync_type;
extern const struct vk_sync_type *const dxvm_supported_sync_types[];
VkSemaphore dxvm_semaphore_downstream(VkSemaphore semaphore);
bool dxvm_semaphore_is_temporary(VkSemaphore semaphore);
VkFence dxvm_fence_downstream(VkFence fence);

// A struct to hold the state required by our interceptor
typedef struct InterceptorState {
   VkDevice device;
   VkPipeline pipeline;
   VkPipelineLayout pipelineLayout;
   VkDescriptorSetLayout descriptorSetLayout;
   VkBuffer constantsBuffer;
   VkDeviceMemory constantsBufferMemory;
} InterceptorState;

/* VK_EXT_robustness2 nullDescriptor emulation for descriptor update
 * templates.  Mali rejects (and in practice hangs on) VK_NULL_HANDLE
 * descriptor handles, so the template payload is copied and nulls are
 * replaced with the dummy resources before the downstream call.  The
 * entry layout has to be remembered when the template is created because
 * pData is opaque at update time. */
#define DXVM_MAX_UPDATE_TEMPLATES 128
#define DXVM_MAX_TEMPLATE_ENTRIES 32

struct dxvm_template_entry {
   uint32_t binding;
   uint32_t array_element;
   uint32_t offset;
   uint32_t count;
   VkDescriptorType type;
};

struct dxvm_template_info {
   VkDescriptorUpdateTemplate handle;
   uint32_t entry_count;
   struct dxvm_template_entry entries[DXVM_MAX_TEMPLATE_ENTRIES];
};

/* vkCmdPushDescriptorSetWithTemplate names a pipeline layout plus a set
 * index, while the descriptor-set emulation needs that set's descriptor
 * set layout.  Remember the layouts of every pipeline layout the app
 * creates so the template push can be emulated. */
#define DXVM_MAX_PIPELINE_LAYOUTS 256
#define DXVM_MAX_PIPELINE_LAYOUT_SETS 16

struct dxvm_pipeline_layout_info {
   VkPipelineLayout handle;
   uint32_t set_count;
   VkDescriptorSetLayout sets[DXVM_MAX_PIPELINE_LAYOUT_SETS];
};

struct dxvm_device {
    struct vk_device vk;

    VkDevice dispatch_handle;
    simple_mtx_t resource_mutex;
    /* Fase 5: dedicated lock for the Fase 2-4 tracking registries only.
     * Held solely around the hash operation itself, never across
     * downstream calls, so a thread stalled inside the driver on the
     * legacy fault-looping allocate path cannot block registry inserts
     * from other threads (observed as the GL courtyard stall). */
    simple_mtx_t registry_mutex;
    struct list_head command_buffer_list;
    struct list_head device_memory_list;

    struct hash_table_u64* image_map;
    struct hash_table_u64* buffer_map;
    struct hash_table_u64* command_pool_map;
    struct hash_table_u64* descriptor_pool_map;
    struct hash_table_u64* descriptor_set_layout_map;
    struct hash_table_u64* descriptor_set_map;
    struct hash_table_u64* shader_module_map;
    struct hash_table_u64* pipeline_cache_map;
    struct hash_table_u64* pipeline_map;
    struct hash_table_u64* query_pool_map;
    struct hash_table_u64* event_map;

    struct dxvm_physical_device *physical;
    struct vk_device_dispatch_table dispatch_table;

    uint32_t queueCount;
    struct dxvm_queue **queues;
    struct dxvm_queue *graphics_queue;
    uint32_t graphics_queue_idx;

    VkCommandPool computePool;

    // BCn decoding
    InterceptorState s3tc;
    InterceptorState bc6;
    InterceptorState bc7;

    // depth-stencil resolution reduction
    enum DepthFormatOverrideMode depth_override_mode;
    bool supports_d16_unorm_s8_uint;
    bool supports_d16_unorm;

    // VK_EXT_robustness2 nullDescriptor emulation. Created lazily.
    bool null_descriptors_ready;
    VkBuffer null_buffer;
    VkDeviceMemory null_buffer_memory;
    VkImage null_image;
    VkDeviceMemory null_image_memory;
    VkImageView null_image_view;
    VkSampler null_sampler;

    /* Descriptor update templates created through DXVM (see the struct
     * comment above).  Only the entry layout is stored; the handle stays
     * the downstream object. */
    struct dxvm_template_info update_templates[DXVM_MAX_UPDATE_TEMPLATES];
    uint32_t update_template_count;
    struct dxvm_pipeline_layout_info pipeline_layouts[DXVM_MAX_PIPELINE_LAYOUTS];
    uint32_t pipeline_layout_count;

    /* Deferred destruction for staging resources (see dxvm_objects.c). */
    struct list_head staging_graveyard;
    uint32_t staging_graveyard_count;
    bool staging_graveyard_ready;

    /* Descriptor pools backing emulated push descriptors. Sets in them
     * may be referenced by pending work, so pools are only destroyed
     * from dxvm_drain_push_pools after the queues go idle. */
    struct list_head push_desc_pools;
    uint32_t push_desc_pool_count;
    bool push_desc_pools_ready;
    struct list_head push_layouts;
    bool push_layouts_ready;
    bool queues_alive;
    VkDescriptorSetLayout push_empty_layout;
};

VK_DEFINE_HANDLE_CASTS(dxvm_device, vk.base, VkDevice,
                       VK_OBJECT_TYPE_DEVICE)

struct dxvm_queue *
dxvm_device_find_queue(struct dxvm_device *device,
                       uint32_t queue_family_index,
                       uint32_t queue_index);

struct dxvm_command_buffer {
   struct vk_command_buffer vk;

   struct list_head link;
   COMMON_FIELDS(VkCommandBuffer);

   VkCommandPool pool;

   /* Bind point of the most recently bound pipeline.  Push descriptor
    * commands do not carry it, but the descriptor-set emulation that
    * replaces Mali's missing push support needs it. */
   VkPipelineBindPoint last_bind_point;

   // VkCommandBuffer bcnBuffer;
   // VkFence bcnBufferFinished;
   // VkSemaphore bcnBufferFinishedSemaphore;
   uint32_t bcnCommands;
};

VK_DEFINE_HANDLE_CASTS(dxvm_command_buffer, vk.base, VkCommandBuffer,
                       VK_OBJECT_TYPE_COMMAND_BUFFER)

struct dxvm_device_memory {
   /* Fase 4 slice 2: Mesa base initialized from the original allocate
    * info (by-value copy; see dxvm_device_memory_create). */
   struct vk_device_memory vk;

   struct AHardwareBuffer *ahardware_buffer;
   struct dxvm_device *device;
   struct list_head link;
   int dmabuf_fd;
   void *map_address;
   size_t map_size;
   size_t alloc_size;
   VkDeviceMemory dispatch_handle;
   const VkAllocationCallbacks *alloc;
};

struct dxvm_device_memory *
dxvm_device_memory_from_handle(struct dxvm_device *device,
                               VkDeviceMemory handle);

VkResult enumerate_physical_device(struct vk_instance *_instance);
void destroy_physical_device(struct vk_physical_device *pdevice);

void
dxvm_setup_device_features(struct dxvm_physical_device *physical_device);

uint32_t
dxvm_select_device_memory_type(struct dxvm_device *device,
                                  VkMemoryPropertyFlags flags,
                                  uint32_t allowed_type_bits);

VkResult
dxvm_device_memory_create(struct dxvm_device *device,
                             const VkAllocationCallbacks *alloc,
                             struct dxvm_device_memory **out_mem);

void
dxvm_device_memory_destroy(struct dxvm_device_memory *mem);

VkResult dxvm_command_buffer_create(struct dxvm_device *device,
                              VkCommandPool pool,
                              VkCommandBuffer dispatch_handle,
                              VkCommandBuffer *pCommandBuffers);

void dxvm_command_buffer_destroy(struct dxvm_device *device,
                               struct dxvm_command_buffer *wcb);

typedef struct dxvm_staging_resources {
    struct list_head link_in_parent;
    VkObjectType type;
    bool use_vk_object;
    void* handle;
    // If set, this object must be destroyed before the parent
    // AKA this is set in the parent's staging_resources
    // Can be more (e.g. a VkImage) or less (e.g. a VkCommandBuffer) specific
    void* parent;
    // If set, this object can be destroyed
    // when the fence is ready or is no longer available
    VkFence ready;
} dxvm_staging_resources;

#define TRACK_STAGING(device, type, handle, parent) add_staging_resource_to(device, &parent->staging_resources, VK_OBJECT_TYPE_##type, handle, parent)

void add_staging_resource_to(
    struct dxvm_device *device,
    struct list_head *staging_resources,
    VkObjectType type,
    void* handle,
    void* parent);

void dxvm_drain_staging_graveyard(struct dxvm_device *device);
struct list_head *dxvm_push_pool_list(struct dxvm_device *device);
void dxvm_drain_push_pools(struct dxvm_device *device);

void free_staging_resources_if_ready(
    struct dxvm_device *device,
    void* handle,
    struct list_head* list,
    bool cleanup_everything);


static void free_staging_resources_final(struct dxvm_device *device, 
                                         void* handle, 
                                         struct list_head* list) {
    return free_staging_resources_if_ready(device, handle, list, true);
}

#define MAKE_PROTOTYPES(wtype, vtype) \
struct wtype * get_##wtype(struct dxvm_device *device, vtype handle); \
struct wtype *wtype##_create(struct dxvm_device *device, const vtype##CreateInfo *pCreateInfo, vtype dispatch_handle); \
void wtype##_destroy(struct dxvm_device *device, struct wtype *obj)

struct dxvm_image {
   struct vk_image vk;

   COMMON_FIELDS(VkImage);

   bool is_bcn_emulated;
   bool is_bcn_astc;
   VkImage layer_images[16];
   VkDeviceMemory layer_memories[16];
   uint32_t layer_image_count;
   bool is_depth_stencil_reduced;
   VkFormat original_format;
   VkFormat format;
};

MAKE_PROTOTYPES(dxvm_image, VkImage);

struct dxvm_push_layout {
    struct list_head link;
    VkDescriptorSetLayout set_layout;
    uint32_t set_index;
    VkPipelineLayout pipeline_layout;
};

struct dxvm_buffer_descriptor_pool {
    struct list_head link;
    VkDescriptorPool pool;
};

typedef struct dxvm_buffer {
   struct vk_buffer vk;

   COMMON_FIELDS(VkBuffer);

   struct list_head temp_descriptor_pools;
   VkDeviceMemory memory; // Pointer to the memory allocated by vkAllocateMemory
   VkDeviceSize memoryOffset; // Size of the memory allocated by vkAllocateMemory
} dxvm_buffer;

MAKE_PROTOTYPES(dxvm_buffer, VkBuffer);

struct dxvm_command_pool {
   struct vk_command_pool vk;

   COMMON_FIELDS(VkCommandPool);

   uint32_t queue_idx;
};

MAKE_PROTOTYPES(dxvm_command_pool, VkCommandPool);

/* Fase 2 slice 1: descriptor pools tracked as DXVM objects keyed by the
 * downstream handle (app-visible handles unchanged). The Mesa runtime has
 * no generic vk_descriptor_pool base to init, so this is a tracking object
 * with a downstream backing handle until the pool model formalizes. */
struct dxvm_descriptor_pool {
   COMMON_FIELDS(VkDescriptorPool);

   uint32_t flags;
   /* Fase 2 slice 3: membership in the device push-pool retire list.
    * Emulated push pools are these same tracked objects, linked here
    * until dxvm_free_push_pools drains them after the queues go idle. */
   struct list_head retire_link;
   bool in_push_list;
};

MAKE_PROTOTYPES(dxvm_descriptor_pool, VkDescriptorPool);

/* Fase 2 slice 2: descriptor set layouts as Mesa objects keyed by the
 * downstream handle (app-visible handles unchanged). The embedded Mesa
 * base is initialized by the runtime zalloc helper; bindings/flags stay
 * owned by the downstream layout for now. */
struct dxvm_descriptor_set_layout {
   struct vk_descriptor_set_layout vk;

   COMMON_FIELDS(VkDescriptorSetLayout);
};

MAKE_PROTOTYPES(dxvm_descriptor_set_layout, VkDescriptorSetLayout);

/* Fase 2 slice 4: descriptor sets tracked as DXVM objects keyed by the
 * downstream handle (app-visible handles unchanged). The Mesa runtime has
 * no generic vk_descriptor_set base to init (sets are downstream
 * allocations), so this is a tracking object holding the downstream set
 * and its pool/layout for the native update/bind paths. */
struct dxvm_descriptor_set {
   COMMON_FIELDS(VkDescriptorSet);

   VkDescriptorPool pool;
   VkDescriptorSetLayout layout;
};

/* Manual prototypes: MAKE_PROTOTYPES would reference a nonexistent
 * VkDescriptorSetCreateInfo (sets have no create-info struct). */
struct dxvm_descriptor_set *get_dxvm_descriptor_set(struct dxvm_device *device, VkDescriptorSet handle);
struct dxvm_descriptor_set *dxvm_descriptor_set_create(struct dxvm_device *device,
                                                       VkDescriptorPool pool,
                                                       VkDescriptorSetLayout layout,
                                                       VkDescriptorSet dispatch_handle);
void dxvm_descriptor_set_destroy(struct dxvm_device *device, struct dxvm_descriptor_set *obj);

/* Fase 3 slice 1: shader modules as Mesa objects keyed by the downstream
 * handle (app-visible handles unchanged). The embedded base is
 * initialized from the original create info; SPIR-V lowering stays in
 * DXVM_CreateShaderModule and only affects what is sent downstream. */
struct dxvm_shader_module {
   struct vk_shader_module vk;

   COMMON_FIELDS(VkShaderModule);
};

struct dxvm_shader_module *get_dxvm_shader_module(struct dxvm_device *device, VkShaderModule handle);
struct dxvm_shader_module *dxvm_shader_module_create(struct dxvm_device *device,
                                                     const VkShaderModuleCreateInfo *pCreateInfo,
                                                     VkShaderModule dispatch_handle);
void dxvm_shader_module_destroy(struct dxvm_device *device, struct dxvm_shader_module *obj);

/* Fase 3 slice 3: pipeline caches as Mesa objects keyed by the downstream
 * handle (app-visible handles unchanged). The embedded runtime cache is
 * identity/lifetime bookkeeping only; the downstream cache remains the
 * real pipeline cache and is what pipeline creation forwards to. */
struct dxvm_pipeline_cache {
   struct vk_pipeline_cache vk;

   COMMON_FIELDS(VkPipelineCache);
};

struct dxvm_pipeline_cache *get_dxvm_pipeline_cache(struct dxvm_device *device, VkPipelineCache handle);
struct dxvm_pipeline_cache *dxvm_pipeline_cache_create(struct dxvm_device *device,
                                                       const VkPipelineCacheCreateInfo *pCreateInfo,
                                                       VkPipelineCache dispatch_handle);
void dxvm_pipeline_cache_destroy(struct dxvm_device *device, struct dxvm_pipeline_cache *obj);

/* Fase 3 slice 4: pipelines tracked as DXVM objects keyed by the
 * downstream handle (app-visible handles unchanged). The runtime
 * vk_pipeline base binds driver ops at init, so — like descriptor sets
 * in fase 2 — this is a tracking object holding bind point and origin
 * cache; adjustments/guards live in the native create path. */
struct dxvm_pipeline {
   COMMON_FIELDS(VkPipeline);

   VkPipelineBindPoint bind_point;
   VkPipelineCache cache;
};

struct dxvm_pipeline *get_dxvm_pipeline(struct dxvm_device *device, VkPipeline handle);
struct dxvm_pipeline *dxvm_pipeline_create(struct dxvm_device *device,
                                           VkPipelineBindPoint bind_point,
                                           VkPipelineCache cache,
                                           VkPipeline dispatch_handle);
void dxvm_pipeline_destroy(struct dxvm_device *device, struct dxvm_pipeline *obj);

/* Fase 4 slice 1: query pools as Mesa objects (runtime base init/finish)
 * and events as tracking objects (no generic runtime vk_event base;
 * events stay downstream-backed), both keyed by downstream handle. */
struct dxvm_query_pool {
   struct vk_query_pool vk;

   COMMON_FIELDS(VkQueryPool);
};

struct dxvm_query_pool *get_dxvm_query_pool(struct dxvm_device *device, VkQueryPool handle);
struct dxvm_query_pool *dxvm_query_pool_create(struct dxvm_device *device,
                                               const VkQueryPoolCreateInfo *pCreateInfo,
                                               VkQueryPool dispatch_handle);
void dxvm_query_pool_destroy(struct dxvm_device *device, struct dxvm_query_pool *obj);

struct dxvm_event {
   COMMON_FIELDS(VkEvent);

   VkEventCreateFlags flags;
};

struct dxvm_event *get_dxvm_event(struct dxvm_device *device, VkEvent handle);
struct dxvm_event *dxvm_event_create(struct dxvm_device *device,
                                      const VkEventCreateInfo *pCreateInfo,
                                      VkEvent dispatch_handle);
void dxvm_event_destroy(struct dxvm_device *device, struct dxvm_event *obj);

#ifdef __cplusplus
}
#endif
