#!/usr/bin/env python3
"""Diagnostic: DXVM_NO_BUFFER_STORAGE=1 keeps original buffer usage."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")
assert 'if (!CHECK_FLAG("DXVM_NO_BUFFER_STORAGE"))' in src
assert "_pCreateInfo.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT" in src
print("PASS: buffer-storage diagnostic switch present")
