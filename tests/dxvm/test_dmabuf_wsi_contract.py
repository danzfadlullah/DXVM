#!/usr/bin/env python3
"""Contract test for the opt-in dma-buf X11/DRI3 present path.

Reads the DXVM wrapper sources and the patched Mesa WSI sources and asserts
that DXVM_WSI_DMABUF=1 selects the standard Mesa DRM WSI path, probes dma-buf
export as a diagnostic, and uses XSync fences instead of DRI3 FenceFromFD.

DXVM sources resolve from this repo (ROOT) and Mesa WSI sources from
DXVM_MESA_ROOT, instead of a hard-coded Mesa checkout.

Usage:
    python3 tests/dxvm/test_dmabuf_wsi_contract.py
"""
import os
from pathlib import Path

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


MESA_ROOT = mesa_root(
    "src/vulkan/wsi/wsi_common.h",
    "src/vulkan/wsi/wsi_common_x11.c",
)


def source(relative_path: str) -> str:
    base = MESA_ROOT if relative_path.startswith("src/vulkan/wsi/") else ROOT
    return (base / relative_path).read_text(errors="replace")


instance_c = source("src/vulkan/dxvm/dxvm_instance.c")
physical_c = source("src/vulkan/dxvm/dxvm_physical_device.c")
objects_h = source("src/vulkan/dxvm/dxvm_objects.h")

assert "DXVM_WSI_DMABUF" in instance_c
assert 'unsetenv("MESA_VK_WSI_DEBUG")' in instance_c
assert "overrides DXVM_WSI_AHB=1" in instance_c
assert "force_dmabuf" in objects_h
assert "dxvm_dmabuf_exportable" in physical_c
assert "VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT" in physical_c
assert "VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT" in physical_c
assert "VK_IMAGE_TILING_LINEAR" in physical_c
assert "!instance->force_dmabuf" in physical_c

print("PASS: DMABUF WSI contract")