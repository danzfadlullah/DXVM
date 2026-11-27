#!/usr/bin/env python3
"""Minimal smoke test for a built DXVM ICD.

Usage:
    python3 tests/dxvm/test_dxvm_entrypoints.py build-dxvm/src/vulkan/dxvm/libvulkan_wrapper.so

The test dlopen()s the ICD and asks vk_icdGetInstanceProcAddr for instance
entrypoints, then checks the generated device dispatch table for the DXVK 3.x
maintenance5/maintenance6 commands.  No underlying Vulkan driver is needed,
which makes this suitable for host CI.

Requires a 64-bit Python matching the ICD architecture.
"""
import ctypes
import json
import sys
from pathlib import Path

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
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <libvulkan_dxvm.so>", file=sys.stderr)
        return 2
    icd = Path(sys.argv[1])
    if not icd.is_file():
        print(f"missing ICD: {icd}", file=sys.stderr)
        return 2

    manifest = icd.with_name("wrapper_icd.aarch64.json")
    if manifest.is_file():
        data = json.loads(manifest.read_text())
        api = data["ICD"]["api_version"]
        major, minor = (int(x) for x in api.split(".")[:2])
        assert (major, minor) >= (1, 3), f"ICD api_version too old: {api}"

    lib = ctypes.CDLL(str(icd.resolve()))
    get_proc = getattr(lib, "vk_icdGetInstanceProcAddr")
    get_proc.restype = ctypes.c_void_p
    get_proc.argtypes = [ctypes.c_void_p, ctypes.c_char_p]

    missing = [n.decode() for n in INSTANCE_ENTRYPOINTS if not get_proc(None, n)]
    if missing:
        print("FAIL: missing instance entrypoints: " + ", ".join(missing), file=sys.stderr)
        return 1

    table_src = icd.parent / "dxvm_entrypoints.c"
    if not table_src.is_file():
        print(f"FAIL: generated dispatch table not found: {table_src}", file=sys.stderr)
        return 1
    table = table_src.read_text(errors="replace")
    missing = [n for n in DEVICE_ENTRYPOINTS
               if f".{n} = dxvm_{n}" not in table]
    if missing:
        print("FAIL: missing device entrypoints: " + ", ".join(missing), file=sys.stderr)
        return 1

    print(f"PASS: ICD exports {len(INSTANCE_ENTRYPOINTS)} instance and "
          f"{len(DEVICE_ENTRYPOINTS)} DXVK 3.x device entrypoints")
    return 0


if __name__ == "__main__":
    sys.exit(main())
