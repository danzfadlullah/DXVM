#!/usr/bin/env python3
"""Fase 2 Slice 1: descriptor pools are tracked as DXVM objects.

Break caught: VkDescriptorPool handles were bare downstream handles with no
DXVM-side object, so later phases (native pool model for push descriptors)
have nothing to attach state to. Slice 1 formalizes the existing tracking:
DXVM_CreateDescriptorPool records a dxvm_descriptor_pool object keyed by the
downstream handle, and a new own DXVM_DestroyDescriptorPool removes it and
forwards the destroy. App-visible handle semantics must not change.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
trampolines_gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_descriptor_pool {" in objects_h, "dxvm_descriptor_pool object missing from dxvm_objects.h"
assert "descriptor_pool_map" in objects_h, "device descriptor_pool_map missing"
assert "MAKE_CREATE_FUNCTION(dxvm_descriptor_pool, VkDescriptorPool, descriptor_pool_map" in objects_c, (
    "dxvm_descriptor_pool create/get/destroy registry functions missing"
)
assert "dxvm_descriptor_pool_create(wdev" in device_c, "DXVM_CreateDescriptorPool does not record the pool object"
assert "DXVM_DestroyDescriptorPool(VkDevice device" in device_c, "own DXVM_DestroyDescriptorPool missing"
assert "dxvm_descriptor_pool_destroy" in device_c, "DXVM_DestroyDescriptorPool does not forget the tracked object"
assert "'DestroyDescriptorPool'" in trampolines_gen, "DestroyDescriptorPool not in SKIP_WRAPPERS (own impl required)"

print("PASS: descriptor pools are formalized as tracked DXVM objects (Fase 2 slice 1)")
