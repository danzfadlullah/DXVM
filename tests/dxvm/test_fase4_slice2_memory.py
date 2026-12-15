#!/usr/bin/env python3
"""Fase 4 Slice 2: device memory objects embed the Mesa base on both paths.

Break caught: dxvm_device_memory embedded no Mesa base, and the fallback
allocation path (plain downstream AllocateMemory) created NO tracking
object at all, so fallback memories were invisible to DXVM bookkeeping
(FreeMemory/MapMemory had to special-case them). Slice 2 embeds
vk_device_memory (initialized via vk_device_memory_create from the
original allocate info) and records a tracking object for BOTH the
map_memory_placed emulation path and the downstream fallback path.
The placed-emulation decision logic itself must not change.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
mem_c = (ROOT / "src/vulkan/dxvm/dxvm_device_memory.c").read_text(errors="replace")

assert "struct vk_device_memory vk;" in objects_h, "Mesa memory base not embedded"
assert "struct dxvm_device_memory {" in objects_h
assert "vk_device_memory_create(&device->vk" in mem_c, "tracking create does not init the Mesa base"
assert "VkMemoryAllocateInfo" in mem_c

# Both paths must end with a tracked object: the emulated path registers in
# device_memory_list via dxvm_device_memory_create; the fallback path must
# now do the same instead of returning a bare downstream handle.
fallback_start = mem_c.index("fallback:")
fallback = mem_c[fallback_start:fallback_start + 6000]
assert "dxvm_device_memory_create" in fallback, "fallback path still lacks a tracking object"

for gate in ("memoryMapPlaced", "EXT_map_memory_placed",
             "VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT", "MEMORY_DEDICATED_ALLOCATE_INFO"):
    assert gate in mem_c, f"placed-emulation gate '{gate}' lost"

print("PASS: device memory embeds Mesa base and both allocate paths track objects (Fase 4 slice 2)")
