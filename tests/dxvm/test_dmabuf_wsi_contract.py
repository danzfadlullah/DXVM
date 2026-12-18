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
assert 'WLOGE("dma-buf BGRA8 export unsupported' in physical_c


def function_body(text: str, name: str) -> str:
    """Return the braced body of the first definition of name()."""
    start = text.index(name + "(")
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError(f"unterminated body for {name}()")


common_h = source("src/vulkan/wsi/wsi_common.h")
x11_c = source("src/vulkan/wsi/wsi_common_x11.c")

assert "force_x11_xsync_fence" in common_h
assert "force_x11_xsync_fence" in x11_c

image_init = function_body(x11_c, "x11_image_init")
present = function_body(x11_c, "x11_present_to_x11_dri3")
acquire = function_body(x11_c, "x11_acquire_next_image")

assert "xcb_sync_create_fence" in image_init
assert "xcb_sync_trigger_fence" in image_init
assert "else if (image->shm_fence)" in present
assert present.count("xcb_sync_reset_fence") >= 2
assert "else if (chain->images[*image_index].shm_fence)" in acquire
assert acquire.count("xcb_sync_await_fence") >= 2
assert "else if (chain->base.wsi->force_x11_xsync_fence)" in acquire
assert "xcb_dri3_fence_from_fd" in x11_c

dmabuf_patches = sorted(ROOT.glob("patches/mesa-681b4df9/*dmabuf*.patch"))
assert dmabuf_patches, "missing dma-buf Mesa patch"
patch_text = dmabuf_patches[0].read_text(errors="replace")
assert "force_x11_xsync_fence" in patch_text
assert "xcb_sync_create_fence" in patch_text
assert "xcb_sync_trigger_fence" in patch_text
assert not any(line.startswith("+") and "xcb_dri3_fence_from_fd" in line
               for line in patch_text.splitlines())

print("PASS: DMABUF WSI contract")
