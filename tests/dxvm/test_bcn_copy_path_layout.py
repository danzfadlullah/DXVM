#!/usr/bin/env python3
"""Source test for the DXVM ASTC copy path using the layout helper.

The BCn -> ASTC buffer-to-image copy path in dxvm_device.c must derive the
source row stride from dxvm_bcn_copy_layout() instead of converting
bufferRowLength from texels to blocks by hand.

Usage:
    python3 tests/dxvm/test_bcn_copy_path_layout.py
"""
import re
import sys
from pathlib import Path


MESA_ROOT = Path(__file__).resolve().parents[2]
DEVICE_C = MESA_ROOT / "src" / "vulkan" / "dxvm" / "dxvm_device.c"
COPY_H = MESA_ROOT / "src" / "vulkan" / "dxvm" / "dxvm_bcn_copy.h"


def test_uses_copy_layout_helper(content: str) -> bool:
    """dxvm_device.c includes the helper header and calls the helper."""
    all_pass = True

    checks = [
        ('#include "dxvm_bcn_copy.h"', "Includes dxvm_bcn_copy.h"),
        ("dxvm_bcn_copy_layout(", "Calls dxvm_bcn_copy_layout()"),
    ]

    for pattern, desc in checks:
        if pattern in content:
            print(f"  {desc}: PASS")
        else:
            print(f"  {desc}: FAIL - pattern '{pattern}' not found")
            all_pass = False

    return all_pass


def test_texel_to_block_conversion_in_header() -> bool:
    """bufferRowLength/bufferImageHeight are texels; the header converts them."""
    if not COPY_H.is_file():
        print(f"  Converts texels to blocks in the helper: FAIL - "
              f"{COPY_H} not found")
        return False

    header = COPY_H.read_text()
    all_pass = True

    checks = [
        ("(bufferRowLength + 3) / 4", "row length"),
        ("(bufferImageHeight + 3) / 4", "image height"),
    ]

    for pattern, desc in checks:
        if pattern in header:
            print(f"  Converts {desc} from texels to blocks: PASS")
        else:
            print(f"  Converts {desc} from texels to blocks: FAIL - "
                  f"pattern '{pattern}' not found in dxvm_bcn_copy.h")
            all_pass = False

    return all_pass


def test_staging_from_layout(content: str) -> bool:
    """The staging buffer is sized from layout.staging_bytes."""
    call = re.search(r"CreateStagingBuffer\(\s*_device,\s*staging_size",
                     content)
    if call is None:
        print("  Sizes staging from layout.staging_bytes: FAIL - "
              "CreateStagingBuffer(_device, staging_size, ...) call not found")
        return False

    sizing = re.search(
        r"VkDeviceSize\s+staging_size\s*=\s*layout\.staging_bytes\s*;",
        content)
    if sizing is None:
        print("  Sizes staging from layout.staging_bytes: FAIL - "
              "staging_size is not assigned layout.staging_bytes")
        return False

    print("  Sizes staging from layout.staging_bytes: PASS")
    return True


def test_blocks_from_layout(content: str) -> bool:
    """blocks_x/blocks_y come from the layout, not inline extent math."""
    all_pass = True

    checks = [
        ("layout.blocks_x", "blocks_x"),
        ("layout.blocks_y", "blocks_y"),
    ]

    for pattern, desc in checks:
        if pattern in content:
            print(f"  Takes {desc} from the layout: PASS")
        else:
            print(f"  Takes {desc} from the layout: FAIL - "
                  f"pattern '{pattern}' not found")
            all_pass = False

    return all_pass


def test_transcode_stride_from_layout(content: str) -> bool:
    """The stride argument to dxvm_transcode_bcn_to_astc is layout.row_stride_blocks."""
    call = re.search(r"dxvm_transcode_bcn_to_astc\(.*?\);", content, re.DOTALL)
    if call is None:
        print("  Passes layout.row_stride_blocks to transcode: FAIL - "
              "dxvm_transcode_bcn_to_astc() call not found")
        return False

    if "layout.row_stride_blocks" in call.group(0):
        print("  Passes layout.row_stride_blocks to transcode: PASS")
        return True

    print("  Passes layout.row_stride_blocks to transcode: FAIL - "
          "stride argument is not layout.row_stride_blocks")
    return False


def main() -> int:
    if not DEVICE_C.is_file():
        print(f"FAIL: {DEVICE_C} not found", file=sys.stderr)
        return 1

    content = DEVICE_C.read_text()

    all_pass = True
    all_pass &= test_uses_copy_layout_helper(content)
    all_pass &= test_texel_to_block_conversion_in_header()
    all_pass &= test_staging_from_layout(content)
    all_pass &= test_blocks_from_layout(content)
    all_pass &= test_transcode_stride_from_layout(content)

    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
