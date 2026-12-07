#!/usr/bin/env python3
"""Package the DXVM ICD as dxvm-v0.1.tzst.

All paths can be overridden with environment variables; defaults assume the
repository is checked out next to a Mesa build directory.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parents[1]
SRC_SO = Path(os.environ.get("DXVM_SO", REPO / "build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so"))
LAYER_SO = Path(os.environ.get("DXVM_LAYER_SO", REPO / "build-wsi/libdxvm_wsi_layer.so"))
HELPERS_DIR = Path(os.environ.get("DXVM_HELPERS", REPO / "vendor/helpers"))
SYSROOT_LIB = Path(os.environ.get("DXVM_SYSROOT_LIB", "/tmp/opencode/android-sysroot/sysroot/usr/lib/aarch64-linux-android"))
STAGE = Path(os.environ.get("DXVM_STAGE", "/tmp/dxvm-pkg"))
OUT = Path(os.environ.get("DXVM_ASSET", REPO / "dxvm-v0.2.0.tzst"))

HELPERS = [
    "libadrenotools.so",
    "libfile_redirect_hook.so",
    "libhook_impl.so",
    "libmain_hook.so",
    "libgsl_alloc_hook.so",
    "libc++_shared.so",
]


def rm(path):
    if path.is_dir():
        shutil.rmtree(path)
    elif path.exists():
        path.unlink()


def mkdir(path, mode=0o700):
    path.mkdir(parents=True, exist_ok=True)
    os.chmod(path, mode)


def cp(src, dst, mode=0o660):
    shutil.copy2(src, dst)
    os.chmod(dst, mode)


def strip_binary(path):
    """Strip debug/symbol sections from the staged wrapper (runtime never
    loads them; keeps the release package small).  Tool search order:
    $STRIP, llvm-strip, llvm-strip-18, strip."""
    tool = (os.environ.get("STRIP") or shutil.which("llvm-strip")
            or shutil.which("llvm-strip-18") or shutil.which("strip"))
    if not tool:
        print("warning: no strip tool found, packaging unstripped wrapper")
        return
    before = path.stat().st_size
    subprocess.run([tool, "-s", str(path)], check=True)
    print(f"stripped {path.name}: {before} -> {path.stat().st_size} bytes ({tool})")


def write_json(path, data):
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=4, sort_keys=True, separators=(",", ": "))
        f.write("\n")
    os.chmod(path, 0o600)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--so", type=Path, default=SRC_SO)
    parser.add_argument("--layer", type=Path, default=LAYER_SO)
    parser.add_argument("--out", type=Path, default=OUT)
    args = parser.parse_args()

    for path in (args.so, args.layer):
        if not path.exists():
            sys.exit(f"missing {path}")

    rm(STAGE)
    for part in ("usr/lib", "usr/share/vulkan/icd.d", "usr/share/vulkan/explicit_layer.d"):
        mkdir(STAGE / part)

    cp(args.so, STAGE / "usr/lib/libvulkan_wrapper.so")
    strip_binary(STAGE / "usr/lib/libvulkan_wrapper.so")
    cp(args.layer, STAGE / "usr/lib/libdxvm_wsi_layer.so")

    for name in HELPERS:
        src = (SYSROOT_LIB if name == "libc++_shared.so" else HELPERS_DIR) / name
        if not src.exists():
            sys.exit(f"missing helper {src}")
        cp(src, STAGE / "usr/lib" / name)

    write_json(STAGE / "usr/share/vulkan/icd.d/wrapper_icd.aarch64.json", {
        "file_format_version": "1.0.0",
        "ICD": {
            "api_version": "1.3.368",
            "library_path": "libvulkan_wrapper.so",
        },
    })

    write_json(STAGE / "usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json", {
        "file_format_version": "1.0.1",
        "layer": {
            "api_version": "1.0.0",
            "description": "DXVM Win32 WSI extension injector",
            "implementation_version": "1",
            "library_path": "/data/user/0/com.winlator.banner/files/imagefs/usr/lib/libdxvm_wsi_layer.so",
            "name": "VK_LAYER_DXVM_WSI",
            "type": "explicit",
        },
    })

    rm(args.out)
    subprocess.run(["tar", "--zstd", "-cf", str(args.out), "-C", str(STAGE), "usr"], check=True)
    digest = hashlib.sha256(args.out.read_bytes()).hexdigest()
    print(args.out)
    print("sha256", digest)
    print("size", args.out.stat().st_size)


if __name__ == "__main__":
    main()
