#!/usr/bin/env python3
"""Contract test for DXVM device queue storage, lookup, and cleanup.

Reads the DXVM device sources and asserts that queues are allocated by total
queue count, stored in stable slots, found by queue family, and cleaned up
without use-after-free or double-free.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(errors="replace")


def function_body(text: str, name: str) -> str:
    start = text.index(name + "(")
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError(f"unterminated body for {name}()")


device_c = source("src/vulkan/dxvm/dxvm_device.c")
objects_h = source("src/vulkan/dxvm/dxvm_objects.h")
private_h = source("src/vulkan/dxvm/dxvm_private.h")

# Queue allocation and slot storage.
assert "total_queue_count" in device_c, "queue creation lacks total queue count"
assert "device->queueCount = total_queue_count" in device_c, \
    "device->queueCount is not the total queue count"
assert "device->queues == NULL" in device_c or "!device->queues" in device_c, \
    "device->queues allocation is not NULL-checked"
assert "device->queues[i] = queue" not in device_c, \
    "queue wrappers are still stored by create-info index"

# Family-based lookup.
assert "dxvm_device_find_queue" in objects_h, "find helper not declared"
assert "dxvm_device_find_queue" in device_c, "find helper not implemented"
assert "queue->vk.queue_family_index" in device_c, \
    "find helper does not match queue family index"
assert "device->queues[graphics_queue_idx]" not in device_c, \
    "graphics queue still indexed by queue family"

# Array cleanup.
assert "device->queues" in device_c
assert "vk_free(&device->vk.alloc, device->queues)" in device_c or \
    "vk_free2(&device->vk.alloc, pAllocator, device->queues)" in device_c, \
    "device->queues is never freed"

# vk_queue_init failure cleanup.
create_body = function_body(device_c, "dxvm_create_device_queue")
assert "list_del(&queue->vk.link)" in create_body, \
    "failed queue is not unlinked from device->vk.queues"
assert "simple_mtx_destroy(&queue->vk.lock)" in create_body, \
    "failed queue lock is not destroyed"
assert "vk_object_base_finish(&queue->vk.base)" in create_body, \
    "failed queue object base is not finished"
assert "vk_queue_finish" not in create_body, \
    "failed queue must not go through vk_queue_finish"

# Dynamic queue family discovery.
assert "VkQueueFamilyProperties queueFamilies[32]" not in private_h, \
    "fixed 32-entry queue family array still in dxvm_private.h"
family_body = function_body(device_c, "FindGraphicsComputeQueueFamilies")
assert "GetPhysicalDeviceQueueFamilyProperties" in family_body
assert "vk_zalloc" in family_body or "malloc" in family_body, \
    "queue family properties are not dynamically allocated"
assert "vk_free" in family_body or "free" in family_body, \
    "queue family properties are not freed"

# Dead compute-queue helpers are removed.
assert "GetQueueForCompute" not in device_c
assert "FindComputeQueueFamilies" not in device_c
assert "static int compute_index" not in device_c
assert "VkQueueFamilyProperties queueFamilies[32]" not in device_c

# A discovered graphics/compute family that was not created must not leave a
# NULL graphics_queue that the legacy BCn compute path can dereference.
assert "device->graphics_queue_idx = (uint32_t) -1" in device_c, \
    "missing graphics queue does not invalidate graphics_queue_idx"
assert "_device->graphics_queue != NULL" in device_c, \
    "legacy BCn compute path does not guard against a missing graphics queue"

# The sentinel must be installed before the family search, so a device with no
# matching family never keeps the zero-initialized index.
create_device_body = function_body(device_c, "DXVM_CreateDevice")
sentinel_at = create_device_body.index("device->graphics_queue_idx = (uint32_t) -1")
find_at = create_device_body.index("dxvm_device_find_queue")
assert sentinel_at < find_at, \
    "graphics_queue_idx sentinel is not set before queue lookup"

# The queue resource mutex is DXVM-owned and must be destroyed with the queue.
assert "simple_mtx_destroy(&dqueue->resource_mutex)" in device_c, \
    "queue resource_mutex is never destroyed"

print("PASS: DXVM queue audit contract holds")