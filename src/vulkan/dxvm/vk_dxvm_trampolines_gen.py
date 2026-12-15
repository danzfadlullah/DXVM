# coding=utf-8
COPYRIGHT = """\
/*
 * Copyright 2020 Intel Corporation
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sub license, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial portions
 * of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 * OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT.
 * IN NO EVENT SHALL VMWARE AND/OR ITS SUPPLIERS BE LIABLE FOR
 * ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 * SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
"""

import argparse
import os

from mako.template import Template

# Mesa-local imports must be declared in meson variable
# '{file_without_suffix}_depend_files'.
from vk_entrypoints import get_entrypoints_from_xml
import vk_entrypoints

TEMPLATE_H = Template(COPYRIGHT + """\
/* This file generated from ${filename}, don't edit directly. */

#ifndef DXVM_TRAMPOLINES_H
#define DXVM_TRAMPOLINES_H

#include "vk_dispatch_table.h"
#include "dxvm_checks.h"

#ifdef __cplusplus
extern "C" {
#endif

extern struct vk_physical_device_entrypoint_table dxvm_physical_device_trampolines;
extern struct vk_device_entrypoint_table dxvm_device_trampolines;

struct dxvm_entry_masks {
    uint64_t f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15;
};

extern struct dxvm_entry_masks dxvm_printer_masks;

#ifdef __cplusplus
extern int __dxvm_commands;
#else
_Atomic extern int __dxvm_commands;
#endif

% for e in entrypoints:
% if e.alias:
<% continue %>
% endif
% if e.guard is not None:
#ifdef ${e.guard}
% endif
#define VK_ID_${e.name} ${e.id}
#define IS_VK_ID_${e.name}_ON(masks) (((masks).f${e.id // 64} & (1ULL << (${e.id % 64}))) != 0)
#define SET_VK_ID_${e.name}_ON(masks) (masks).f${e.id // 64} |= (1ULL << (${e.id % 64}))
#define VK_ID_${e.name}_BIT (1ULL << (${e.id % 64}))
#define VK_ID_${e.name}_IDX (${e.id // 64})

#define PRINT_${e.name} IS_VK_ID_${e.name}_ON(dxvm_printer_masks)
#define TRY_${e.name}(TRUE, FALSE) TRUE
#define has_device_dxvm_${e.name}(...) (dxvm_device_entrypoints.${e.name})
#define has_physical_device_dxvm_${e.name}(...) (dxvm_physical_device_entrypoints.${e.name})
#define name_of_dxvm_${e.name}(...) "dxvm_${e.name}"

#define WRAPPED_${e.name} ${"\\n".join([line + " \\\\" for line in e.wrap().split("\\n")])}

#define RETURN_${e.name} VKAPI_ATTR ${e.return_type} VKAPI_CALL
#define DXVM_NAME_${e.name}(...) ${e.name}
#define DXVM_${e.name}(...) \\\\\n
static RETURN_${e.name} __dxvm_${e.name}(__VA_ARGS__); \\\\\n
WRAPPED_${e.name} \\\\\n
static RETURN_${e.name} __dxvm_${e.name}(__VA_ARGS__)

void print_input_params_${e.name}(${e.decl_params()}, int cmd_id);
void print_output_params_${e.name}(${e.decl_params()},${' VkResult result,' if e.return_type == 'VkResult' else ''} int cmd_id);

% if e.guard is not None:
#else
#define TRY_${e.name}(TRUE, FALSE) FALSE
#endif
% endif
% endfor

#define NOOP

#define UNROLL_ENTRY_POINTS(FUNC) \\
% for e in entrypoints:
% if e.alias:
<% continue %>
% endif
TRY_${e.name}(FUNC(${e.name}), NOOP); \\
% endfor

#include "dxvm_print_stubs.h"

#define VK_ALLOC2(device, type, size) (device ? \
    ((type *) vk_zalloc(&((struct dxvm_device*) device)->vk.alloc, size, alignof(type), VK_SYSTEM_ALLOCATION_SCOPE_COMMAND)) : \
    ((type *) malloc(size)) )

#define VK_ALLOC(device, type) VK_ALLOC2(device, type, sizeof(type))

#ifdef __cplusplus
}
#endif

#endif /* DXVM_TRAMPOLINES_H */
""")


# Entrypoints whose exported wrapper is defined by hand in the DXVM sources.
SKIP_WRAPPERS = {
    'AllocateCommandBuffers', 'AllocateMemory', 'BindBufferMemory', 'BindBufferMemory2', 'CmdBeginRendering', 'CmdBindDescriptorBufferEmbeddedSamplers2EXT', 'CmdBindDescriptorSets2KHR', 'CmdBindIndexBuffer2KHR', 'CmdClearDepthStencilImage', 'CmdCopyBuffer', 'CmdCopyBuffer2', 'CmdCopyBufferToImage', 'CmdCopyBufferToImage2', 'CmdUpdateBuffer', 'CmdExecuteCommands', 'CmdPipelineBarrier', 'CmdPipelineBarrier2', 'CmdPushConstants', 'CmdPushConstants2KHR', 'CmdPushDescriptorSet2KHR', 'CmdPushDescriptorSetWithTemplate2KHR', 'CmdSetDescriptorBufferOffsets2EXT', 'CmdSetViewport', 'CmdSetViewportWithCount', 'CreateBuffer', 'CreateCommandPool', 'CreateComputePipelines', 'CreateDevice', 'CreateDescriptorPool', 'DestroyDescriptorPool', 'CreateDescriptorSetLayout', 'DestroyDescriptorSetLayout', 'AllocateDescriptorSets', 'FreeDescriptorSets', 'ResetDescriptorPool', 'CreateGraphicsPipelines', 'CreateImage', 'CreateImageView', 'CreateInstance', 'CreateRenderPass', 'CreateRenderPass2', 'CreateShaderModule', 'DestroyShaderModule', 'CreatePipelineCache', 'DestroyPipelineCache', 'GetPipelineCacheData', 'MergePipelineCaches', 'DestroyPipeline', 'CreateQueryPool', 'DestroyQueryPool', 'CreateEvent', 'DestroyEvent', 'GetQueryPoolResults', 'CmdBeginQuery', 'CmdEndQuery', 'CmdResetQueryPool', 'CmdWriteTimestamp', 'CmdCopyQueryPoolResults', 'GetEventStatus', 'DestroyBuffer', 'DestroyCommandPool', 'DestroyDevice', 'DestroyImage', 'DestroyInstance', 'EnumerateDeviceExtensionProperties', 'EnumerateInstanceExtensionProperties', 'EnumerateInstanceLayerProperties', 'EnumerateInstanceVersion', 'FreeCommandBuffers', 'FreeMemory', 'GetBufferMemoryRequirements2', 'GetDeviceImageSubresourceLayoutKHR', 'GetDeviceProcAddr', 'GetDeviceQueue', 'GetDeviceQueue2', 'GetImageMemoryRequirements2', 'GetImageSubresourceLayout2KHR', 'GetInstanceProcAddr', 'GetPhysicalDeviceFeatures', 'GetPhysicalDeviceFeatures2', 'GetPhysicalDeviceFormatProperties', 'GetPhysicalDeviceFormatProperties2', 'GetPhysicalDeviceImageFormatProperties', 'GetPhysicalDeviceImageFormatProperties2', 'GetPhysicalDeviceProperties', 'GetPhysicalDeviceProperties2', 'GetPhysicalDeviceExternalSemaphoreProperties', 'GetPhysicalDeviceExternalFenceProperties', 'GetPrivateData', 'GetRenderingAreaGranularityKHR', 'MapMemory2', 'MapMemory2KHR', 'QueueSubmit', 'QueueSubmit2', 'SetPrivateData', 'SignalSemaphore', 'WaitSemaphores', 'GetSemaphoreCounterValue', 'CreateSemaphore', 'DestroySemaphore', 'CreateFence', 'DestroyFence', 'WaitForFences', 'ResetFences', 'GetFenceStatus', 'UnmapMemory', 'UnmapMemory2', 'UnmapMemory2KHR', 'UpdateDescriptorSets',
    # WSI is handled by Mesa's wsi_common entrypoints, never forwarded to the
    # underlying Android driver.
    'CreateXlibSurfaceKHR', 'DestroySurfaceKHR',
    'GetDeviceGroupSurfacePresentModesKHR', 'GetDeviceGroupSurfacePresentModes2EXT',
    'GetPhysicalDeviceSurfaceSupportKHR',
    'GetPhysicalDeviceSurfaceCapabilitiesKHR',
    'GetPhysicalDeviceSurfaceFormatsKHR',
    'GetPhysicalDeviceSurfacePresentModesKHR',
    'GetPhysicalDeviceSurfaceCapabilities2EXT',
    'GetPhysicalDeviceSurfaceCapabilities2KHR',
    'GetPhysicalDeviceSurfaceFormats2KHR',
    'GetPhysicalDeviceSurfacePresentModes2EXT',
    'GetPhysicalDeviceXlibPresentationSupportKHR',
    'CreateSharedSwapchainsKHR', 'CreateSwapchainKHR', 'DestroySwapchainKHR',
    'GetSwapchainImagesKHR', 'AcquireNextImageKHR', 'AcquireNextImage2KHR',
    'QueuePresentKHR', 'GetSwapchainStatusKHR', 'ReleaseSwapchainImagesKHR',
    'GetSwapchainCounterEXT', 'SetSwapchainPresentTimingQueueSizeEXT',
    'GetSwapchainTimingPropertiesEXT', 'GetSwapchainTimeDomainPropertiesEXT',
    'GetPastPresentationTimingEXT',
    # Debug object naming is non-essential and crashes on WSI-created objects.
    'SetDebugUtilsObjectNameEXT',
    # WSI swapchain/surface objects crash when the real ICD destroys them.
    'DestroySwapchainKHR', 'DestroySurfaceKHR',
    # Instrument the WSI present path for D3D8/9 diagnosis.
    'QueuePresentKHR', 'AcquireNextImageKHR',
}

TEMPLATE_C = Template(COPYRIGHT + """\
/* This file generated from ${filename}, don't edit directly. */

#include "dxvm_private.h"
#include "dxvm_entrypoints.h"
#include "dxvm_trampolines.h"
#include "vk_unwrappers.h"
#include "vk_common_entrypoints.h"
#include "wsi_common_entrypoints.h"

_Atomic int __dxvm_commands = 0;

#define VK_PRINT_VkAccelerationStructureVersionInfoKHR(...)
#define VK_PRINT_VkAccelerationStructureBuildGeometryInfoKHR(...)
#define VK_PRINT_VkCuLaunchInfoNVX(...)
#define VK_PRINT_VkMicromapBuildInfoEXT(...)
#define VK_PRINT_VkMicromapVersionInfoEXT(...)

#define VK_LOG_VkAccelerationStructureVersionInfoKHR(...)
#define VK_LOG_VkAccelerationStructureBuildGeometryInfoKHR(...)
#define VK_LOG_VkCuLaunchInfoNVX(...)
#define VK_LOG_VkMicromapBuildInfoEXT(...)
#define VK_LOG_VkMicromapVersionInfoEXT(...)
                      
% for e in entrypoints:
  % if not e.is_physical_device_entrypoint() or e.alias:
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
${e.trampoline()}
${e.print_input_function()}
${e.print_output_function()}
  % if e.guard is not None:
#endif
  % endif
% endfor

struct vk_physical_device_entrypoint_table dxvm_physical_device_trampolines = {
% for e in entrypoints:
  % if not e.is_physical_device_entrypoint() or e.alias:
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
    .${e.name} = ${e.prefixed_name('dxvm_tramp')},
  % if e.guard is not None:
#endif
  % endif
% endfor
};

% for e in entrypoints:
  % if not e.is_device_entrypoint() or e.alias:
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
${e.trampoline()}
${e.print_input_function()}
${e.print_output_function()}
  % if e.guard is not None:
#endif
  % endif
% endfor

struct vk_device_entrypoint_table dxvm_device_trampolines = {
% for e in entrypoints:
  % if not e.is_device_entrypoint() or e.alias:
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
    .${e.name} = ${e.prefixed_name('dxvm_tramp')},
  % if e.guard is not None:
#endif
  % endif
% endfor
};

/* Exported wrappers.  Mesa's --weak entrypoint generator only declares these;
 * bind the generated trampoline as the static __dxvm_<name> implementation
 * expected by WRAPPED_<name>.  Entrypoints implemented by hand are skipped. */
% for e in entrypoints:
  % if e.alias or e.name in skip_wrappers or not (e.is_physical_device_entrypoint() or e.is_device_entrypoint()):
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
#define __dxvm_${e.name} dxvm_tramp_${e.name}
WRAPPED_${e.name}
#undef __dxvm_${e.name}
  % if e.guard is not None:
#endif
  % endif
% endfor

/* Instance-level entrypoints.  Mesa's common/WISI implementations already
 * do the right thing for our instance object, so forward to them. */
% for e in entrypoints:
  % if e.alias or e.name in skip_wrappers or e.params[0].type != 'VkInstance':
    <% continue %>
  % endif
  % if e.guard is not None:
#ifdef ${e.guard}
  % endif
  % if e.name in ('EnumeratePhysicalDevices', 'EnumeratePhysicalDeviceGroups'):
VKAPI_ATTR ${e.return_type} VKAPI_CALL dxvm_${e.name}(${e.decl_params()}) { return vk_common_${e.name}(${e.call_params()}); }
  % elif e.name.endswith('SurfaceKHR') and (e.name.startswith('Create') or e.name.startswith('Destroy')):
VKAPI_ATTR ${e.return_type} VKAPI_CALL dxvm_${e.name}(${e.decl_params()}) { return wsi_${e.name}(${e.call_params()}); }
  % endif
  % if e.guard is not None:
#endif
  % endif
% endfor

/* Alias entrypoints are intentionally left undefined.  Mesa's dispatch-table
 * compaction maps aliases to the canonical slot, and vkGet*ProcAddr looks up
 * aliases through that slot.  Defining both an alias and its canonical
 * entrypoint trips the dispatch-table assert. */

struct vk_physical_device_dispatch_table dxvm_physical_device_functions = { 0 };
struct vk_device_dispatch_table dxvm_device_functions = { 0 };

""")

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out-c', help='Output C file.')
    parser.add_argument('--out-h', help='Output H file.')
    parser.add_argument('--beta', required=True, help='Enable beta extensions.')
    parser.add_argument('--xml',
                        help='Vulkan API XML file.',
                        required=True,
                        action='append',
                        dest='xml_files')
    args = parser.parse_args()

    entrypoints = get_entrypoints_from_xml(args.xml_files, args.beta)

    # For outputting entrypoints.h we generate a anv_EntryPoint() prototype
    # per entry point.
    try:
        if args.out_h:
            with open(args.out_h, 'w', encoding='utf-8') as f:
                f.write(TEMPLATE_H.render(entrypoints=entrypoints,
                                          filename=os.path.basename(__file__)))
        if args.out_c:
            with open(args.out_c, 'w', encoding='utf-8') as f:
                f.write(TEMPLATE_C.render(entrypoints=entrypoints, 
                                          filename=os.path.basename(__file__), skip_wrappers=SKIP_WRAPPERS))
    except Exception:
        # In the event there's an error, this imports some helpers from mako
        # to print a useful stack trace and prints it, then exits with
        # status 1, if python is run with debug; otherwise it just raises
        # the exception
        if __debug__:
            import sys
            from mako import exceptions
            sys.stderr.write(exceptions.text_error_template().render() + '\n')
            sys.exit(1)
        raise


if __name__ == '__main__':
    main()
