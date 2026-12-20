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
   /* Pass the app's DXVM semaphore objects through unchanged.  Mesa WSI
    * forwards them into its internal QueueSubmit2, which re-enters
    * DXVM_QueueSubmit2 through the device dispatch table; converting here
    * as well would map the already-downstream handles to VK_NULL_HANDLE
    * (their permanent sync is not a DXVM sync type) and silently drop the
    * present waits.  The single conversion point is the submit path. */
   uint64_t hitch_start = dxvm_hitch_begin(DXVM_HITCH_PRESENT);
   VkResult result = wsi_QueuePresentKHR(queue, pPresentInfo);
   dxvm_hitch_end(DXVM_HITCH_PRESENT, hitch_start, "QueuePresentKHR");
   dxvm_hitch_on_present(pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
                         pPresentInfo->pImageIndices[0] : 0u);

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
   uint64_t hitch_start = dxvm_hitch_begin(DXVM_HITCH_ACQUIRE);
   VkResult result = wsi_AcquireNextImageKHR(device, swapchain, timeout,
                                             semaphore, fence, pImageIndex);
   dxvm_hitch_end(DXVM_HITCH_ACQUIRE, hitch_start, "AcquireNextImageKHR");
   if (result != VK_SUCCESS || dxvm_acquire_logged < 8) {
      dxvm_acquire_logged++;
      WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
            result, (void *)swapchain,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
   return result;
}
