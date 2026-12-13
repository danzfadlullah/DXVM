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
   VkResult result = wsi_AcquireNextImageKHR(device, swapchain, timeout,
                                             semaphore, fence, pImageIndex);
   {
      VK_FROM_HANDLE(dxvm_device, wdev, device);
      if (result == VK_SUCCESS && semaphore != VK_NULL_HANDLE &&
          wdev->physical->driver == DXVM_DRIVER_PANVK) {
      /* Mesa WSI only signals the acquire semaphore through the
       * explicit-sync temporary attached to Mesa vk_semaphore
       * objects, which DXVM's passthrough handles are not. With
       * supported_sync_types == NULL (DXVM never sets it) the WSI
       * signal is a no-op and the presenter submit waits forever
       * (observed on PanVK). Signal the binary acquire semaphore
       * ourselves through the normal dispatch so the downstream
       * submit can proceed. PanVK only: the Mali blob's present
       * path worked without this for years, and manually signalling
       * its binary acquire semaphore crashes vkAcquireNextImageKHR
       * there (observed with the 0.5.19 candidate on Mali). */
      VkSemaphoreSignalInfo siginfo = {
         .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,
         .semaphore = semaphore,
         .value = 1,
      };
      VkResult sigres = CHECK(SignalSemaphore(device, &siginfo));
      if (sigres != VK_SUCCESS)
         WLOGE("AcquireNextImageKHR manualSignal failed result=%d semaphore=%p",
               sigres, (void *)semaphore);
      }
   }

   if (result != VK_SUCCESS || dxvm_acquire_logged < 8) {
      dxvm_acquire_logged++;
      WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
            result, (void *)swapchain,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
   return result;
}
