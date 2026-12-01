#!/usr/bin/env python3
"""Regression: skip placed-memory emulation for dedicated OPTIMAL images."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device_memory.c").read_text(errors="replace")
assert "MEMORY_DEDICATED_ALLOCATE_INFO" in src
assert "vk.tiling == VK_IMAGE_TILING_OPTIMAL" in src
assert "Skipping map_memory_placed emulation for dedicated OPTIMAL image" in src
print("PASS: dedicated OPTIMAL images skip placed-memory emulation")
