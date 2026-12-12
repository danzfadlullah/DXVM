#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_log.h"
#include "wsi_common_entrypoints.h"

static unsigned dxvm_present_logged;
static unsigned dxvm_acquire_logged;
static unsigned dxvm_present_entry_logged;
static unsigned dxvm_acquire_entry_logged;
bool dxvm_present_armed;

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   dxvm_present_armed = false;
   if (dxvm_present_entry_logged < 64) {
      dxvm_present_entry_logged++;
      WLOGE("QueuePresentKHR entry swapchainCount=%u swapchain=%p imageIndex=%u waitSemaphores=%u",
            pPresentInfo != NULL ? pPresentInfo->swapchainCount : 0,
            pPresentInfo != NULL && pPresentInfo->swapchainCount > 0 ?
               (void *)pPresentInfo->pSwapchains[0] : NULL,
            pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
               pPresentInfo->pImageIndices[0] : 0u,
            pPresentInfo != NULL ? pPresentInfo->waitSemaphoreCount : 0u);
   }
   VkResult result = wsi_QueuePresentKHR(queue, pPresentInfo);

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
   if (dxvm_acquire_entry_logged < 64) {
      dxvm_acquire_entry_logged++;
      WLOGE("AcquireNextImageKHR entry swapchain=%p timeout=%llu semaphore=%p fence=%p",
            (void *)swapchain, (unsigned long long)timeout,
            (void *)semaphore, (void *)fence);
   }
   VkResult result = wsi_AcquireNextImageKHR(device, swapchain, timeout,
                                             semaphore, fence, pImageIndex);
   if (result == VK_SUCCESS)
      dxvm_present_armed = true;

   if (result != VK_SUCCESS || dxvm_acquire_logged < 8) {
      dxvm_acquire_logged++;
      WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
            result, (void *)swapchain,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
   return result;
}
