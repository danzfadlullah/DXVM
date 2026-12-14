#!/usr/bin/env python3
"""Fase 2 Slice 4: descriptor sets are tracked DXVM objects; compat stays native.

Break caught: allocated VkDescriptorSet handles were bare downstream handles,
so the DXVM update/bindflush compat logic had nothing DXVM-owned to attach
to. Slice 4 tracks sets as dxvm_descriptor_set objects keyed by the
downstream handle (recorded in an own DXVM_AllocateDescriptorSets, forgotten
on free/reset-pool paths), while the compat logic itself stays in place:
renumbering and null-descriptor substitution in DXVM_UpdateDescriptorSets,
UBO tracking/flush in the bind shim, with the flush still gated non-PanVK.
App-visible handles are unchanged.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
gen = (ROOT / "src/vulkan/dxvm/vk_dxvm_trampolines_gen.py").read_text(errors="replace")

assert "struct dxvm_descriptor_set {" in objects_h, "dxvm_descriptor_set missing"
assert "descriptor_set_map" in objects_h, "device set map missing"
assert "dxvm_descriptor_set_create(struct dxvm_device *device" in objects_c, "set tracking create missing"
assert "DXVM_AllocateDescriptorSets(VkDevice device" in device_c, "own AllocateDescriptorSets missing"
assert "dxvm_descriptor_set_create(wdev" in device_c, "allocate does not record sets"
assert "'AllocateDescriptorSets'" in gen, "AllocateDescriptorSets not in SKIP_WRAPPERS"

compat = (ROOT / "src/vulkan/dxvm/dxvm_compat.c").read_text(errors="replace")
assert "DXVM_UpdateDescriptorSets(VkDevice device" in compat
assert "dxvm_ensure_null_descriptors" in compat, "null-descriptor substitution lost"

flush_start = device_c.index("dxvm_emulated_CmdBindDescriptorSets2")
flush_block = device_c[flush_start:flush_start + 4000]
assert "DXVM_DRIVER_PANVK" in flush_block, "bindflush PanVK gate lost"

print("PASS: descriptor sets tracked as DXVM objects; update/bindflush compat preserved (Fase 2 slice 4)")
