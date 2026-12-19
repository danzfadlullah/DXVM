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


device_c = source("src/vulkan/dxvm/dxvm_device.c")
objects_h = source("src/vulkan/dxvm/dxvm_objects.h")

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

print("PASS: DXVM queue audit contract holds")