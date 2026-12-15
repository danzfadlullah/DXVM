#!/usr/bin/env python3
"""Regression: clip/cull lowering must really be compiled into the wrapper.

Break caught: advertising shaderClipDistance/CullDistance without the Mali
pass makes DXVK emit raw BuiltIn ClipDistance SPIR-V that Mali discards. This
test checks the declared pass, the linked static library symbol, and the actual
compile command for spirv_edit.cpp.

DXVM sources now resolve from this repo (ROOT) and the SPIRV-Tools library and
build tree from DXVM_SPIRV_OPT_LIB/DXVM_BUILD_DIR/DXVM_MESA_ROOT, instead of a
hard-coded Mesa checkout.
"""
import os
from pathlib import Path
import json
import subprocess

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_MESA_ROOT = Path("/tmp/opencode/mesa-branch")


def skip(reason: str) -> None:
    """Report a missing prerequisite and exit 0 without running assertions."""
    print(f"SKIP: {reason}")
    raise SystemExit(0)


def mesa_root(*required: str) -> Path:
    """Return the Mesa checkout holding every required relative path."""
    env = os.environ.get("DXVM_MESA_ROOT")
    root = Path(env) if env else DEFAULT_MESA_ROOT
    missing = [rel for rel in required if not (root / rel).is_file()]
    if missing:
        skip(f"Mesa checkout {root} is missing {', '.join(missing)} "
             f"(set DXVM_MESA_ROOT to a Mesa tree with the DXVM patches)")
    return root


edit = (ROOT / "src/vulkan/dxvm/spirv_edit.cpp").read_text(errors="replace")
header = (ROOT / "src/vulkan/dxvm/include/spirv-tools/spirv-tools/optimizer.hpp").read_text(errors="replace")

assert "optimizer.RegisterPass(spvtools::CreateRemoveClipCullDistPass());" in edit, \
    "spirv_edit.cpp must register the Mali clip/cull lowering pass"
assert "Optimizer::PassToken CreateRemoveClipCullDistPass();" in header, \
    "SPIRV-Tools optimizer header must declare CreateRemoveClipCullDistPass"

lib_env = os.environ.get("DXVM_SPIRV_OPT_LIB")
if lib_env:
    lib = Path(lib_env)
    if not lib.is_file():
        skip(f"DXVM_SPIRV_OPT_LIB={lib_env} is not a file")
else:
    lib = (mesa_root("src/vulkan/dxvm/lib/libSPIRV-Tools-opt.a") /
           "src/vulkan/dxvm/lib/libSPIRV-Tools-opt.a")

symbols = subprocess.run(["nm", "-C", str(lib)], capture_output=True, text=True, check=True).stdout
assert "CreateRemoveClipCullDistPass" in symbols, \
    "linked libSPIRV-Tools-opt.a must contain the Mali clip/cull lowering pass"

build_env = os.environ.get("DXVM_BUILD_DIR")
if build_env:
    BUILD = Path(build_env)
    if not (BUILD / "compile_commands.json").is_file():
        skip(f"DXVM_BUILD_DIR={build_env} has no compile_commands.json")
else:
    BUILD = mesa_root("build-dxvm-android/compile_commands.json") / "build-dxvm-android"

compile_commands = json.loads((BUILD / "compile_commands.json").read_text())
entries = [e for e in compile_commands if e["file"].endswith("spirv_edit.cpp")]
assert entries, "no compile command found for spirv_edit.cpp"
assert "-DDXVM_USE_PATCHED_SPIRV_TOOLS" in entries[0]["command"], \
    "spirv_edit.cpp must be compiled with DXVM_USE_PATCHED_SPIRV_TOOLS"

print("PASS: clip/cull lowering is declared, linked, and compiled in")
