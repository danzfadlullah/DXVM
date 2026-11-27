/*
 * DXVM WSI injection layer.
 *
 * Bannerlator's Android Vulkan loader does not expose VK_KHR_win32_surface from
 * ICDs, so WineVulkan rejects DXVK 3.x vkCreateInstance before the host ICD is
 * reached.  This minimal implicit layer adds the extension to the
 * loader-visible instance extension list.  It intercepts no commands apart
 * from forwarding vkCreateInstance down the layer chain.
 */
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <stdint.h>
#include <string.h>

#define DXVM_WSI_LAYER_NAME "VK_LAYER_DXVM_WSI"

static const VkExtensionProperties dxvm_wsi_exts[] = {
   { "VK_KHR_win32_surface", 6 },
};

static const VkLayerProperties dxvm_wsi_layer = {
   DXVM_WSI_LAYER_NAME,
   VK_MAKE_VERSION(1, 0, 0),
   1,
   "DXVM Win32 WSI extension injector",
};

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *pName);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *pName);

VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *pVersionStruct)
{
   if (pVersionStruct == NULL || pVersionStruct->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT)
      return VK_ERROR_INITIALIZATION_FAILED;

   if (pVersionStruct->loaderLayerInterfaceVersion > 2)
      pVersionStruct->loaderLayerInterfaceVersion = 2;

   pVersionStruct->pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
   pVersionStruct->pfnGetDeviceProcAddr = vkGetDeviceProcAddr;
   pVersionStruct->pfnGetPhysicalDeviceProcAddr = NULL;
   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
vkEnumerateInstanceExtensionProperties(const char *pLayerName,
                                        uint32_t *pPropertyCount,
                                        VkExtensionProperties *pProperties)
{
   if (pLayerName == NULL || strcmp(pLayerName, DXVM_WSI_LAYER_NAME) != 0)
      return VK_ERROR_LAYER_NOT_PRESENT;

   if (pPropertyCount == NULL)
      return VK_SUCCESS;

   if (pProperties == NULL) {
      *pPropertyCount = 1;
      return VK_SUCCESS;
   }

   if (*pPropertyCount < 1) {
      *pPropertyCount = 1;
      return VK_INCOMPLETE;
   }

   pProperties[0] = dxvm_wsi_exts[0];
   *pPropertyCount = 1;
   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
vkEnumerateInstanceLayerProperties(uint32_t *pPropertyCount,
                                    VkLayerProperties *pProperties)
{
   if (pPropertyCount == NULL)
      return VK_SUCCESS;

   if (pProperties == NULL) {
      *pPropertyCount = 1;
      return VK_SUCCESS;
   }

   if (*pPropertyCount < 1) {
      *pPropertyCount = 1;
      return VK_INCOMPLETE;
   }

   pProperties[0] = dxvm_wsi_layer;
   *pPropertyCount = 1;
   return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
vkCreateInstance(const VkInstanceCreateInfo *pCreateInfo,
                 const VkAllocationCallbacks *pAllocator,
                 VkInstance *pInstance)
{
   VkLayerInstanceCreateInfo *chain =
      (VkLayerInstanceCreateInfo *)(uintptr_t)pCreateInfo->pNext;

   while (chain != NULL &&
          chain->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO)
      chain = (VkLayerInstanceCreateInfo *)(uintptr_t)chain->pNext;

   if (chain == NULL)
      return VK_ERROR_INITIALIZATION_FAILED;

   PFN_vkCreateInstance next =
      (PFN_vkCreateInstance)chain->u.pLayerInfo->pfnNextGetInstanceProcAddr(
         NULL, "vkCreateInstance");
   if (next == NULL)
      return VK_ERROR_INITIALIZATION_FAILED;

   chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
   return next(pCreateInfo, pAllocator, pInstance);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char *pName)
{
   (void)instance;
   if (pName == NULL)
      return NULL;

   if (strcmp(pName, "vkEnumerateInstanceExtensionProperties") == 0)
      return (PFN_vkVoidFunction)vkEnumerateInstanceExtensionProperties;
   if (strcmp(pName, "vkEnumerateInstanceLayerProperties") == 0)
      return (PFN_vkVoidFunction)vkEnumerateInstanceLayerProperties;
   if (strcmp(pName, "vkCreateInstance") == 0)
      return (PFN_vkVoidFunction)vkCreateInstance;
   if (strcmp(pName, "vkGetInstanceProcAddr") == 0)
      return (PFN_vkVoidFunction)vkGetInstanceProcAddr;

   return NULL;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetDeviceProcAddr(VkDevice device, const char *pName)
{
   (void)device;
   (void)pName;
   return NULL;
}
