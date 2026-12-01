#!/usr/bin/env python3
"""Diagnostic switch: DXVM_NO_LOGICOP=1 must make logicOp match original wrapper."""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")
assert 'logicOp = !CHECK_FLAG("DXVM_NO_LOGICOP")' in src
assert 'if (!CHECK_FLAG("DXVM_NO_LOGICOP")) DXVM_SPOOF_CORE(logicOp)' in src
print("PASS: logicOp diagnostic switch present")
