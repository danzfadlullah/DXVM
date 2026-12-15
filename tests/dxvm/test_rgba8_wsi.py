#!/usr/bin/env python3
"""DXVM_USE_RGBA8=1 enables physical RGBA8 AHB + virtual BGRA8 swapchain.

Mesa WSI sources now resolve from DXVM_MESA_ROOT instead of a hard-coded Mesa
checkout.
"""
import os
from pathlib import Path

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
    "src/vulkan/wsi/wsi_common.c",
    "src/vulkan/wsi/wsi_common_x11.c",
    "src/vulkan/wsi/wsi_common_ahardware_buffer.c",
)

h = (MESA_ROOT / "src/vulkan/wsi/wsi_common.h").read_text(errors="replace")
assert "bool use_rgba8;" in h

common = (MESA_ROOT / "src/vulkan/wsi/wsi_common.c").read_text(errors="replace")
assert 'os_get_option("DXVM_USE_RGBA8")' in common
assert "info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM" in common
assert "info->create.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT" in common

x11 = (MESA_ROOT / "src/vulkan/wsi/wsi_common_x11.c").read_text(errors="replace")
assert "VK_FORMAT_R8G8B8A8_UNORM," in x11
assert "wsi_device->use_rgba8" in x11

ahb = (MESA_ROOT / "src/vulkan/wsi/wsi_common_ahardware_buffer.c").read_text(errors="replace")
assert "probe_format = wsi->use_rgba8" in ahb
print("PASS: RGBA8/BGRA8 virtual swapchain switch present")
