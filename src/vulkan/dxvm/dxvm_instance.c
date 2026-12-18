#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "vk_alloc.h"
#include "vk_common_entrypoints.h"
#include "vk_dispatch_table.h"
#include "vk_extensions.h"
#include "vk_util.h"
#include "vk_debug_utils.h"
#include "dxvm_debug.h"
#include "graphics_env_hooks.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

const struct vk_instance_extension_table dxvm_instance_extensions = {
   .KHR_get_surface_capabilities2 = true,
   /* DXVK 3.x picks this up and asks the Windows Vulkan loader for it. Older
    * vulkan-1.dll builds bundled with Wine/Proton do not know this extension
    * and reject vkCreateInstance before winevulkan ever sees it. Hide it so
    * DXVK falls back to plain VK_KHR_surface. */
   .EXT_surface_maintenance1 = false,
   .KHR_surface_protected_capabilities = false,
   .KHR_surface = true,
   /* Winlator/Wine asks for VK_KHR_win32_surface on the Windows side.  DXVM
    * absorbs it: the flag is reported to the app but is filtered out before
    * the underlying Mali ICD sees it. */
   .KHR_win32_surface = true,
   /* WineVulkan translates Windows VK_KHR_win32_surface into a host XLIB
    * surface.  DXVM has no XLIB WSI in the Android build, so we advertise the
    * extension and create a headless surface instead. */
   .KHR_xlib_surface = true,
   .EXT_swapchain_colorspace = true,
#ifdef VK_USE_PLATFORM_ANDROID_KHR
   .KHR_android_surface = true,
#endif
#ifdef VK_USE_PLATFORM_XCB_KHR
   .KHR_xcb_surface = true,
#endif
#ifdef VK_USE_PLATFORM_XLIB_KHR
   .KHR_xlib_surface = true,
#endif
#ifdef VK_USE_PLATFORM_WAYLAND_KHR
   .KHR_wayland_surface = true,
#endif
#ifdef VK_USE_PLATFORM_DISPLAY_KHR
   .KHR_display = true,
   .KHR_get_display_properties2 = true,
   .EXT_display_surface_counter = true,
   .EXT_acquire_drm_display = true,
   .EXT_direct_mode_display = true,
#endif
   .EXT_headless_surface = true,
};

static void *vulkan_library_handle;
static PFN_vkCreateInstance dispatch_create_instance;
static PFN_vkGetInstanceProcAddr dispatch_get_instance_proc_addr;
static PFN_vkEnumerateInstanceVersion enumerate_instance_version;
static PFN_vkEnumerateInstanceExtensionProperties enumerate_instance_extension_properties;
static PFN_vkEnumerateInstanceLayerProperties _vkEnumerateInstanceLayerProperties;
static struct vk_instance_extension_table *supported_instance_extensions;

typedef void *(*dxvm_icd_gipa_t)(void *, const char *);
typedef void *(*dxvm_adrenotools_open_t)(int, int, const char *, const char *,
                                         const char *, const char *, const char *,
                                         void **);

#ifdef __LP64__
#define DEFAULT_VULKAN_PATH "/system/lib64/libvulkan.so"
#else
#define DEFAULT_VULKAN_PATH "/system/lib/libvulkan.so"
#endif

static bool g_intercepted_layer_path = false;

static void
dxvm_load_dispatch_from_handle(void *handle)
{
   *(void **)&dispatch_create_instance = dlsym(handle, "vkCreateInstance");
   *(void **)&dispatch_get_instance_proc_addr =
      dlsym(handle, "vkGetInstanceProcAddr");
   *(void **)&enumerate_instance_version =
      dlsym(handle, "vkEnumerateInstanceVersion");
   *(void **)&enumerate_instance_extension_properties =
      dlsym(handle, "vkEnumerateInstanceExtensionProperties");
   *(void **)&_vkEnumerateInstanceLayerProperties =
      dlsym(handle, "vkEnumerateInstanceLayerProperties");

   /* A real ICD usually exports only vk_icdGetInstanceProcAddr. */
   dxvm_icd_gipa_t icd_gipa = NULL;
   *(void **)&icd_gipa = dlsym(handle, "vk_icdGetInstanceProcAddr");
   if (icd_gipa) {
      if (!dispatch_create_instance)
         *(void **)&dispatch_create_instance =
            icd_gipa(NULL, "vkCreateInstance");
      if (!dispatch_get_instance_proc_addr)
         *(void **)&dispatch_get_instance_proc_addr =
            icd_gipa(NULL, "vkGetInstanceProcAddr");
      if (!enumerate_instance_version)
         *(void **)&enumerate_instance_version =
            icd_gipa(NULL, "vkEnumerateInstanceVersion");
      if (!enumerate_instance_extension_properties)
         *(void **)&enumerate_instance_extension_properties =
            icd_gipa(NULL, "vkEnumerateInstanceExtensionProperties");
      if (!_vkEnumerateInstanceLayerProperties)
         *(void **)&_vkEnumerateInstanceLayerProperties =
            icd_gipa(NULL, "vkEnumerateInstanceLayerProperties");
   }
}

static void *
dxvm_open_with_adrenotools(const char *path, const char *name, const char *hooks)
{
   void *lib = dlopen("libadrenotools.so", RTLD_NOW | RTLD_LOCAL);
   if (!lib) {
      WLOG("adrenotools unavailable: %s", dlerror());
      return NULL;
   }

   dxvm_adrenotools_open_t open_fn = NULL;
   *(void **)&open_fn = dlsym(lib, "adrenotools_open_libvulkan");
   if (!open_fn) {
      WLOGE("adrenotools_open_libvulkan not found");
      return NULL;
   }

   /* Adrenotools needs a writable temp dir.  The driver directory itself is
    * under /vendor and is not writable from the app namespace. */
   const char *temp_base = hooks ? hooks : path;
   char *temp = NULL;
   if (asprintf(&temp, "%s/dxvm-temp", temp_base) < 0)
      return NULL;
   mkdir(temp, S_IRWXU | S_IRWXG);

   void *ret = open_fn(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, temp, hooks,
                       path, name, NULL, NULL);
   free(temp);
   return ret;
}

static void *
dxvm_open_direct_driver(const char *path, const char *name)
{
   char *driver = NULL;
   if (path && name) {
      struct stat sb;
      if (stat(path, &sb) == 0 && S_ISREG(sb.st_mode)) {
         /* Caller passed a file plus a stale name; the file wins. */
         driver = strdup(path);
      } else if (asprintf(&driver, "%s/%s", path, name) < 0) {
         return NULL;
      }
   } else if (path) {
      driver = strdup(path);
   }

   void *handle = NULL;
   if (driver) {
      handle = dlopen(driver, RTLD_NOW | RTLD_LOCAL);
      if (handle)
         WLOG("loaded direct driver %s", driver);
      free(driver);
   }
   return handle;
}

/* Directory containing this ICD.  Winlator/Bannerlator keep the helper hook
 * libraries next to libvulkan_wrapper.so, so use that as the default hooks
 * path instead of requiring the user to set ADRENOTOOLS_HOOKS_PATH. */
static char *
dxvm_module_dir(void)
{
   Dl_info info;
   if (!dladdr((void *)(uintptr_t)&dxvm_open_direct_driver, &info) ||
       !info.dli_fname)
      return NULL;

   char *path = strdup(info.dli_fname);
   if (!path)
      return NULL;

   char *slash = strrchr(path, '/');
   if (!slash) {
      free(path);
      return NULL;
   }
   slash[1] = '\0';
   return path;
}

/* Resolve symlinks such as /vendor/lib64/hw/vulkan.mali.so to the real file
 * (e.g. /vendor/lib64/hw/mt6878/vulkan.mali.so) before handing it to
 * adrenotools.  Plain dlopen() on the /vendor path is blocked by the app's
 * linker namespace. */
static void *
dxvm_open_adrenotools_file(const char *file, const char *hooks)
{
   char *resolved = realpath(file, NULL);
   if (!resolved)
      return NULL;

   char *slash = strrchr(resolved, '/');
   if (!slash) {
      free(resolved);
      return NULL;
   }

   char *name = strdup(slash + 1);
   slash[1] = '\0';
   WLOG("adrenotools driver %s (dir=%s name=%s hooks=%s)", file, resolved,
        name ? name : "(null)", hooks ? hooks : "(null)");

   void *handle = name ? dxvm_open_with_adrenotools(resolved, name, hooks) : NULL;
   free(name);
   free(resolved);
   return handle;
}

static void *
dxvm_open_env_driver(const char *path, const char *name, const char *hooks)
{
   struct stat sb;
   if (!path || stat(path, &sb) != 0)
      return NULL;

   if (S_ISREG(sb.st_mode))
      return dxvm_open_adrenotools_file(path, hooks);

   if (!S_ISDIR(sb.st_mode))
      return NULL;

   if (name) {
      char *file = NULL;
      if (asprintf(&file, "%s/%s", path, name) < 0)
         return NULL;
      void *handle = dxvm_open_adrenotools_file(file, hooks);
      free(file);
      return handle;
   }

   static const char *names[] = {
      "vulkan.mali.so",
      "vulkan.mali_0.so",
      "vulkan.panfrost.so",
   };
   for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      char *file = NULL;
      if (asprintf(&file, "%s/%s", path, names[i]) < 0)
         continue;
      void *handle = dxvm_open_adrenotools_file(file, hooks);
      free(file);
      if (handle)
         return handle;
   }
   return NULL;
}

static void *
dxvm_open_known_driver(const char *hooks)
{
   static const char *paths[] = {
      "/vendor/lib64/hw/vulkan.mali.so",
      "/vendor/lib64/hw/mt6878/vulkan.mali.so",
      "/vendor/lib64/hw/mt6878/vulkan.mali_0.so",
      "/vendor/lib64/hw/vulkan.mali_0.so",
      "/vendor/lib64/libvulkan_mali.so",
      "/vendor/lib64/hw/vulkan.panfrost.so",
      "/vendor/lib64/libvulkan_panfrost.so",
      "/system/lib64/hw/vulkan.mali.so",
      "/system/lib64/hw/vulkan.panfrost.so",
   };

   /* Always try the isolated adrenotools namespace first: /vendor paths are
    * not in the default app linker namespace. */
   for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
      void *handle = dxvm_open_adrenotools_file(paths[i], hooks);
      if (handle) {
         WLOG("loaded driver via adrenotools %s", paths[i]);
         return handle;
      }
   }

   /* Direct dlopen only for paths permitted by the default namespace. */
   static const char *system_paths[] = {
      "/system/lib64/hw/vulkan.mali.so",
      "/system/lib64/hw/vulkan.panfrost.so",
   };
   for (unsigned i = 0; i < sizeof(system_paths) / sizeof(system_paths[0]); i++) {
      void *handle = dlopen(system_paths[i], RTLD_NOW | RTLD_LOCAL);
      if (handle) {
         WLOG("loaded driver %s", system_paths[i]);
         return handle;
      }
   }
   return NULL;
}

static void *
get_vulkan_handle_icd(void)
{
   char *path = getenv("ADRENOTOOLS_DRIVER_PATH");
   char *name = getenv("ADRENOTOOLS_DRIVER_NAME");
   char *hooks = getenv("ADRENOTOOLS_HOOKS_PATH");
   char *owned_hooks = NULL;

#ifdef __TERMUX__
   if (!hooks && getenv("PREFIX")) {
      if (asprintf(&hooks, "%s/%s", getenv("PREFIX"), "lib") >= 0)
         owned_hooks = hooks;
   }
#endif
   if (!hooks) {
      owned_hooks = dxvm_module_dir();
      hooks = owned_hooks;
   }

   void *handle = NULL;
   if (CHECK_FLAG("USE_VVL"))
      g_intercepted_layer_path = set_layer_paths();

   if (path) {
      WLOG("get_vulkan_handle: hooks=%s, path=%s, name=%s",
           hooks ? hooks : "(null)", path, name ? name : "(null)");
      handle = dxvm_open_env_driver(path, name, hooks);
      if (handle)
         goto out;
      WLOGE("adrenotools path failed, trying direct driver");
      handle = dxvm_open_direct_driver(path, name);
      if (handle)
         goto out;
   }

   handle = dxvm_open_known_driver(hooks);
   if (handle)
      goto out;

   WLOG("get_vulkan_handle: falling back to %s", DEFAULT_VULKAN_PATH);
   handle = dlopen(DEFAULT_VULKAN_PATH, RTLD_NOW | RTLD_LOCAL);

out:
   free(owned_hooks);
   return handle;
}

static void *
get_vulkan_handle(void)
{
   return get_vulkan_handle_icd();
}

static bool
vulkan_library_init(void)
{
   if (vulkan_library_handle)
      return true;

   should_log();

   vulkan_library_handle = get_vulkan_handle();

   if (vulkan_library_handle) {
      dxvm_load_dispatch_from_handle(vulkan_library_handle);
      if (!dispatch_create_instance || !dispatch_get_instance_proc_addr) {
         WLOGE("loaded Vulkan handle has no usable entrypoints");
         return false;
      }
   } else {
      WLOGE("Failed to load vulkan handle: %s", dlerror());
   }

   initialize_cmd_print_masks();

   return vulkan_library_handle ? true : false;
}

static VkResult dxvm_vulkan_init()
{
   VkExtensionProperties props[VK_INSTANCE_EXTENSION_COUNT];
   uint32_t prop_count = VK_INSTANCE_EXTENSION_COUNT;
   VkResult result;

   if (supported_instance_extensions)
      return VK_SUCCESS;

   /* Build provenance marker: lets device logs distinguish this patched
    * wrapper from the stock v0.3.4 package. */
   WLOGM("DXVM build tag: %s", "v" DXVM_BRAND_VERSION);

   if (!vulkan_library_init())
      return VK_ERROR_INCOMPATIBLE_DRIVER;

   dxvm_ahb_diag_init();

   result = enumerate_instance_extension_properties(NULL, &prop_count, props);
   if (result != VK_SUCCESS)
      return result;

   supported_instance_extensions = malloc(sizeof(*supported_instance_extensions));
   if (!supported_instance_extensions)
      return VK_ERROR_OUT_OF_HOST_MEMORY;

   *supported_instance_extensions = dxvm_instance_extensions;

   for(int i = 0; i < prop_count; i++) {
      int idx;
      for (idx = 0; idx < VK_INSTANCE_EXTENSION_COUNT; idx++) {
         if (strcmp(vk_instance_extensions[idx].extensionName,
                    props[i].extensionName) == 0)
            break;
      }

      if (idx >= VK_INSTANCE_EXTENSION_COUNT)
         continue;

      supported_instance_extensions->extensions[idx] = true;
   }

   /* Block extensions that don't work. */
   supported_instance_extensions->EXT_debug_utils = false;
   supported_instance_extensions->EXT_debug_report = false;
   supported_instance_extensions->KHR_device_group_creation = false;

   return VK_SUCCESS;
}

DXVM_EnumerateInstanceVersion(uint32_t* pApiVersion)
{
   if (!vulkan_library_init())
      return vk_error(NULL, VK_ERROR_INCOMPATIBLE_DRIVER);

   return enumerate_instance_version(pApiVersion);
}

DXVM_EnumerateInstanceExtensionProperties(const char* pLayerName,
                                             uint32_t* pPropertyCount,
                                             VkExtensionProperties* pProperties)
{
   VkResult result;

   result = dxvm_vulkan_init();
   if (result != VK_SUCCESS)
      return vk_error(NULL, result);

   /* Mesa's shared helper applies vk_android_allowed_instance_extensions when
    * ANDROID_STRICT is set.  That table is meant for native Android clients and
    * must not hide Win32 WSI from WineVulkan: DXVK enables VK_KHR_win32_surface
    * unconditionally, and winevulkan rejects vkCreateInstance if the host ICD
    * did not advertise it.  DXVM deliberately reports everything it supports. */
   VK_OUTARRAY_MAKE_TYPED(VkExtensionProperties, out, pProperties, pPropertyCount);
   bool has_win32 = false;
   bool has_xlib = false;
   for (int i = 0; i < VK_INSTANCE_EXTENSION_COUNT; i++) {
      if (!supported_instance_extensions->extensions[i])
         continue;

      /* Hidden even if the underlying Mali driver reports them: older Windows
       * Vulkan loaders bundled with WineVulkan reject these at CreateInstance. */
      if (strcmp(vk_instance_extensions[i].extensionName,
                 "VK_EXT_surface_maintenance1") == 0 ||
          strcmp(vk_instance_extensions[i].extensionName,
                 "VK_KHR_surface_protected_capabilities") == 0)
         continue;

      if (strcmp(vk_instance_extensions[i].extensionName,
                 "VK_KHR_win32_surface") == 0)
         has_win32 = true;
      if (strcmp(vk_instance_extensions[i].extensionName,
                 "VK_KHR_xlib_surface") == 0)
         has_xlib = true;

      vk_outarray_append_typed(VkExtensionProperties, &out, prop) {
         *prop = vk_instance_extensions[i];
      }
   }

   /* Force Win32 WSI regardless of what the Android ICD table says. */
   if (!has_win32) {
      vk_outarray_append_typed(VkExtensionProperties, &out, prop) {
         *prop = (VkExtensionProperties){ .extensionName = "VK_KHR_win32_surface",
                                          .specVersion = 6 };
      }
   }

   /* WineVulkan needs the host XLIB surface even though the Windows app only
    * asks for Win32 surface. */
   if (!has_xlib) {
      vk_outarray_append_typed(VkExtensionProperties, &out, prop) {
         *prop = (VkExtensionProperties){ .extensionName = "VK_KHR_xlib_surface",
                                          .specVersion = 6 };
      }
   }

   return vk_outarray_status(&out);
}

static inline void
set_dxvm_required_extensions(const struct vk_instance *instance,
                                uint32_t *enable_extension_count,
                                const char **enable_extensions)
{
   uint32_t count = *enable_extension_count;
#define REQUIRED_EXTENSION(name) \
   assert (count < VK_INSTANCE_EXTENSION_COUNT); \
   if (!instance->enabled_extensions.name && \
       supported_instance_extensions->name) { \
      enable_extensions[count++] = "VK_" #name; \
   }
   REQUIRED_EXTENSION(KHR_get_physical_device_properties2);
   REQUIRED_EXTENSION(KHR_external_fence_capabilities);
   REQUIRED_EXTENSION(KHR_external_memory_capabilities);
   REQUIRED_EXTENSION(KHR_external_semaphore_capabilities);
#undef REQUIRED_EXTENSION
   *enable_extension_count = count;
}


static void dxvm_register_internal_log_callback(struct dxvm_instance *instance)
{
    struct vk_debug_utils_messenger *messenger =
       vk_alloc(&instance->vk.alloc, sizeof(*messenger), 8,
                VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);
    if (!messenger)
       return;

    vk_object_base_instance_init(&instance->vk, &messenger->base,
                                 VK_OBJECT_TYPE_DEBUG_UTILS_MESSENGER_EXT);

    // We want to receive all messages
    messenger->severity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger->type = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger->callback = dxvm_debug_callback;
    messenger->data = NULL;
   //  mtx_lock(&instance->vk.debug_utils.callbacks_mutex);
    list_addtail(&messenger->link, &instance->vk.debug_utils.callbacks);
   //  mtx_unlock(&instance->vk.debug_utils.callbacks_mutex);
    instance->internal_debug_messenger = messenger;
}

/* Decide the WSI path once per instance.  Mesa software WSI is the default:
 * the native AHardwareBuffer/DRI3 present path intermittently freezes the
 * display on the loading frame under DXVK 3.1.1 (frames keep being drawn
 * and presented successfully, but the screen never updates; DXVM_WSI_AHB=0
 * gave 5/5 normal sessions on device).  DXVM_WSI_AHB=1 opts back into the
 * faster native AHB path.  DXVM_WSI_DMABUF=1 opts into the standard Mesa DRM
 * WSI dma-buf path and wins when both hardware options are set. */
static void
dxvm_apply_wsi_env(struct dxvm_instance *instance)
{
   const char *dmabuf = getenv("DXVM_WSI_DMABUF");
   const char *ahb = getenv("DXVM_WSI_AHB");

   if (dmabuf && strcmp(dmabuf, "1") == 0) {
      if (ahb && strcmp(ahb, "1") == 0)
         WLOGE("DXVM_WSI_DMABUF=1 overrides DXVM_WSI_AHB=1; using DRM WSI dma-buf path");
      /* wsi->sw is checked before wants_ahardware_buffer, so a leftover
       * MESA_VK_WSI_DEBUG=sw would silently override the forced DRM path. */
      const char *wsi_debug = getenv("MESA_VK_WSI_DEBUG");
      if (wsi_debug) {
         WLOGE("DXVM_WSI_DMABUF=1 overriding MESA_VK_WSI_DEBUG=%s", wsi_debug);
         unsetenv("MESA_VK_WSI_DEBUG");
      }
      instance->force_dmabuf = true;
      WLOGM("DXVM_WSI_DMABUF=1: requiring standard DRM WSI dma-buf path");
      return;
   }

   if (dmabuf)
      WLOGE("DXVM_WSI_DMABUF=%s ignored (expected 0 or 1); probing capabilities", dmabuf);

   if (ahb && strcmp(ahb, "1") == 0) {
      /* wsi->sw is checked before wants_ahardware_buffer, so a leftover
       * MESA_VK_WSI_DEBUG=sw would silently override the forced AHB path. */
      const char *wsi_debug = getenv("MESA_VK_WSI_DEBUG");
      if (wsi_debug) {
         WLOGE("DXVM_WSI_AHB=1 overriding MESA_VK_WSI_DEBUG=%s", wsi_debug);
         unsetenv("MESA_VK_WSI_DEBUG");
      }
      instance->force_ahb = true;
      WLOGM("DXVM_WSI_AHB=1: requiring native AHardwareBuffer WSI");
      return;
   }

   if (!ahb || strcmp(ahb, "0") == 0) {
      /* Manual SW selection retained from v0.1. */
      const int overwrite = 0; /* never clobber an operator's own setting */
      setenv("MESA_VK_WSI_DEBUG", "sw", overwrite);
      if (!ahb)
         WLOGM("DXVM_WSI_AHB unset: defaulting to Mesa software WSI (AHB present path can freeze; DXVM_WSI_AHB=1 opts into native AHB)");
      else
         WLOGM("DXVM_WSI_AHB=0: using Mesa software WSI");
      return;
   }

   WLOGE("DXVM_WSI_AHB=%s ignored (expected 0 or 1); probing capabilities", ahb);
}

DXVM_CreateInstance(const VkInstanceCreateInfo *pCreateInfo,
                       const VkAllocationCallbacks *pAllocator,
                       VkInstance *pInstance)
{
   const char *dxvm_enable_extensions[VK_INSTANCE_EXTENSION_COUNT];
   uint32_t dxvm_enable_extension_count = 0;
   VkApplicationInfo dxvm_application_info = {};
   VkInstanceCreateInfo dxvm_create_info = *pCreateInfo;
   struct vk_instance_dispatch_table dispatch_table;
   struct dxvm_instance *instance;
   VkResult result;

   result = dxvm_vulkan_init();
   if (result != VK_SUCCESS)
      return vk_error(NULL, result);

   instance = vk_zalloc2(vk_default_allocator(), pAllocator, sizeof(*instance),
                         8, VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);
   if (!instance)
      return vk_error(NULL, VK_ERROR_OUT_OF_HOST_MEMORY);

   dxvm_apply_wsi_env(instance);

   vk_instance_dispatch_table_from_entrypoints(
      &dispatch_table, &dxvm_instance_entrypoints, true);
   vk_instance_dispatch_table_from_entrypoints(
      &dispatch_table, &wsi_instance_entrypoints, false);

   result = vk_instance_init(&instance->vk, supported_instance_extensions,
                             &dispatch_table, pCreateInfo,
                             pAllocator ? pAllocator : vk_default_allocator());

   if (result != VK_SUCCESS) {
      WLOGE("vk_instance_init failed: %d (enabledExtensionCount=%u)",
            result, pCreateInfo->enabledExtensionCount);
      for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++)
         WLOGE("  enabled[%u]: %s", i, pCreateInfo->ppEnabledExtensionNames[i]);
      vk_free2(vk_default_allocator(), pAllocator, instance);
      return vk_error(NULL, result);
   }

   instance->vk.physical_devices.enumerate = enumerate_physical_device;
   instance->vk.physical_devices.destroy = destroy_physical_device;

   for (int idx = 0; idx < pCreateInfo->enabledExtensionCount; idx++) {
      if (dxvm_instance_extensions.extensions[idx])
         continue;

      if (!instance->vk.enabled_extensions.extensions[idx])
         continue;

      dxvm_enable_extensions[dxvm_enable_extension_count++] =
         vk_instance_extensions[idx].extensionName;
   }

   set_dxvm_required_extensions(&instance->vk,
                                   &dxvm_enable_extension_count,
                                   dxvm_enable_extensions);

   if (dxvm_create_info.pApplicationInfo) {
      dxvm_application_info = *dxvm_create_info.pApplicationInfo;
   } else {
      dxvm_application_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
      dxvm_application_info.pApplicationName = "wrapper";
      dxvm_application_info.pEngineName = "wrapper";
   }
   enumerate_instance_version(&dxvm_application_info.apiVersion);
   dxvm_create_info.pApplicationInfo = &dxvm_application_info;
   dxvm_create_info.enabledExtensionCount = dxvm_enable_extension_count;
   dxvm_create_info.ppEnabledExtensionNames = dxvm_enable_extensions;
   
   const char* layers[dxvm_create_info.enabledLayerCount + 1];
   char time_str[20];
   char path[256];
   const char* log_filename[] = { path };
   const char* report_flags[] = { "error", "info", "warn" };
   VkBool32 validate_sync[] = { VK_TRUE };
   VkBool32 printf_enable[] = { VK_TRUE };
   VkBool32 printf_verbose[] = { VK_TRUE };
   VkBool32 validate_best_practices[] = { VK_TRUE };
   VkBool32 validate_best_practices_arm[] = { VK_TRUE };

   const VkLayerSettingEXT layer_setting[] = {
      {
         "VK_LAYER_KHRONOS_validation",
         "log_filename",
         VK_LAYER_SETTING_TYPE_STRING_EXT,
         1,
         log_filename,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "report_flags",
         VK_LAYER_SETTING_TYPE_STRING_EXT,
         3,
         report_flags,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "validate_sync",
         VK_LAYER_SETTING_TYPE_BOOL32_EXT,
         1,
         validate_sync,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "printf_enable",
         VK_LAYER_SETTING_TYPE_BOOL32_EXT,
         1,
         printf_enable,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "printf_verbose",
         VK_LAYER_SETTING_TYPE_BOOL32_EXT,
         1,
         printf_verbose,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "validate_best_practices",
         VK_LAYER_SETTING_TYPE_BOOL32_EXT,
         1,
         validate_best_practices,
      },
      {
         "VK_LAYER_KHRONOS_validation",
         "validate_best_practices_arm",
         VK_LAYER_SETTING_TYPE_BOOL32_EXT,
         1,
         validate_best_practices_arm,
      },
   };

   VkLayerSettingsCreateInfoEXT layer_settings_create_info = {
      VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT, 
      NULL, 
      3,
      layer_setting,
   };

   if (CHECK_FLAG("USE_VVL")) {
      if (!g_intercepted_layer_path) {
         WLOGE("Failed to intercept GraphicsEnv::SetLayerPaths(), cannot load VVL");
         return vk_error(NULL, VK_ERROR_LAYER_NOT_PRESENT);
      }

      uint32_t layerCount;
      _vkEnumerateInstanceLayerProperties(&layerCount, NULL);

      if (layerCount == 0) {
         WLOGE("No layers found, make sure that /data/data/com.winlator.cmod/files/imagefs/usr/lib/libVkLayer_khronos_validation.so exists");
         return vk_error(NULL, VK_ERROR_LAYER_NOT_PRESENT);
      } else {
         VkLayerProperties availableLayers[layerCount];
         _vkEnumerateInstanceLayerProperties(&layerCount, availableLayers);

         WLOGD("Found %d layers in /data/data/com.winlator.cmod/files/imagefs/usr/lib/", layerCount);
         for (int i = 0; i < layerCount; i++) {
            WLOGD("    Layer[%d]: %s", i, availableLayers[i].layerName);
         }
      }

      dxvm_create_info.enabledLayerCount += 1;
      for (int i = 0; i < dxvm_create_info.enabledLayerCount - 1; i++) {
         WLOGD("enabled_layer[%d]: %s", i, dxvm_create_info.ppEnabledLayerNames[i]);
         layers[i] = dxvm_create_info.ppEnabledLayerNames[i];
      }
      layers[dxvm_create_info.enabledLayerCount - 1] = "VK_LAYER_KHRONOS_validation";
      dxvm_create_info.ppEnabledLayerNames = layers;

      get_current_time_string(time_str, sizeof(time_str));
      sprintf(path, "/sdcard/Documents/Wrapper/%s_%s.%s.%d.txt", "vvl", time_str, getprogname(), getpid());
      layer_settings_create_info.pNext = dxvm_create_info.pNext;
      dxvm_create_info.pNext = &layer_settings_create_info;
   }

   result = dispatch_create_instance(&dxvm_create_info, pAllocator,
                            &instance->dispatch_handle);

   if (result != VK_SUCCESS) {
      WLOGE("vkCreateInstance failed, result = %d", result);
      vk_instance_finish(&instance->vk);
      vk_free2(vk_default_allocator(), pAllocator, instance);
      return vk_error(NULL, result);
   }
   vk_instance_dispatch_table_load(&instance->dispatch_table,
                                   dispatch_get_instance_proc_addr,
                                   instance->dispatch_handle);

   dxvm_register_internal_log_callback(instance);

   *pInstance = dxvm_instance_to_handle(instance);

   return VK_SUCCESS;
}

DXVM_DestroyInstance(VkInstance _instance,
                        const VkAllocationCallbacks *pAllocator)
{
   VK_FROM_HANDLE(dxvm_instance, instance, _instance);

   if (instance->internal_debug_messenger) {
        // Lock, remove from list, unlock, then free
        mtx_lock(&instance->vk.debug_utils.callbacks_mutex);
        list_del(&instance->internal_debug_messenger->link);
        mtx_unlock(&instance->vk.debug_utils.callbacks_mutex);

        vk_free(&instance->vk.alloc, instance->internal_debug_messenger);
        instance->internal_debug_messenger = NULL;
    }

   instance->dispatch_table.DestroyInstance(instance->dispatch_handle,
                                            pAllocator);
}

DXVM_GetInstanceProcAddr(VkInstance _instance,
                            const char *pName)
{

   VK_FROM_HANDLE(dxvm_instance, instance, _instance);
   return vk_instance_get_proc_addr(&instance->vk,
                                    &dxvm_instance_entrypoints,
                                    pName);
}

PUBLIC VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr(VkInstance instance,
                          const char *pName);


PUBLIC VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr(VkInstance instance,
                          const char *pName)
{
   return dxvm_GetInstanceProcAddr(instance, pName);
}

/* Mesa's ICD loader queries layer properties through the ICD. DXVM does not
 * implement layers itself (the loader does), so report none. */
VKAPI_ATTR VkResult VKAPI_CALL
dxvm_EnumerateInstanceLayerProperties(uint32_t *pPropertyCount,
                                     VkLayerProperties *pProperties)
{
   if (!pProperties) {
      *pPropertyCount = 0;
      return VK_SUCCESS;
   }
   return *pPropertyCount == 0 ? VK_SUCCESS : VK_INCOMPLETE;
}
