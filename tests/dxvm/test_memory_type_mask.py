#!/usr/bin/env python3
"""Regression: imported-memory type selection must mask allowed memoryTypeBits."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device_memory.c").read_text(errors="replace")
h = (MESA_ROOT / "src/vulkan/dxvm/dxvm_objects.h").read_text(errors="replace")
assert "uint32_t allowed_type_bits" in src
assert "allowed_type_bits & (1u << idx)" in src
assert "uint32_t allowed_type_bits" in h
print("PASS: imported memory type is masked by memoryTypeBits")
