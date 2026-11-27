#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "wsi_common_entrypoints.h"

/* These wrappers keep the present path on Mesa's WSI table.  The real ICD
 * must never see WSI-created swapchain objects.  No logging here: present and
 * acquire happen once per frame and logging them is a large FPS penalty. */
VKAPI_ATTR VkResult VKAPI_CALL
dxvm_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo)
{
   return wsi_QueuePresentKHR(queue, pPresentInfo);
}

VKAPI_ATTR VkResult VKAPI_CALL
dxvm_AcquireNextImageKHR(VkDevice device,
                          VkSwapchainKHR swapchain,
                          uint64_t timeout,
                          VkSemaphore semaphore,
                          VkFence fence,
                          uint32_t *pImageIndex)
{
   return wsi_AcquireNextImageKHR(device, swapchain, timeout, semaphore, fence,
                                  pImageIndex);
}
