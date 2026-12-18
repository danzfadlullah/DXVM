#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_log.h"
#include "dxvm_checks.h"
#include "dxvm_trampolines.h"
#include "wsi_common_entrypoints.h"

/* AHB crash diagnostics (DXVM_AHB_CRASH_DIAG=1): sequenced entry/exit
 * breadcrumbs around acquire and present. dxvm_present_armed marks the
 * window between a successful acquire and the next present entry, during
 * which DXVK's presenter submits its blit; DXVM_QueueSubmit/QueueSubmit2
 * log those submits while armed. A crash inside one call shows as an entry
 * line without its exit line. Logging stops after the caps below. */
#define DXVM_AHB_DIAG_MAX_PRESENTS 200000u

bool dxvm_present_armed;

static unsigned dxvm_present_logged;
static unsigned dxvm_acquire_logged;
/* Read by the diag heartbeat to show progress past the marker cap. */
unsigned dxvm_ahb_present_seq;
unsigned dxvm_ahb_acquire_seq;

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   /* Pass the app's DXVM semaphore objects through unchanged.  Mesa WSI
    * forwards them into its internal QueueSubmit2, which re-enters
    * DXVM_QueueSubmit2 through the device dispatch table; converting here
    * as well would map the already-downstream handles to VK_NULL_HANDLE
    * (their permanent sync is not a DXVM sync type) and silently drop the
    * present waits.  The single conversion point is the submit path. */
   unsigned ahb_seq = ++dxvm_ahb_present_seq;
   bool ahb_diag = (CHECK_FLAG("DXVM_AHB_CRASH_DIAG") || CHECK_FLAG("DXVM_DMABUF_DIAG_BREADCRUMB")) &&
                   ahb_seq <= DXVM_AHB_DIAG_MAX_PRESENTS;
   if (ahb_diag) {
      WLOGE("[AHB-DIAG] present-enter seq=%u tid=%ld image=%u waits=%u armed=%d",
            ahb_seq, dxvm_current_tid(),
            pPresentInfo != NULL && pPresentInfo->pImageIndices != NULL ?
               pPresentInfo->pImageIndices[0] : 0u,
            pPresentInfo != NULL ? pPresentInfo->waitSemaphoreCount : 0u,
            dxvm_present_armed ? 1 : 0);
   }
   dxvm_present_armed = false;
   VkResult result = wsi_QueuePresentKHR(queue, pPresentInfo);
   if (ahb_diag)
      WLOGE("[AHB-DIAG] present-exit seq=%u result=%d", ahb_seq, result);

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
   unsigned ahb_seq = ++dxvm_ahb_acquire_seq;
   if ((CHECK_FLAG("DXVM_AHB_CRASH_DIAG") || CHECK_FLAG("DXVM_DMABUF_DIAG_BREADCRUMB")) &&
       ahb_seq <= DXVM_AHB_DIAG_MAX_PRESENTS) {
      WLOGE("[AHB-DIAG] acquire seq=%u tid=%ld result=%d image=%u",
            ahb_seq, dxvm_current_tid(), result,
            pImageIndex != NULL ? *pImageIndex : 0u);
   }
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
