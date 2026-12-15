#!/usr/bin/env python3
"""Regression: no DXVM entrypoint may create tracked objects under resource_mutex.

Break caught: DX12-on-Mali deadlocked deterministically at
sim_phase5_clear_uav_buf. The push-descriptor emulator held
device->resource_mutex while calling CreateDescriptorPool; since Fase 2
slice 1 that create records a tracking object which takes the same
non-recursive mutex -> self-deadlock. dxvm_ensure_null_descriptors had
the same pattern (lock, then CreateBuffer/AllocateMemory which now also
record tracking objects). Fix: never hold resource_mutex across any
Create*/Allocate* call; lock only around the hash/list insert itself.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
compat_c = (ROOT / "src/vulkan/dxvm/dxvm_compat.c").read_text(errors="replace")

emu_start = device_c.index("dxvm_emulated_CmdPushDescriptorSetKHR(VkCommandBuffer")
emu_end = device_c.index("dxvm_emulated_CmdBindIndexBuffer2", emu_start)
emu = device_c[emu_start:emu_end]
create_pos = emu.index("WCHECK(CreateDescriptorPool")
lock_pos = emu.index("simple_mtx_lock(&device->resource_mutex)")
unlock_pos = emu.index("simple_mtx_unlock(&device->resource_mutex)", lock_pos)
assert not (lock_pos < create_pos < unlock_pos), (
    "push emulator still creates a descriptor pool while holding resource_mutex (deadlock)"
)

null_start = compat_c.index("dxvm_ensure_null_descriptors(struct dxvm_device *device)")
null_end = compat_c.index("DXVM_UpdateDescriptorSets", null_start)
null_fn = compat_c[null_start:null_end]
lock_pos = null_fn.index("simple_mtx_lock(&device->resource_mutex)")
create_pos = null_fn.index("CHECK(CreateBuffer")
unlock_pos = null_fn.index("simple_mtx_unlock(&device->resource_mutex)", lock_pos)
# creation calls must happen before the lock (or the lock must be re-taken after)
assert not (lock_pos < create_pos < unlock_pos), (
    "null-descriptor creation still runs under resource_mutex (deadlock)"
)

print("PASS: no tracked-object creation runs under resource_mutex (deadlock fixed)")
