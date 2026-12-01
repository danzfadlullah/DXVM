#!/usr/bin/env python3
"""Regression: clip/cull lowering must really be compiled into the wrapper.

Break caught: advertising shaderClipDistance/CullDistance without the Mali
pass makes DXVK emit raw BuiltIn ClipDistance SPIR-V that Mali discards. This
test checks the declared pass, the linked static library symbol, and the actual
compile command for spirv_edit.cpp.
"""
from pathlib import Path
import json
import subprocess

MESA_ROOT = Path(__file__).resolve().parents[2]
BUILD = MESA_ROOT / "build-dxvm-android"

edit = (MESA_ROOT / "src/vulkan/dxvm/spirv_edit.cpp").read_text(errors="replace")
header = (MESA_ROOT / "src/vulkan/dxvm/include/spirv-tools/spirv-tools/optimizer.hpp").read_text(errors="replace")

assert "optimizer.RegisterPass(spvtools::CreateRemoveClipCullDistPass());" in edit, \
    "spirv_edit.cpp must register the Mali clip/cull lowering pass"
assert "Optimizer::PassToken CreateRemoveClipCullDistPass();" in header, \
    "SPIRV-Tools optimizer header must declare CreateRemoveClipCullDistPass"

lib = MESA_ROOT / "src/vulkan/dxvm/lib/libSPIRV-Tools-opt.a"
symbols = subprocess.run(["nm", "-C", str(lib)], capture_output=True, text=True, check=True).stdout
assert "CreateRemoveClipCullDistPass" in symbols, \
    "linked libSPIRV-Tools-opt.a must contain the Mali clip/cull lowering pass"

compile_commands = json.loads((BUILD / "compile_commands.json").read_text())
entries = [e for e in compile_commands if e["file"].endswith("spirv_edit.cpp")]
assert entries, "no compile command found for spirv_edit.cpp"
assert "-DDXVM_USE_PATCHED_SPIRV_TOOLS" in entries[0]["command"], \
    "spirv_edit.cpp must be compiled with DXVM_USE_PATCHED_SPIRV_TOOLS"

print("PASS: clip/cull lowering is declared, linked, and compiled in")
