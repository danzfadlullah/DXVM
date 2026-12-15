#!/usr/bin/env python3
"""Regression: the push emulator must not create pools under resource_mutex.

Break caught: DX12-on-Mali deadlocked deterministically at
sim_phase5_clear_uav_buf. dxvm_emulated_CmdPushDescriptorSetKHR held
device->resource_mutex while calling CreateDescriptorPool; since Fase 2
slice 1 that create records a tracking object which takes the same
non-recursive mutex -> self-deadlock. Fix: never hold resource_mutex
across create/allocate calls in the emulator; look up the tracked pool
first (getter locks internally), lock only around the retire insert.
(The earlier dxvm_compat null-descriptor change that shipped in the
same fix made the loader reject the ICD entirely on device, so it was
reverted; this test covers the emulator path only.)
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
device_c = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

emu_start = device_c.index("dxvm_emulated_CmdPushDescriptorSetKHR(VkCommandBuffer")
emu_end = device_c.index("dxvm_emulated_CmdBindIndexBuffer2", emu_start)
emu = device_c[emu_start:emu_end]

create_pos = emu.index("WCHECK(CreateDescriptorPool")
lock_positions = [i for i in range(len(emu)) if emu.startswith("simple_mtx_lock(&device->resource_mutex)", i)]
for lock_pos in lock_positions:
    unlock_pos = emu.index("simple_mtx_unlock(&device->resource_mutex)", lock_pos)
    assert not (lock_pos < create_pos < unlock_pos), (
        "push emulator still creates a descriptor pool while holding resource_mutex (deadlock)"
    )

print("PASS: push emulator never creates pools under resource_mutex (deadlock fixed)")
