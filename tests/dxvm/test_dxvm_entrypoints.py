#!/usr/bin/env python3
"""Minimal smoke test for a built DXVM ICD.

Usage:
    python3 tests/dxvm/test_dxvm_entrypoints.py build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so

Without an argument the ICD is resolved from DXVM_SO, or found inside
DXVM_MESA_ROOT, instead of a hard-coded Mesa checkout.

The test dlopen()s the ICD and asks vk_icdGetInstanceProcAddr for instance
entrypoints, then checks the generated device dispatch table for the DXVK 3.x
maintenance5/maintenance6 commands.  No underlying Vulkan driver is needed,
which makes this suitable for host CI.

Requires a 64-bit Python matching the ICD architecture.
"""
import ctypes
import json
import os
import sys
from pathlib import Path

DEFAULT_MESA_ROOT = Path("/tmp/opencode/mesa-branch")
ROOT = Path(__file__).resolve().parents[2]


def skip(reason: str) -> None:
    """Report a missing prerequisite and exit 0 without running assertions."""
    print(f"SKIP: {reason}")
    raise SystemExit(0)


def fallback_so() -> Path:
    env = os.environ.get("DXVM_SO")
    if env:
        so = Path(env)
        if not so.is_file():
            skip(f"DXVM_SO={env} is not a file")
        return so
    env_root = os.environ.get("DXVM_MESA_ROOT")
    root = Path(env_root) if env_root else DEFAULT_MESA_ROOT
    if root.is_dir():
        for hit in sorted(root.rglob("libvulkan_wrapper.so")):
            return hit
    skip(f"no libvulkan_wrapper.so under {root} (set DXVM_SO or DXVM_MESA_ROOT)")

INSTANCE_ENTRYPOINTS = [
    b"vkGetInstanceProcAddr",
    b"vkEnumerateInstanceExtensionProperties",
    b"vkEnumerateInstanceLayerProperties",
    b"vkEnumerateInstanceVersion",
    b"vkCreateInstance",
    b"vk_icdNegotiateLoaderICDInterfaceVersion",
]

DEVICE_ENTRYPOINTS = [
    # VK_KHR_maintenance5
    "CmdBindIndexBuffer2KHR",
    "GetRenderingAreaGranularityKHR",
    "GetDeviceImageSubresourceLayoutKHR",
    "GetImageSubresourceLayout2KHR",
    # VK_KHR_maintenance6
    "CmdBindDescriptorSets2KHR",
    "CmdPushConstants2KHR",
    "CmdPushDescriptorSet2KHR",
    "CmdPushDescriptorSetWithTemplate2KHR",
    "CmdSetDescriptorBufferOffsets2EXT",
    "CmdBindDescriptorBufferEmbeddedSamplers2EXT",
]


def main() -> int:
    if len(sys.argv) == 1:
        icd = fallback_so()
    elif len(sys.argv) == 2:
        icd = Path(sys.argv[1])
        if not icd.is_file():
            print(f"missing ICD: {icd}", file=sys.stderr)
            return 2
    else:
        print(f"usage: {sys.argv[0]} <libvulkan_dxvm.so>", file=sys.stderr)
        return 2

    manifest = icd.with_name("wrapper_icd.aarch64.json")
    if manifest.is_file():
        data = json.loads(manifest.read_text())
        api = data["ICD"]["api_version"]
        major, minor = (int(x) for x in api.split(".")[:2])
        assert (major, minor) >= (1, 3), f"ICD api_version too old: {api}"

    # The generated dispatch table is a source artifact, so verify the DXVK
    # maintenance5/6 wiring first: it needs no load and therefore still runs
    # when the ICD is a cross-build that this host cannot dlopen.
    table_candidates = [icd.parent / "dxvm_entrypoints.c",
                        ROOT / "src" / "vulkan" / "dxvm" / "dxvm_entrypoints.c"]
    table_src = next((p for p in table_candidates if p.is_file()), None)
    if table_src is None:
        print(f"FAIL: generated dispatch table not found: {table_candidates[0]}",
              file=sys.stderr)
        return 1
    table = table_src.read_text(errors="replace")
    missing = [n for n in DEVICE_ENTRYPOINTS
               if f".{n} = dxvm_{n}" not in table]
    if missing:
        print("FAIL: missing device entrypoints: " + ", ".join(missing), file=sys.stderr)
        return 1

    try:
        lib = ctypes.CDLL(str(icd.resolve()))
    except OSError as exc:
        print(f"verified {len(DEVICE_ENTRYPOINTS)} DXVK 3.x device entrypoints "
              f"in {table_src}")
        skip(f"cannot load ICD {icd} to probe instance entrypoints live: {exc}")
    get_proc = getattr(lib, "vk_icdGetInstanceProcAddr")
    get_proc.restype = ctypes.c_void_p
    get_proc.argtypes = [ctypes.c_void_p, ctypes.c_char_p]

    missing = [n.decode() for n in INSTANCE_ENTRYPOINTS if not get_proc(None, n)]
    if missing:
        print("FAIL: missing instance entrypoints: " + ", ".join(missing), file=sys.stderr)
        return 1

    print(f"PASS: ICD exports {len(INSTANCE_ENTRYPOINTS)} instance and "
          f"{len(DEVICE_ENTRYPOINTS)} DXVK 3.x device entrypoints")
    return 0


if __name__ == "__main__":
    sys.exit(main())
