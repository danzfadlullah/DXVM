/*
 * Copyright © 2025 DXVM contributors
 * SPDX-License-Identifier: MIT
 *
 * Native sync objects for DXVM (phase 1 of the native-Mesa-driver design,
 * see docs/architecture-native-driver.md).
 *
 * VkSemaphore and VkFence are real Mesa objects owned by DXVM.  The
 * permanent vk_sync of each object is backed by a downstream semaphore or
 * fence created on the wrapped device, so:
 *
 *  - Mesa WSI can attach its temporary sync to objects DXVM owns, which
 *    makes the acquire signal path work natively instead of relying on the
 *    manual vkSignalSemaphore workaround in the acquire wrapper;
 *  - submit conversion (DXVM_QueueSubmit / DXVM_QueueSubmit2) forwards the
 *    downstream handles, and drops waits on a semaphore whose active sync is
 *    a WSI temporary that stands for "already signaled" (the X11/AHB path
 *    uses the dummy sync fallback in wsi_signal_semaphore_for_image).
 */

#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_sync_timeout.h"
#include "dxvm_trampolines.h"
#include "vk_alloc.h"
#include "vk_common_entrypoints.h"
#include "vk_fence.h"
#include "vk_semaphore.h"
#include "vk_sync.h"
#include "vk_sync_dummy.h"
#include "vk_util.h"

/* The permanent (and, for WSI temporaries, the dummy) vk_sync lives at
 * offsetof(vk_semaphore/vk_fence, permanent); our sync types are larger and
 * carry the downstream handle right after the base struct. */
struct dxvm_sync {
   struct vk_sync base;
   struct dxvm_device *device;
   VkSemaphore semaphore; /* binary/timeline downstream object */
   VkFence fence;         /* fence downstream object */
   bool is_timeline;
};

static inline struct dxvm_sync *
dxvm_sync(struct vk_sync *sync)
{
   return (struct dxvm_sync *) sync;
}

/* ------------------------------------------------------------------ */
/* Sync type: timeline semaphore backed by a downstream semaphore      */
/* ------------------------------------------------------------------ */

static VkResult
dxvm_timeline_init(struct vk_device *device, struct vk_sync *sync,
                   uint64_t initial_value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   struct dxvm_device *wdev = (struct dxvm_device *) device;

   s->device = wdev;
   s->is_timeline = true;
   const VkSemaphoreTypeCreateInfo type_info = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
      .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
      .initialValue = initial_value,
   };
   const VkSemaphoreCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
      .pNext = &type_info,
   };
   return wdev->dispatch_table.CreateSemaphore(wdev->dispatch_handle, &info,
                                               NULL, &s->semaphore);
}

static void
dxvm_timeline_finish(struct vk_device *device, struct vk_sync *sync)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   if (s->semaphore != VK_NULL_HANDLE) {
      s->device->dispatch_table.DestroySemaphore(s->device->dispatch_handle,
                                                 s->semaphore, NULL);
      s->semaphore = VK_NULL_HANDLE;
   }
}

static VkResult
dxvm_timeline_signal(struct vk_device *device, struct vk_sync *sync,
                     uint64_t value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   const VkSemaphoreSignalInfo info = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,
      .semaphore = s->semaphore,
      .value = value,
   };
   return s->device->dispatch_table.SignalSemaphore(s->device->dispatch_handle,
                                                    &info);
}

static VkResult
dxvm_timeline_get_value(struct vk_device *device, struct vk_sync *sync,
                        uint64_t *value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   return s->device->dispatch_table.GetSemaphoreCounterValue(
      s->device->dispatch_handle, s->semaphore, value);
}

static VkResult
dxvm_timeline_wait(struct vk_device *device, struct vk_sync *sync,
                   uint64_t wait_value, enum vk_sync_wait_flags wait_flags,
                   uint64_t abs_timeout_ns)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   const VkSemaphoreWaitInfo info = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
      .flags = (wait_flags & VK_SYNC_WAIT_ANY) ? VK_SEMAPHORE_WAIT_ANY_BIT : 0,
      .semaphoreCount = 1,
      .pSemaphores = &s->semaphore,
      .pValues = &wait_value,
   };
   struct timespec ts = { 0 };
   clock_gettime(CLOCK_MONOTONIC, &ts);
   uint64_t now_ns = (uint64_t) ts.tv_sec * 1000000000ull + ts.tv_nsec;
   uint64_t timeout;
   enum dxvm_sync_wait_result kind =
      dxvm_sync_classify_wait(abs_timeout_ns, now_ns, &timeout);

   if (kind == DXVM_SYNC_WAIT_PROBE || kind == DXVM_SYNC_WAIT_EXPIRED) {
      uint64_t value;
      VkResult result = dxvm_timeline_get_value(device, sync, &value);
      if (result != VK_SUCCESS)
         return result;
      if (value >= wait_value)
         return VK_SUCCESS;
      return (wait_flags & VK_SYNC_WAIT_PENDING) ? VK_NOT_READY : VK_TIMEOUT;
   }

   if (kind == DXVM_SYNC_WAIT_INFINITE)
      timeout = UINT64_MAX;

   VkResult result = s->device->dispatch_table.WaitSemaphores(
      s->device->dispatch_handle, &info, timeout);
   if (result == VK_TIMEOUT && (wait_flags & VK_SYNC_WAIT_PENDING))
      result = VK_NOT_READY;
   return result;
}

static const struct vk_sync_type dxvm_timeline_type = {
   .size = sizeof(struct dxvm_sync),
   .features = VK_SYNC_FEATURE_TIMELINE |
               VK_SYNC_FEATURE_GPU_WAIT |
               VK_SYNC_FEATURE_CPU_WAIT |
               VK_SYNC_FEATURE_CPU_SIGNAL |
               VK_SYNC_FEATURE_WAIT_BEFORE_SIGNAL,
   .init = dxvm_timeline_init,
   .finish = dxvm_timeline_finish,
   .signal = dxvm_timeline_signal,
   .get_value = dxvm_timeline_get_value,
   .wait = dxvm_timeline_wait,
};

/* ------------------------------------------------------------------ */
/* Sync type: binary semaphore backed by a downstream semaphore        */
/* ------------------------------------------------------------------ */

static VkResult
dxvm_binary_init(struct vk_device *device, struct vk_sync *sync,
                 uint64_t initial_value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   struct dxvm_device *wdev = (struct dxvm_device *) device;

   s->device = wdev;
   s->is_timeline = false;
   const VkSemaphoreCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
   };
   return wdev->dispatch_table.CreateSemaphore(wdev->dispatch_handle, &info,
                                               NULL, &s->semaphore);
}

static void
dxvm_binary_finish(struct vk_device *device, struct vk_sync *sync)
{
   dxvm_timeline_finish(device, sync);
}

/* A CPU wait is not implemented for this type, so it must not advertise
 * WAIT_ANY/WAIT_PENDING: vk_sync_type_validate() asserts that those flags are
 * absent whenever CPU_WAIT is absent, and a binary semaphore created with them
 * aborted the process.  GPU waits go through the downstream driver. */
static const struct vk_sync_type dxvm_binary_type = {
   .size = sizeof(struct dxvm_sync),
   .features = VK_SYNC_FEATURE_BINARY |
               VK_SYNC_FEATURE_GPU_WAIT,
   .init = dxvm_binary_init,
   .finish = dxvm_binary_finish,
};

/* ------------------------------------------------------------------ */
/* Sync type: fence backed by a downstream fence                       */
/* ------------------------------------------------------------------ */

static VkResult
dxvm_fence_sync_init(struct vk_device *device, struct vk_sync *sync,
                     uint64_t initial_value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   struct dxvm_device *wdev = (struct dxvm_device *) device;

   s->device = wdev;
   s->is_timeline = false;
   const VkFenceCreateInfo info = {
      .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
      .flags = initial_value ? VK_FENCE_CREATE_SIGNALED_BIT : 0,
   };
   return wdev->dispatch_table.CreateFence(wdev->dispatch_handle, &info,
                                           NULL, &s->fence);
}

static void
dxvm_fence_sync_finish(struct vk_device *device, struct vk_sync *sync)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   if (s->fence != VK_NULL_HANDLE) {
      s->device->dispatch_table.DestroyFence(s->device->dispatch_handle,
                                             s->fence, NULL);
      s->fence = VK_NULL_HANDLE;
   }
}

static VkResult
dxvm_fence_sync_get_value(struct vk_device *device, struct vk_sync *sync,
                          uint64_t *value)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   VkResult result = s->device->dispatch_table.GetFenceStatus(
      s->device->dispatch_handle, s->fence);
   if (result == VK_SUCCESS)
      *value = 1;
   else if (result == VK_NOT_READY)
      *value = 0;
   else
      return result;
   return VK_SUCCESS;
}

static VkResult
dxvm_fence_sync_wait(struct vk_device *device, struct vk_sync *sync,
                     uint64_t wait_value, enum vk_sync_wait_flags wait_flags,
                     uint64_t abs_timeout_ns)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   struct timespec ts = { 0 };
   clock_gettime(CLOCK_MONOTONIC, &ts);
   uint64_t now_ns = (uint64_t) ts.tv_sec * 1000000000ull + ts.tv_nsec;
   uint64_t timeout;
   enum dxvm_sync_wait_result kind =
      dxvm_sync_classify_wait(abs_timeout_ns, now_ns, &timeout);

   if (kind == DXVM_SYNC_WAIT_PROBE || kind == DXVM_SYNC_WAIT_EXPIRED) {
      uint64_t value;
      VkResult result = dxvm_fence_sync_get_value(device, sync, &value);
      if (result != VK_SUCCESS)
         return result;
      if (value != 0)
         return VK_SUCCESS;
      return (wait_flags & VK_SYNC_WAIT_PENDING) ? VK_NOT_READY : VK_TIMEOUT;
   }

   if (kind == DXVM_SYNC_WAIT_INFINITE)
      timeout = UINT64_MAX;

   VkResult result = s->device->dispatch_table.WaitForFences(
      s->device->dispatch_handle, 1, &s->fence, VK_TRUE, timeout);
   if (result == VK_TIMEOUT && (wait_flags & VK_SYNC_WAIT_PENDING))
      result = VK_NOT_READY;
   return result;
}

static VkResult
dxvm_fence_sync_reset(struct vk_device *device, struct vk_sync *sync)
{
   struct dxvm_sync *s = dxvm_sync(sync);
   return s->device->dispatch_table.ResetFences(s->device->dispatch_handle, 1,
                                                &s->fence);
}

static const struct vk_sync_type dxvm_fence_type = {
   .size = sizeof(struct dxvm_sync),
   .features = VK_SYNC_FEATURE_BINARY |
               VK_SYNC_FEATURE_GPU_WAIT |
               VK_SYNC_FEATURE_CPU_WAIT |
               VK_SYNC_FEATURE_CPU_RESET,
   .init = dxvm_fence_sync_init,
   .finish = dxvm_fence_sync_finish,
   .get_value = dxvm_fence_sync_get_value,
   .wait = dxvm_fence_sync_wait,
   .reset = dxvm_fence_sync_reset,
};

const struct vk_sync_type *const dxvm_supported_sync_types[] = {
   &dxvm_timeline_type,
   &dxvm_binary_type,
   &dxvm_fence_type,
   &vk_sync_dummy_type,
   NULL,
};

/* ------------------------------------------------------------------ */
/* Downstream accessors                                                */
/* ------------------------------------------------------------------ */

/* Downstream semaphore of a DXVM semaphore, or VK_NULL_HANDLE when its
 * active sync is a WSI temporary (which stands for "already signaled"). */
VkSemaphore
dxvm_semaphore_downstream(VkSemaphore semaphore)
{
   struct vk_semaphore *sem = vk_semaphore_from_handle(semaphore);
   /* Foreign (downstream) handles must never be dereferenced as DXVM
    * objects; treat anything that is not a DXVM semaphore as having no
    * downstream counterpart instead of reading garbage fields. */
   if (!sem || sem->base.type != VK_OBJECT_TYPE_SEMAPHORE)
      return VK_NULL_HANDLE;
   struct vk_sync *active = vk_semaphore_get_active_sync(sem);
   if (active->type != &dxvm_timeline_type && active->type != &dxvm_binary_type)
      return VK_NULL_HANDLE; /* dummy temporary: nothing to wait on */
   return dxvm_sync(active)->semaphore;
}

bool
dxvm_semaphore_is_temporary(VkSemaphore semaphore)
{
   struct vk_semaphore *sem = vk_semaphore_from_handle(semaphore);
   return sem != NULL && sem->base.type == VK_OBJECT_TYPE_SEMAPHORE &&
          sem->temporary != NULL;
}

VkFence
dxvm_fence_downstream(VkFence fence)
{
   struct vk_fence *f = vk_fence_from_handle(fence);
   if (!f || f->base.type != VK_OBJECT_TYPE_FENCE)
      return VK_NULL_HANDLE;
   struct vk_sync *active = vk_fence_get_active_sync(f);
   if (active->type != &dxvm_fence_type)
      return VK_NULL_HANDLE;
   return dxvm_sync(active)->fence;
}

/* ------------------------------------------------------------------ */
/* Create / destroy                                                    */
/* ------------------------------------------------------------------ */

DXVM_CreateSemaphore(VkDevice _device,
                     const VkSemaphoreCreateInfo *pCreateInfo,
                     const VkAllocationCallbacks *pAllocator,
                     VkSemaphore *pSemaphore)
{
   return vk_common_CreateSemaphore(_device, pCreateInfo, pAllocator,
                                    pSemaphore);
}

DXVM_DestroySemaphore(VkDevice _device, VkSemaphore semaphore,
                      const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   struct vk_semaphore *sem = vk_semaphore_from_handle(semaphore);
   if (!sem)
      return;
   vk_semaphore_reset_temporary(&device->vk, sem);
   vk_sync_finish(&device->vk, &sem->permanent);
   vk_object_free(&device->vk, pAllocator, sem);
}

DXVM_CreateFence(VkDevice _device, const VkFenceCreateInfo *pCreateInfo,
                 const VkAllocationCallbacks *pAllocator, VkFence *pFence)
{
   return vk_common_CreateFence(_device, pCreateInfo, pAllocator, pFence);
}

DXVM_DestroyFence(VkDevice _device, VkFence _fence,
                  const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   struct vk_fence *fence = vk_fence_from_handle(_fence);
   if (!fence)
      return;
   vk_fence_reset_temporary(&device->vk, fence);
   vk_sync_finish(&device->vk, &fence->permanent);
   vk_object_free(&device->vk, pAllocator, fence);
}

/* ------------------------------------------------------------------ */
/* Semaphore commands                                                  */
/* ------------------------------------------------------------------ */

static VkResult
dxvm_wait_semaphores_impl(VkDevice _device, const VkSemaphoreWaitInfo *pWaitInfo,
                          uint64_t timeout)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   static unsigned sync_diag_waits;
   const bool sync_diag =
      CHECK_FLAG("DXVM_SYNC_DIAG") && sync_diag_waits++ < 32;
   if (sync_diag)
      WLOG("[SYNC-DIAG] WaitSemaphores entry count=%u timeout=%" PRIu64,
           pWaitInfo->semaphoreCount, (uint64_t) timeout);
   VkSemaphore semaphores[8];
   uint64_t values[8];
   VkSemaphore *sem_ptr = semaphores;
   uint64_t *val_ptr = values;
   if (pWaitInfo->semaphoreCount > ARRAY_SIZE(semaphores)) {
      sem_ptr = malloc(sizeof(VkSemaphore) * pWaitInfo->semaphoreCount);
      val_ptr = malloc(sizeof(uint64_t) * pWaitInfo->semaphoreCount);
      if (!sem_ptr || !val_ptr) {
         free(sem_ptr);
         free(val_ptr);
         return VK_ERROR_OUT_OF_HOST_MEMORY;
      }
   }
   uint32_t count = 0;
   for (uint32_t i = 0; i < pWaitInfo->semaphoreCount; i++) {
      VkSemaphore downstream = dxvm_semaphore_downstream(pWaitInfo->pSemaphores[i]);
      /* Temporaries (WSI acquire) are already satisfied; keep them in the
       * wait list as a value that the downstream already reports. */
      sem_ptr[count] = downstream;
      val_ptr[count] = pWaitInfo->pValues ? pWaitInfo->pValues[i] : 0;
      if (downstream != VK_NULL_HANDLE)
         count++;
   }
   VkResult result = VK_SUCCESS;
   if (count > 0) {
      VkSemaphoreWaitInfo info = *pWaitInfo;
      info.semaphoreCount = count;
      info.pSemaphores = sem_ptr;
      info.pValues = val_ptr;
      result = device->dispatch_table.WaitSemaphores(device->dispatch_handle,
                                                     &info, timeout);
   }
   if (sem_ptr != semaphores) {
      free(sem_ptr);
      free(val_ptr);
   }
   if (sync_diag)
      WLOG("[SYNC-DIAG] WaitSemaphores exit result=%d downstreamCount=%u",
           result, count);
   return result;
}

DXVM_WaitSemaphores(VkDevice _device, const VkSemaphoreWaitInfo *pWaitInfo,
                    uint64_t timeout)
{
   uint64_t hitch_start = dxvm_hitch_begin(DXVM_HITCH_APP_WAIT);
   VkResult result = dxvm_wait_semaphores_impl(_device, pWaitInfo, timeout);
   dxvm_hitch_end(DXVM_HITCH_APP_WAIT, hitch_start, "WaitSemaphores");
   return result;
}

DXVM_SignalSemaphore(VkDevice _device, const VkSemaphoreSignalInfo *pSignalInfo)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   VkSemaphore downstream = dxvm_semaphore_downstream(pSignalInfo->semaphore);
   if (downstream == VK_NULL_HANDLE)
      return VK_SUCCESS; /* temporary: nothing to signal downstream */
   VkSemaphoreSignalInfo info = *pSignalInfo;
   info.semaphore = downstream;
   return device->dispatch_table.SignalSemaphore(device->dispatch_handle, &info);
}

DXVM_GetSemaphoreCounterValue(VkDevice _device, VkSemaphore semaphore,
                              uint64_t *pValue)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   VkSemaphore downstream = dxvm_semaphore_downstream(semaphore);
   if (downstream == VK_NULL_HANDLE) {
      *pValue = 0;
      return VK_SUCCESS;
   }
   return device->dispatch_table.GetSemaphoreCounterValue(
      device->dispatch_handle, downstream, pValue);
}

/* ------------------------------------------------------------------ */
/* Fence commands                                                      */
/* ------------------------------------------------------------------ */

static VkResult
dxvm_wait_for_fences_impl(VkDevice _device, uint32_t fenceCount,
                          const VkFence *pFences, VkBool32 waitAll,
                          uint64_t timeout)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   static unsigned sync_diag_fences;
   const bool sync_diag =
      CHECK_FLAG("DXVM_SYNC_DIAG") && sync_diag_fences++ < 32;
   if (sync_diag)
      WLOG("[SYNC-DIAG] WaitForFences entry count=%u waitAll=%d timeout=%" PRIu64,
           fenceCount, (int) waitAll, (uint64_t) timeout);
   VkFence fences[8];
   VkFence *fence_ptr = fences;
   if (fenceCount > ARRAY_SIZE(fences)) {
      fence_ptr = malloc(sizeof(VkFence) * fenceCount);
      if (!fence_ptr)
         return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   uint32_t count = 0;
   for (uint32_t i = 0; i < fenceCount; i++) {
      VkFence downstream = dxvm_fence_downstream(pFences[i]);
      /* A fence carrying a WSI temporary is already satisfied. */
      if (downstream != VK_NULL_HANDLE)
         fence_ptr[count++] = downstream;
      else if (!waitAll) {
         if (sync_diag)
            WLOG("[SYNC-DIAG] WaitForFences exit(ANY-temporary) result=0");
         if (fence_ptr != fences)
            free(fence_ptr);
         return VK_SUCCESS; /* ANY: the satisfied one wins */
      }
   }
   VkResult result = VK_SUCCESS;
   if (count > 0)
      result = device->dispatch_table.WaitForFences(device->dispatch_handle,
                                                    count, fence_ptr, waitAll,
                                                    timeout);
   if (fence_ptr != fences)
      free(fence_ptr);
   if (sync_diag)
      WLOG("[SYNC-DIAG] WaitForFences exit result=%d downstreamCount=%u",
           result, count);
   return result;
}

DXVM_WaitForFences(VkDevice _device, uint32_t fenceCount,
                   const VkFence *pFences, VkBool32 waitAll, uint64_t timeout)
{
   uint64_t hitch_start = dxvm_hitch_begin(DXVM_HITCH_APP_WAIT);
   VkResult result = dxvm_wait_for_fences_impl(_device, fenceCount, pFences,
                                               waitAll, timeout);
   dxvm_hitch_end(DXVM_HITCH_APP_WAIT, hitch_start, "WaitForFences");
   return result;
}

DXVM_ResetFences(VkDevice _device, uint32_t fenceCount, const VkFence *pFences)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   VkFence fences[8];
   VkFence *fence_ptr = fences;
   if (fenceCount > ARRAY_SIZE(fences)) {
      fence_ptr = malloc(sizeof(VkFence) * fenceCount);
      if (!fence_ptr)
         return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   uint32_t count = 0;
   for (uint32_t i = 0; i < fenceCount; i++) {
      VkFence downstream = dxvm_fence_downstream(pFences[i]);
      if (downstream != VK_NULL_HANDLE)
         fence_ptr[count++] = downstream;
   }
   VkResult result = VK_SUCCESS;
   if (count > 0)
      result = device->dispatch_table.ResetFences(device->dispatch_handle,
                                                  count, fence_ptr);
   if (fence_ptr != fences)
      free(fence_ptr);
   return result;
}

DXVM_GetFenceStatus(VkDevice _device, VkFence fence)
{
   VK_FROM_HANDLE(dxvm_device, device, _device);
   VkFence downstream = dxvm_fence_downstream(fence);
   if (downstream == VK_NULL_HANDLE)
      return VK_SUCCESS; /* temporary: satisfied */
   return device->dispatch_table.GetFenceStatus(device->dispatch_handle,
                                                downstream);
}

/* ------------------------------------------------------------------ */
/* External handle capability                                          */
/* ------------------------------------------------------------------ */
/* DXVM's sync types do not transfer external handles, so the fd
 * import/export operations of the downstream driver cannot be used on the
 * DXVM objects that carry them.  Answer these queries from DXVM's own
 * capability instead of forwarding to the downstream: otherwise Mesa WSI
 * believes dma_buf/syncobj sync is available, creates a dma_buf semaphore
 * during swapchain creation, and then calls its fd operations on a DXVM
 * object the downstream driver cannot accept.  With DXVM's real capability
 * here, WSI falls back to the dummy "already signaled" temporary that the
 * submit conversion drops, matching the pre-native manual-signal behavior. */
DXVM_GetPhysicalDeviceExternalSemaphoreProperties(
   VkPhysicalDevice physicalDevice,
   const VkPhysicalDeviceExternalSemaphoreInfo *pExternalSemaphoreInfo,
   VkExternalSemaphoreProperties *pExternalSemaphoreProperties)
{
   vk_common_GetPhysicalDeviceExternalSemaphoreProperties(
      physicalDevice, pExternalSemaphoreInfo, pExternalSemaphoreProperties);
}

DXVM_GetPhysicalDeviceExternalFenceProperties(
   VkPhysicalDevice physicalDevice,
   const VkPhysicalDeviceExternalFenceInfo *pExternalFenceInfo,
   VkExternalFenceProperties *pExternalFenceProperties)
{
   vk_common_GetPhysicalDeviceExternalFenceProperties(
      physicalDevice, pExternalFenceInfo, pExternalFenceProperties);
}
