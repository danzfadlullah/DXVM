#include <stdatomic.h>

#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_log.h"
#include "wsi_common_entrypoints.h"

/* Command counter maintained by the generated trampolines. It lets the present
 * diagnostic show whether the app keeps issuing work between presents. */
extern _Atomic int __dxvm_commands;

static unsigned dxvm_present_logged;
static unsigned dxvm_acquire_logged;
static unsigned dxvm_present_count;
static unsigned dxvm_acquire_count;

/* DXVM_PRESENT_DIAG=1 logs every 120th acquire/present with a timestamp, so a
 * frozen screen can be told apart from a stalled render thread: presents that
 * keep incrementing mean the game still renders but nothing reaches the screen. */
static bool dxvm_present_diag(void)
{
   static int enabled = -1;
   if (enabled < 0)
      enabled = getenv("DXVM_PRESENT_DIAG") != NULL ? 1 : 0;
   return enabled != 0;
}

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   const uint32_t image_index =
      pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
         pPresentInfo->pImageIndices[0] : 0u;
   dxvm_present_count++;
   const bool diag = dxvm_present_diag() && (dxvm_present_count % 120) == 0;
   if (diag)
      WLOGE("PRESENT-DIAG begin #%u imageIndex=%u cmdid=%d", dxvm_present_count,
            image_index, atomic_load(&__dxvm_commands));

   VkResult result = wsi_QueuePresentKHR(queue, pPresentInfo);

   if (diag)
      WLOGE("PRESENT-DIAG end #%u result=%d", dxvm_present_count, result);

   if (result != VK_SUCCESS || dxvm_present_logged < 8) {
      dxvm_present_logged++;
      WLOGE("QueuePresentKHR: result=%d swapchainCount=%u swapchain=%p imageIndex=%u",
            result,
            pPresentInfo != NULL ? pPresentInfo->swapchainCount : 0,
            pPresentInfo != NULL && pPresentInfo->swapchainCount > 0 ?
               (void *)pPresentInfo->pSwapchains[0] : NULL,
            image_index);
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
   dxvm_acquire_count++;
   const bool diag = dxvm_present_diag() && (dxvm_acquire_count % 120) == 0;
   if (diag)
      WLOGE("ACQUIRE-DIAG begin #%u", dxvm_acquire_count);

   VkResult result = wsi_AcquireNextImageKHR(device, swapchain, timeout,
                                             semaphore, fence, pImageIndex);

   if (diag)
      WLOGE("ACQUIRE-DIAG end #%u result=%d imageIndex=%u", dxvm_acquire_count,
            result, pImageIndex != NULL ? *pImageIndex : 0u);

   if (result != VK_SUCCESS || dxvm_acquire_logged < 8) {
      dxvm_acquire_logged++;
      WLOGE("AcquireNextImageKHR: result=%d swapchain=%p imageIndex=%u",
            result, (void *)swapchain,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
   return result;
}
