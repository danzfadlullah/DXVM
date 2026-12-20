#include "dxvm_objects.h"
#include "dxvm_private.h"
#include "dxvm_log.h"

// Hashtable tagged wrapper objects:
// VkImage -> dxvm_image
// VkBuffer -> dxvm_buffer
// VkCommandPool -> dxvm_command_pool
// VkDescriptorPool -> dxvm_descriptor_pool (tracking, fase 2 slice 1)
// VkDescriptorSetLayout -> dxvm_descriptor_set_layout (Mesa base, fase 2 slice 2)
// VkDescriptorSet -> dxvm_descriptor_set (tracking, fase 2 slice 4)
// VkShaderModule -> dxvm_shader_module (Mesa base, fase 3 slice 1)
// VkPipelineCache -> dxvm_pipeline_cache (Mesa base, fase 3 slice 3)
// VkPipeline -> dxvm_pipeline (tracking, fase 3 slice 4)
// VkQueryPool -> dxvm_query_pool (Mesa base, fase 4 slice 1)
// VkEvent -> dxvm_event (tracking, fase 4 slice 1)

#define MAKE_GET_FUNCTION(wtype, vtype, map, mtx) \
struct wtype * get_##wtype(struct dxvm_device *device, vtype handle) { \
   struct wtype *obj = NULL; \
   simple_mtx_lock(&device->mtx); \
   obj = _mesa_hash_table_u64_search(device->map, (uint64_t) handle); \
   simple_mtx_unlock(&device->mtx); \
   return obj; \
}

#define MAKE_CREATE_FUNCTION(wtype, vtype, map, vk_type, init, mtx) \
struct wtype *wtype##_create(struct dxvm_device *device, const vtype##CreateInfo *pCreateInfo, vtype dispatch_handle) {\
   struct wtype *obj = vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct wtype), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT); \
   if (!obj) \
      return NULL; \
   init; \
   obj->device = device; \
   obj->dispatch_handle = dispatch_handle; \
   list_inithead(&obj->staging_resources); \
   simple_mtx_init(&obj->resource_mutex, mtx_plain); \
   simple_mtx_lock(&device->mtx); \
   static uint32_t obj_id = 0; \
   obj->obj_id = obj_id++; \
   _mesa_hash_table_u64_insert(device->map, (uint64_t) dispatch_handle, obj); \
   simple_mtx_unlock(&device->mtx); \
   return obj; \
}

#define MAKE_DESTROY_FUNCTION(wtype, map, destroy, mtx) \
void wtype##_destroy(struct dxvm_device *device, struct wtype *obj) { \
   free_staging_resources_final(device, obj, &obj->staging_resources); \
   simple_mtx_destroy(&obj->resource_mutex); \
   simple_mtx_lock(&device->mtx); \
   _mesa_hash_table_u64_remove(device->map, (uint64_t) obj->dispatch_handle); \
   simple_mtx_unlock(&device->mtx); \
   destroy; \
}

MAKE_GET_FUNCTION(dxvm_image, VkImage, image_map, resource_mutex);

MAKE_CREATE_FUNCTION(dxvm_image, VkImage, image_map,
                     VK_OBJECT_TYPE_IMAGE,
                     vk_image_init(&device->vk, &obj->vk, pCreateInfo), resource_mutex);

MAKE_DESTROY_FUNCTION(dxvm_image, image_map, {
    /* Fase 4 slice 3: finish the Mesa base before freeing (was leaking
     * base-owned state on every image destroy). */
    vk_image_finish(&obj->vk);
    vk_image_destroy(&device->vk, NULL, &obj->vk);
}, resource_mutex);

MAKE_GET_FUNCTION(dxvm_buffer, VkBuffer, buffer_map, resource_mutex);

MAKE_CREATE_FUNCTION(dxvm_buffer, VkBuffer, buffer_map,
                     VK_OBJECT_TYPE_BUFFER,
                     vk_buffer_init(&device->vk, &obj->vk, pCreateInfo), resource_mutex);

MAKE_DESTROY_FUNCTION(dxvm_buffer, buffer_map, {
   /* Fase 4 slice 3: finish the Mesa base before freeing. */
   vk_buffer_finish(&obj->vk);
   vk_buffer_destroy(&device->vk, NULL, &obj->vk);
}, resource_mutex);

MAKE_GET_FUNCTION(dxvm_command_pool, VkCommandPool, command_pool_map, resource_mutex)

MAKE_CREATE_FUNCTION(dxvm_command_pool, VkCommandPool, command_pool_map,
                     VK_OBJECT_TYPE_COMMAND_POOL,
                     {
                        if (vk_command_pool_init(&device->vk, &obj->vk, pCreateInfo, NULL) != VK_SUCCESS) {
                            WLOGE("vk_command_pool_init failed");
                        }
                     }, resource_mutex);

MAKE_DESTROY_FUNCTION(dxvm_command_pool, command_pool_map, {
    vk_command_pool_finish(&obj->vk);
    vk_free2(&obj->vk.alloc, NULL, obj);
}, resource_mutex);

/* Fase 2 slice 1: no Mesa base init exists for descriptor pools in the
 * runtime, so the create init is intentionally empty; the object only
 * tracks the downstream handle (and create flags) for now. */
MAKE_GET_FUNCTION(dxvm_descriptor_pool, VkDescriptorPool, descriptor_pool_map, registry_mutex);

MAKE_CREATE_FUNCTION(dxvm_descriptor_pool, VkDescriptorPool, descriptor_pool_map,
                     VK_OBJECT_TYPE_DESCRIPTOR_POOL,
                     {}, registry_mutex);

MAKE_DESTROY_FUNCTION(dxvm_descriptor_pool, descriptor_pool_map, {
    vk_free2(&device->vk.alloc, NULL, obj);
}, registry_mutex);

MAKE_GET_FUNCTION(dxvm_descriptor_set_layout, VkDescriptorSetLayout, descriptor_set_layout_map, registry_mutex);

/* The runtime zalloc helper initializes the vk_descriptor_set_layout base
 * in place (it allocates the temporary multialloc itself), so the registry
 * create macro cannot use it as a plain init statement: allocate through
 * the helper and copy the base into the tracking object instead. */
struct dxvm_descriptor_set_layout *
dxvm_descriptor_set_layout_create(struct dxvm_device *device,
                                  const VkDescriptorSetLayoutCreateInfo *pCreateInfo,
                                  VkDescriptorSetLayout dispatch_handle)
{
   struct dxvm_descriptor_set_layout *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_descriptor_set_layout), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   struct vk_descriptor_set_layout *base =
      vk_descriptor_set_layout_zalloc(&device->vk, sizeof(struct vk_descriptor_set_layout), pCreateInfo);
   if (!base) {
      vk_free2(&device->vk.alloc, NULL, obj);
      return NULL;
   }
   /* Copy the initialized base by value. The temp allocation is freed
    * here because vk_descriptor_set_layout_destroy() frees the layout
    * pointer itself (vk_object_free) and must never be called on this
    * copy; destroy below only frees the tracking object. */
   obj->vk = *base;
   vk_free2(&device->vk.alloc, NULL, base);
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->descriptor_set_layout_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_descriptor_set_layout_destroy(struct dxvm_device *device, struct dxvm_descriptor_set_layout *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->descriptor_set_layout_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   /* Do NOT call vk_descriptor_set_layout_destroy() here: it frees the
    * layout pointer via vk_object_free(), and obj->vk is a by-value copy
    * inside this allocation, not the zalloc result. Freeing only this
    * tracking object is correct; the temp base was freed at create. */
   vk_free2(&device->vk.alloc, NULL, obj);
}

/* Fase 2 slice 4: descriptor-set tracking create/destroy. The create
 * signature differs from the registry macro (no VkDescriptorSetCreateInfo
 * exists), so these are written out, following the same locking and
 * hash-insert pattern as the macro-generated functions. */
MAKE_GET_FUNCTION(dxvm_descriptor_set, VkDescriptorSet, descriptor_set_map, registry_mutex);

struct dxvm_descriptor_set *
dxvm_descriptor_set_create(struct dxvm_device *device,
                           VkDescriptorPool pool,
                           VkDescriptorSetLayout layout,
                           VkDescriptorSet dispatch_handle)
{
   struct dxvm_descriptor_set *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_descriptor_set), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   obj->pool = pool;
   obj->layout = layout;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->descriptor_set_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_descriptor_set_destroy(struct dxvm_device *device, struct dxvm_descriptor_set *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   /* The downstream handle is recycled by the app's pools; drop the
    * bind-flush entries so a later allocation of the same handle cannot
    * be re-issued the previous set's uniform-buffer descriptors. */
   dxvm_ubo_desc_forget_set(obj->dispatch_handle);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->descriptor_set_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   vk_free2(&device->vk.alloc, NULL, obj);
}

MAKE_GET_FUNCTION(dxvm_shader_module, VkShaderModule, shader_module_map, registry_mutex);

/* Fase 3 slice 1: vk_shader_module_init copies the SPIR-V into
 * module->data[], so the allocation must have room for the code past the
 * struct — same shape as vk_common_CreateShaderModule. */
struct dxvm_shader_module *
dxvm_shader_module_create(struct dxvm_device *device,
                          const VkShaderModuleCreateInfo *pCreateInfo,
                          VkShaderModule dispatch_handle)
{
   struct dxvm_shader_module *obj =
      vk_zalloc2(&device->vk.alloc, NULL,
                 sizeof(struct dxvm_shader_module) + pCreateInfo->codeSize,
                 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   vk_shader_module_init(&device->vk, &obj->vk, pCreateInfo);
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->shader_module_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_shader_module_destroy(struct dxvm_device *device, struct dxvm_shader_module *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->shader_module_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   vk_free2(&device->vk.alloc, NULL, obj);
}

MAKE_GET_FUNCTION(dxvm_pipeline_cache, VkPipelineCache, pipeline_cache_map, registry_mutex);

/* Fase 3 slice 3: the runtime helper allocates and initializes the base
 * in place (vk_pipeline_cache_create_from_info), so the tracking object
 * is allocated with the helper, mirroring vk_common_CreatePipelineCache
 * but embedding the result as the tracking object's first member. */
struct dxvm_pipeline_cache *
dxvm_pipeline_cache_create(struct dxvm_device *device,
                           const VkPipelineCacheCreateInfo *pCreateInfo,
                           VkPipelineCache dispatch_handle)
{
   /* The tracking base must NOT parse the application's initial data:
    * that blob belongs to the downstream driver's cache format, and
    * feeding it to the runtime deserializer aborts in
    * vk_raw_data_cache_object_deserialize (GL/Zink startup crash).
    * Create the base from an empty create-info; the real cache (with
    * its initial data) is the downstream one. */
   VkPipelineCacheCreateInfo empty_ci = {
      .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
      .pNext = NULL,
      .flags = pCreateInfo ? pCreateInfo->flags : 0,
      .initialDataSize = 0,
      .pInitialData = NULL,
   };
   struct vk_pipeline_cache_create_info info = {
      .pCreateInfo = &empty_ci,
      .force_enable = false,
      .weak_ref = false,
      .skip_disk_cache = true,
   };
   struct vk_pipeline_cache *base =
      vk_pipeline_cache_create(&device->vk, &info, NULL);
   if (!base)
      return NULL;
   struct dxvm_pipeline_cache *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_pipeline_cache), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj) {
      vk_pipeline_cache_destroy(base, NULL);
      return NULL;
   }
   obj->vk = *base;
   vk_free2(&device->vk.alloc, NULL, base);
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->pipeline_cache_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_pipeline_cache_destroy(struct dxvm_device *device, struct dxvm_pipeline_cache *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->pipeline_cache_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   /* The embedded base is a by-value copy; destroying it via the runtime
    * helper would free the wrong pointer (see set-layout slice 2). The
    * runtime cache created here holds no DXVM-side objects; freeing the
    * tracking object is sufficient. */
   vk_free2(&device->vk.alloc, NULL, obj);
}

MAKE_GET_FUNCTION(dxvm_pipeline, VkPipeline, pipeline_map, registry_mutex);

struct dxvm_pipeline *
dxvm_pipeline_create(struct dxvm_device *device,
                     VkPipelineBindPoint bind_point,
                     VkPipelineCache cache,
                     VkPipeline dispatch_handle)
{
   struct dxvm_pipeline *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_pipeline), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   obj->bind_point = bind_point;
   obj->cache = cache;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->pipeline_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_pipeline_destroy(struct dxvm_device *device, struct dxvm_pipeline *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->pipeline_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   vk_free2(&device->vk.alloc, NULL, obj);
}

MAKE_GET_FUNCTION(dxvm_query_pool, VkQueryPool, query_pool_map, registry_mutex);

struct dxvm_query_pool *
dxvm_query_pool_create(struct dxvm_device *device,
                       const VkQueryPoolCreateInfo *pCreateInfo,
                       VkQueryPool dispatch_handle)
{
   struct dxvm_query_pool *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_query_pool), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   vk_query_pool_init(&device->vk, &obj->vk, pCreateInfo);
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->query_pool_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_query_pool_destroy(struct dxvm_device *device, struct dxvm_query_pool *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->query_pool_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   vk_query_pool_finish(&obj->vk);
   vk_free2(&device->vk.alloc, NULL, obj);
}

MAKE_GET_FUNCTION(dxvm_event, VkEvent, event_map, registry_mutex);

struct dxvm_event *
dxvm_event_create(struct dxvm_device *device,
                  const VkEventCreateInfo *pCreateInfo,
                  VkEvent dispatch_handle)
{
   struct dxvm_event *obj =
      vk_zalloc2(&device->vk.alloc, NULL, sizeof(struct dxvm_event), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   if (!obj)
      return NULL;
   obj->device = device;
   obj->dispatch_handle = dispatch_handle;
   obj->flags = pCreateInfo ? pCreateInfo->flags : 0;
   list_inithead(&obj->staging_resources);
   simple_mtx_init(&obj->resource_mutex, mtx_plain);
   simple_mtx_lock(&device->registry_mutex);
   static uint32_t obj_id = 0;
   obj->obj_id = obj_id++;
   _mesa_hash_table_u64_insert(device->event_map, (uint64_t) dispatch_handle, obj);
   simple_mtx_unlock(&device->registry_mutex);
   return obj;
}

void
dxvm_event_destroy(struct dxvm_device *device, struct dxvm_event *obj)
{
   free_staging_resources_final(device, obj, &obj->staging_resources);
   simple_mtx_destroy(&obj->resource_mutex);
   simple_mtx_lock(&device->registry_mutex);
   _mesa_hash_table_u64_remove(device->event_map, (uint64_t) obj->dispatch_handle);
   simple_mtx_unlock(&device->registry_mutex);
   vk_free2(&device->vk.alloc, NULL, obj);
}

// Staging resource tracking and GC

void add_staging_resource_to(
   struct dxvm_device *device,
   struct list_head *staging_resources,
   VkObjectType type,
   void* handle,
   void* parent) {
   struct dxvm_staging_resources *obj =
         vk_alloc(&device->vk.alloc, sizeof(struct dxvm_staging_resources), 8, VK_SYSTEM_ALLOCATION_SCOPE_OBJECT);
   obj->type = type;
   obj->handle = handle;
   obj->parent = parent;
   list_addtail(&obj->link_in_parent, staging_resources);
}

static void
destroy_staging_entry(struct dxvm_device *device,
                      struct dxvm_staging_resources *resource)
{
   #define FREE_STAGING_RESOURCE_(t1, t2, free) \
   case VK_OBJECT_TYPE_##t1: \
      CHECKV(free((VkDevice) device, (Vk##t2) resource->handle, NULL)); \
      break;
   #define FREE_STAGING_RESOURCE(t1, t2) FREE_STAGING_RESOURCE_(t1, t2, Destroy##t2)

   switch (resource->type) {
   FREE_STAGING_RESOURCE(IMAGE_VIEW, ImageView)
   FREE_STAGING_RESOURCE(BUFFER, Buffer)
   case VK_OBJECT_TYPE_DEVICE_MEMORY: {
      /* Staging memories are wrapper-tracked allocations. Destroy via
       * the tracked object so the entry leaves device_memory_list
       * exactly once; calling FreeMemory on the raw handle after the
       * tracked object is gone double-frees in the driver. */
      struct dxvm_device_memory *mem =
         dxvm_device_memory_from_handle(device, (VkDeviceMemory) resource->handle);
      if (mem)
         dxvm_device_memory_destroy(mem);
      break;
   }
   default:
      WLOGE("Staging resource of type %d is not handled");
      break;
   }

   #undef FREE_STAGING_RESOURCE
   #undef FREE_STAGING_RESOURCE_

   resource->handle = VK_NULL_HANDLE;
   resource->parent = NULL;
   vk_free(&device->vk.alloc, resource);
}

/* Staging buffers are read by the GPU from copies recorded at upload time.
 * Destroying them the moment the parent image dies races those copies
 * whenever the GPU lags behind the CPU: the freed memory is recycled for
 * the next staging allocation while a copy is still in flight, corrupting
 * textures intermittently under load (verified: leaking staging buffers
 * raised the DXVK 3.1.1 free-roam success rate to 3/5 sessions).
 * Retire entries into a bounded graveyard instead; when the cap is hit,
 * wait for the queue to drain (all pending copies finished) and destroy
 * everything.  vkQueueWaitIdle is the correctness anchor: it is the only
 * point where we know no copy can still reference graveyard memory. */
#define DXVM_STAGING_GRAVEYARD_MAX 2048

static struct list_head *
dxvm_staging_graveyard(struct dxvm_device *device)
{
   if (!device->staging_graveyard_ready) {
      list_inithead(&device->staging_graveyard);
      device->staging_graveyard_count = 0;
      device->staging_graveyard_ready = true;
   }
   return &device->staging_graveyard;
}

struct list_head *
dxvm_push_pool_list(struct dxvm_device *device)
{
   if (!device->push_desc_pools_ready) {
      list_inithead(&device->push_desc_pools);
      device->push_desc_pool_count = 0;
      device->push_desc_pools_ready = true;
   }
   return &device->push_desc_pools;
}

static void
dxvm_free_push_pools(struct dxvm_device *device, bool wait_idle)
{
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY free-push-pools entry wait=%d queues-alive=%d ready=%d poolready=%d",
         wait_idle, device->queues_alive, device->push_layouts_ready,
         device->push_desc_pools_ready);
   struct list_head *pools = dxvm_push_pool_list(device);
   bool has_layouts = device->push_layouts_ready &&
                      !list_is_empty(&device->push_layouts);
   if (list_is_empty(pools) && !has_layouts)
      return;
   /* Sets in these pools may be referenced by pending work on any
    * queue, not just graphics. Never destroy pools while a queue can
    * still be reading them. During device destruction the queues are
    * already gone (queues_alive is false) and the caller owns the
    * teardown ordering. */
   if (wait_idle && device->queues_alive) {
      list_for_each_entry(struct dxvm_queue, queue, &device->vk.queues, vk.link) {
         if (queue->dispatch_handle)
            CHECKV(QueueWaitIdle((VkQueue) queue));
      }
   }
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12POOL free start pools=%u has_layouts=%d wait=%d queues_alive=%d",
            device->push_desc_pool_count, has_layouts, wait_idle,
            device->queues_alive);
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12POOL destroying pools");
   while (!list_is_empty(pools)) {
      /* Fase 2 slice 3: retired push pools are the tracked DXVM pool
       * objects themselves (linked via retire_link), not separate
       * handle-only nodes. */
      struct dxvm_descriptor_pool *wpool =
         list_first_entry(pools, struct dxvm_descriptor_pool, retire_link);
      list_del(&wpool->retire_link);
      wpool->in_push_list = false;
      device->push_desc_pool_count--;
      VkDescriptorPool pool_handle = wpool->dispatch_handle;
      if (device->physical->driver == DXVM_DRIVER_PANVK) {
         WLOGD("Skipping explicit push-descriptor pool destroy on PanVK");
         dxvm_descriptor_pool_destroy(device, wpool);
      } else {
         /* Forget the tracking object first, then destroy downstream
          * through the own DXVM_DestroyDescriptorPool would recurse into
          * the same forget; call the downstream dispatch directly. */
         dxvm_descriptor_pool_destroy(device, wpool);
         device->dispatch_table.DestroyDescriptorPool(device->dispatch_handle, pool_handle, NULL);
      }
   }
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12POOL pools-done destroying layouts");
   if (device->push_layouts_ready) {
      while (!list_is_empty(&device->push_layouts)) {
         struct dxvm_push_layout *node =
            list_first_entry(&device->push_layouts, struct dxvm_push_layout, link);
         list_del(&node->link);
         CHECKV(DestroyPipelineLayout((VkDevice) device, node->pipeline_layout, NULL));
         vk_free(&device->vk.alloc, node);
      }
      if (device->push_empty_layout) {
         CHECKV(DestroyDescriptorSetLayout((VkDevice) device, device->push_empty_layout, NULL));
         device->push_empty_layout = VK_NULL_HANDLE;
      }
   }
}

void
dxvm_drain_push_pools(struct dxvm_device *device)
{
   dxvm_free_push_pools(device, true);
}

void
dxvm_drain_staging_graveyard(struct dxvm_device *device)
{
   struct list_head *grave = dxvm_staging_graveyard(device);
   if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY drain-staging start count=%u", device->staging_graveyard_count);
   while (!list_is_empty(grave)) {
      struct dxvm_staging_resources *resource =
         list_first_entry(grave, struct dxvm_staging_resources, link_in_parent);
      list_del(&resource->link_in_parent);
      device->staging_graveyard_count--;
      if (CHECK_FLAG("DXVM_DX12_DIAG")) WLOGE("DX12DESTROY staging entry type=%d handle=%p", (int) resource->type, resource->handle);
      destroy_staging_entry(device, resource);
   }
   dxvm_free_push_pools(device, true);
}

static void
dxvm_trim_staging_graveyard(struct dxvm_device *device)
{
   if (device->staging_graveyard_count <= DXVM_STAGING_GRAVEYARD_MAX)
      return;
   /* Staging copies may be recorded on any queue (graphics, compute,
    * copy); wait for all of them before destroying tracked resources. */
   uint64_t hitch_start = dxvm_hitch_begin(DXVM_HITCH_SUBMIT);
   for (uint32_t i = 0; i < device->queueCount; i++) {
      if (device->queues[i])
         CHECKV(QueueWaitIdle((VkQueue) device->queues[i]));
   }
   dxvm_hitch_end(DXVM_HITCH_SUBMIT, hitch_start, "staging_drain");
   dxvm_drain_staging_graveyard(device);
}

void free_staging_resources_if_ready(
    struct dxvm_device *device,
    void* handle,
    struct list_head* list,
    bool cleanup_everything) {
    int cleaned_up = 0;
    if (!list_is_empty(list)) {
        list_for_each_entry_safe(struct dxvm_staging_resources, resource, list, link_in_parent) {
            if (!resource->handle) {
                continue;
            }

            if (!cleanup_everything) {
                if (resource->ready == VK_NULL_HANDLE) {
                continue;
                }
                if (WDEVICE.GetFenceStatus((VkDevice) device, resource->ready) != VK_SUCCESS) {
                continue;
                }
                list_del(&resource->link_in_parent);
                destroy_staging_entry(device, resource);
                cleaned_up++;
                continue;
            }

            /* Final cleanup: retire to the graveyard instead of destroying
             * immediately (see DXVM_STAGING_GRAVEYARD_MAX). */
            list_del(&resource->link_in_parent);
            resource->parent = NULL;
            list_addtail(&resource->link_in_parent,
                         dxvm_staging_graveyard(device));
            device->staging_graveyard_count++;
            cleaned_up++;
        }
        if (cleanup_everything)
            dxvm_trim_staging_graveyard(device);
    }

    if (cleaned_up)
        WLOGD("Released %d staging resources for handle %p", cleaned_up, handle);
}

VkResult dxvm_command_buffer_create(struct dxvm_device *device,
                              VkCommandPool pool,
                              VkCommandBuffer dispatch_handle,
                              VkCommandBuffer *pCommandBuffers) {
   struct dxvm_command_buffer *wcb;
   wcb = vk_object_zalloc(&device->vk, &device->vk.alloc,
                          sizeof(struct dxvm_command_buffer),
                          VK_OBJECT_TYPE_COMMAND_BUFFER);
   if (!wcb)
      return vk_error(&device->vk, VK_ERROR_OUT_OF_HOST_MEMORY);

   wcb->device = device;
   wcb->pool = pool;
   wcb->dispatch_handle = dispatch_handle;
   list_inithead(&wcb->staging_resources);
   simple_mtx_init(&wcb->resource_mutex, mtx_plain);

   static uint32_t obj_id = 0;
   wcb->obj_id = obj_id++;
   list_add(&wcb->link, &device->command_buffer_list);

   *pCommandBuffers = dxvm_command_buffer_to_handle(wcb);

   return VK_SUCCESS;
}

void dxvm_command_buffer_destroy(struct dxvm_device *device,
                               struct dxvm_command_buffer *wcb) {
   free_staging_resources_final(device, wcb, &wcb->staging_resources);
   simple_mtx_destroy(&wcb->resource_mutex);
   list_del(&wcb->link);
   vk_object_free(&device->vk, &device->vk.alloc, wcb);
}
