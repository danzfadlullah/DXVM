#!/usr/bin/env python3
"""Source test for multi-layer / multi-depth BCn -> ASTC transcoding.

The ASTC branch of dxvm_CmdCopyBufferToImage must transcode every array
layer and every 3D depth slice into the staging buffer, packed slice after
slice, instead of only filling slice 0.

Usage:
    python3 tests/dxvm/test_bcn_multi_slice.py
"""
import re
import sys
from pathlib import Path


MESA_ROOT = Path(__file__).resolve().parents[2]
DEVICE_C = MESA_ROOT / "src" / "vulkan" / "dxvm" / "dxvm_device.c"


def test_no_first_slice_guards(content: str) -> bool:
    """The 'only first ...' diagnostics are gone."""
    all_pass = True

    stale = [
        "only first layer will be transcoded",
        "only first slice will be transcoded",
    ]

    for pattern in stale:
        if pattern in content:
            print(f"  Removes '{pattern}': FAIL - string still present")
            all_pass = False
        else:
            print(f"  Removes '{pattern}': PASS")

    return all_pass


def test_loop_over_slices(content: str) -> bool:
    """A loop is bounded by layout.layers * layout.depth."""
    if "layout.layers * layout.depth" not in content:
        print("  Slice count is layout.layers * layout.depth: FAIL - "
              "expression not found")
        return False
    print("  Slice count is layout.layers * layout.depth: PASS")

    loop = re.search(
        r"for\s*\(\s*uint32_t\s+slice\s*=\s*0\s*;\s*slice\s*<\s*slices\s*;"
        r"\s*slice\+\+\s*\)",
        content)
    if loop is None:
        print("  Loop walks slices: FAIL - slice loop not found")
        return False
    print("  Loop walks slices: PASS")
    return True


def test_calls_slice_offset(content: str) -> bool:
    """The per-slice source offset comes from dxvm_bcn_slice_offset()."""
    if "dxvm_bcn_slice_offset(" not in content:
        print("  Calls dxvm_bcn_slice_offset(): FAIL - call not found")
        return False
    print("  Calls dxvm_bcn_slice_offset(): PASS")
    return True


def test_slice_pointer_from_mapped_src(content: str) -> bool:
    """Each slice pointer is derived from the already-offset mapped srcData.

    The mapInfoSrc offset already includes region->bufferOffset, so adding
    the per-slice block offset to srcData applies that offset to every slice.
    """
    pattern = (r"\(\s*const\s+uint8_t\s*\*\s*\)\s*srcData\s*\+"
               r"\s*dxvm_bcn_slice_offset\(")
    if re.search(pattern, content) is None:
        print("  Slice source pointer starts at srcData + "
              "dxvm_bcn_slice_offset(): FAIL - pattern not found")
        return False
    print("  Slice source pointer starts at srcData + "
          "dxvm_bcn_slice_offset(): PASS")
    return True


def test_accumulates_transcode_result(content: str) -> bool:
    """The per-slice transcode result is accumulated, not overwritten."""
    if "transcode_ok &=" not in content:
        print("  Accumulates transcode results with 'transcode_ok &=': "
              "FAIL - pattern not found")
        return False
    print("  Accumulates transcode results with 'transcode_ok &=': PASS")
    return True


def test_keeps_app_layer_and_depth(content: str) -> bool:
    """The final copy keeps the whole slice count for the image type.

    The original bug clamped both the copy extent and the array-layer count to
    1 unconditionally, so only slice 0 / layer 0 was ever copied. The guards
    are now conditional on the image type instead: a 3D image copies every
    depth slice (imageExtent.depth = slices while layerCount stays 1), and an
    arrayed image copies every layer (imageSubresource.layerCount = slices
    while depth stays 1). Either way the full slice count reaches the copy, so
    the invariant is that each branch sets one field to 'slices' and the other
    to 1, and no branch clamps both fields to 1.
    """
    all_pass = True

    if "local_region = *region" not in content:
        print("  Keeps local_region = *region: FAIL - assignment not found")
        all_pass = False
    else:
        print("  Keeps local_region = *region: PASS")

    # Several branches copy from a staging buffer; the ASTC transcode one is
    # the region that follows 'local_region = *region' and sets a field to the
    # slice count, so select that region rather than the first match.
    FIELD = r"(?:imageExtent\.depth|imageSubresource\.layerCount)"

    def paired_branches(body):
        branches = [b for b in re.split(r"[{}]", body) if b.strip()]
        return [b for b in branches
                if len(re.findall(rf"local_region\.{FIELD}\s*=", b)) == 2]

    region_body = None
    for match in re.finditer(
            r"local_region = \*region(.*?)CmdCopyBufferToImage\(",
            content, re.DOTALL):
        body = match.group(1)
        if "slices" in body and paired_branches(body):
            region_body = body
            break

    if region_body is None:
        print("  Sets both extent and layerCount per branch: FAIL - no branch "
              "sets both fields together from the slice count")
        return False
    print("  Sets both extent and layerCount per branch: PASS")

    paired = paired_branches(region_body)
    values_ok = True
    for branch in paired:
        values = [v.strip() for v in
                  re.findall(rf"local_region\.{FIELD}\s*=\s*([^;]+);", branch)]
        if sorted(values) == ["1", "1"]:
            print("  Does not clamp both fields to 1: FAIL - branch pins the "
                  "copy to a single slice/layer")
            values_ok = False
        elif sorted(values) != ["1", "slices"]:
            print(f"  Pairs one field to 'slices' and the other to '1': "
                  f"FAIL - branch values {values}")
            values_ok = False
    if values_ok:
        print("  Pairs one field to 'slices' and the other to '1', never 1/1: "
              "PASS")

    if re.search(rf"local_region\.{FIELD}\s*=\s*slices\s*;", region_body) is None:
        print("  References 'slices' for the copied extent: FAIL - neither "
              "field is set to the slice count")
        values_ok = False
    else:
        print("  References 'slices' for the copied extent: PASS")

    return all_pass and values_ok


def test_resolves_remaining_array_layers(content: str) -> bool:
    """VK_REMAINING_ARRAY_LAYERS is resolved before sizing the staging buffer."""
    all_pass = True

    if "VK_REMAINING_ARRAY_LAYERS" not in content:
        print("  Resolves VK_REMAINING_ARRAY_LAYERS: FAIL - sentinel not "
              "handled")
        return False
    print("  Resolves VK_REMAINING_ARRAY_LAYERS: PASS")

    if "wimg->vk.array_layers" not in content:
        print("  Uses image array_layers for the sentinel: FAIL - "
              "wimg->vk.array_layers not found")
        all_pass = False
    else:
        print("  Uses image array_layers for the sentinel: PASS")

    call = re.search(r"dxvm_bcn_copy_layout\(.*?\);", content, re.DOTALL)
    if call is None or "layer_count" not in call.group(0):
        print("  Passes the resolved layer_count to the layout: FAIL - "
              "helper is not called with layer_count")
        all_pass = False
    else:
        print("  Passes the resolved layer_count to the layout: PASS")

    if "local_region.imageSubresource.layerCount = layer_count;" not in content:
        print("  Does not let the copy inherit the sentinel: FAIL - "
              "local_region layerCount is not set to layer_count")
        all_pass = False
    else:
        print("  Does not let the copy inherit the sentinel: PASS")

    return all_pass


def main() -> int:
    if not DEVICE_C.is_file():
        print(f"FAIL: {DEVICE_C} not found", file=sys.stderr)
        return 1

    content = DEVICE_C.read_text()

    all_pass = True
    all_pass &= test_no_first_slice_guards(content)
    all_pass &= test_loop_over_slices(content)
    all_pass &= test_calls_slice_offset(content)
    all_pass &= test_slice_pointer_from_mapped_src(content)
    all_pass &= test_accumulates_transcode_result(content)
    all_pass &= test_keeps_app_layer_and_depth(content)
    all_pass &= test_resolves_remaining_array_layers(content)

    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
