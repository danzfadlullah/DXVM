#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_log.h"
#include "wsi_common_entrypoints.h"

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   VkResult result = wsi_QueuePresentKHR(queue, pPresentInfo);
   WLOGE("QueuePresentKHR: result=%d swapchainCount=%u swapchain=%p imageIndex=%u",
         result,
         pPresentInfo != NULL ? pPresentInfo->swapchainCount : 0,
         pPresentInfo != NULL && pPresentInfo->swapchainCount > 0 ?
            (void *)pPresentInfo->pSwapchains[0] : NULL,
         pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
            pPresentInfo->pImageIndices[0] : 0u);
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
   WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
         result, (void *)swapchain,
         pImageIndex != NULL ? *pImageIndex : 0u);
   return result;
}
