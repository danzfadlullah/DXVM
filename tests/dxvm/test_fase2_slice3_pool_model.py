#!/usr/bin/env python3
"""Fase 2 Slice 3: emulated push pools use the DXVM pool model.

Break caught: the push-descriptor emulator tracked its one-set pools in a
separate handle-only list (dxvm_buffer_descriptor_pool nodes) with its own
drain, duplicating the slice-1 dxvm_descriptor_pool tracking. Slice 3 makes
the emulator retire pools through the same DXVM pool objects: the tracked
object is linked into the device retire list, and draining forgets the
object (plus downstream destroy except on PanVK, where the explicit
destroy stays skipped). The handle-only node type stays for per-buffer
staging pools, which are a different mechanism.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
objects_h = (ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
objects_c = (ROOT / "src/vulkan/dxvm/dxvm_objects.c").read_text(errors="replace")
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

assert "struct list_head retire_link;" in objects_h, "pool retire link missing"
assert "bool in_push_list;" in objects_h, "pool push-list membership flag missing"

emulator_start = device_c.index("dxvm_emulated_CmdPushDescriptorSetKHR(VkCommandBuffer")
emulator_end = device_c.index("dxvm_emulated_CmdBindIndexBuffer2", emulator_start)
emulator = device_c[emulator_start:emulator_end]
assert "get_dxvm_descriptor_pool" in emulator or "_mesa_hash_table_u64_search(device->descriptor_pool_map" in emulator, (
    "emulator does not look up the tracked pool object"
)
assert "list_addtail(&wpool->retire_link, dxvm_push_pool_list(device))" in emulator, (
    "emulator does not retire the tracked pool object"
)
assert "dxvm_buffer_descriptor_pool *node" not in emulator, (
    "emulator still allocates handle-only pool nodes"
)

drain_start = objects_c.index("dxvm_free_push_pools")
drain_end = objects_c.index("dxvm_drain_push_pools", drain_start)
drain = objects_c[drain_start:drain_end]
assert "struct dxvm_descriptor_pool, retire_link" in drain, "drain does not walk tracked pool objects"
assert "DXVM_DRIVER_PANVK" in drain, "PanVK pool teardown gate lost"

print("PASS: push pools retire through DXVM pool objects (Fase 2 slice 3)")
