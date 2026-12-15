#!/usr/bin/env python3
"""Regression test: DXVM must advertise VK_KHR_map_memory2.

WineVulkan's 32-bit thunk needs VK_KHR_map_memory2 + VK_EXT_map_memory_placed
to place host mappings at 32-bit addresses. Mesa rejects map_memory2 under
ANDROID_STRICT unless ANDROID_API_LEVEL >= 35, so the build must use
-Dplatform-sdk-version=35.

The DXVM source now resolves from this repo (ROOT) and the build tree from
DXVM_BUILD_DIR/DXVM_MESA_ROOT, instead of a hard-coded Mesa checkout.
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


dev = (ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

start = dev.index("const struct vk_device_extension_table dxvm_device_extensions")
end = dev.index("const struct vk_device_extension_table dxvm_filter_extensions")
table = dev[start:end]

assert ".KHR_map_memory2 = true" in table, (
    "dxvm_device_extensions must advertise KHR_map_memory2 for 32-bit WineVulkan"
)
assert ".EXT_map_memory_placed = true" in table, (
    "dxvm_device_extensions must advertise EXT_map_memory_placed"
)

if "DXVM_BUILD_DIR" in os.environ:
    ninja_path = Path(os.environ["DXVM_BUILD_DIR"]) / "build.ninja"
else:
    ninja_path = (mesa_root("build-dxvm-android/build.ninja") /
                  "build-dxvm-android" / "build.ninja")
if not ninja_path.is_file():
    skip(f"build.ninja not found at {ninja_path} (set DXVM_BUILD_DIR)")

ninja = ninja_path.read_text(errors="replace")
assert "-DANDROID_API_LEVEL=35" in ninja, (
    "build must use -Dplatform-sdk-version=35 for ANDROID_STRICT map_memory2"
)

print("PASS: map_memory2/placed advertised and API 35 build")
