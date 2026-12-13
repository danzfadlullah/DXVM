#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_log.h"
#include "dxvm_checks.h"
#include "dxvm_trampolines.h"
#include "wsi_common_entrypoints.h"

static unsigned dxvm_present_logged;
static unsigned dxvm_acquire_logged;

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   /* Unwrap the render-complete semaphores the app queues with the present;
    * they are DXVM objects now (see dxvm_semaphore.c). */
   VkPresentInfoKHR info = *pPresentInfo;
   VkSemaphore waits[8];
   VkSemaphore *wait_ptr = waits;
   if (pPresentInfo->waitSemaphoreCount > ARRAY_SIZE(waits)) {
      wait_ptr = malloc(sizeof(VkSemaphore) * pPresentInfo->waitSemaphoreCount);
      if (!wait_ptr)
         return VK_ERROR_OUT_OF_HOST_MEMORY;
   }
   uint32_t wait_count = 0;
   for (uint32_t i = 0; i < pPresentInfo->waitSemaphoreCount; i++) {
      VkSemaphore downstream = dxvm_semaphore_downstream(pPresentInfo->pWaitSemaphores[i]);
      if (downstream != VK_NULL_HANDLE)
         wait_ptr[wait_count++] = downstream;
   }
   info.pWaitSemaphores = wait_ptr;
   info.waitSemaphoreCount = wait_count;

   VkResult result = wsi_QueuePresentKHR(queue, &info);
   if (wait_ptr != waits)
      free(wait_ptr);

   if (result != VK_SUCCESS || dxvm_present_logged < 8) {
      dxvm_present_logged++;
      WLOGE("QueuePresentKHR: result=%d swapchainCount=%u swapchain=%p imageIndex=%u",
            result,
            pPresentInfo != NULL ? pPresentInfo->swapchainCount : 0,
            pPresentInfo != NULL && pPresentInfo->swapchainCount > 0 ?
               (void *)pPresentInfo->pSwapchains[0] : NULL,
            pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
               pPresentInfo->pImageIndices[0] : 0u);
   }
   return result;
}

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_AcquireNextImageKHR(VkDevice device,
                          VkSwapchainKHR swapchain,
                          uint64_t timeout,
                          VkSemaphore semaphore,
                          VkFence fence,
                          uint32_t *pImageIndex)
{
   VkResult result = wsi_AcquireNextImageKHR(device, swapchain, timeout,
                                             semaphore, fence, pImageIndex);
   if (result != VK_SUCCESS || dxvm_acquire_logged < 8) {
      dxvm_acquire_logged++;
      WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
            result, (void *)swapchain,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
   return result;
}
