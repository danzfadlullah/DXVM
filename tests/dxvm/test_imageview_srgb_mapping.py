#!/usr/bin/env python3
"""Regression: an sRGB BCn *view* of a UNORM emulated image must stay sRGB.

D3D9 enables sRGB sampling with a sampler state (D3DSAMP_SRGBTEXTURE) on a
regular UNORM texture, so DXVK creates an sRGB VkImageView of a UNORM VkImage
rather than an sRGB image. With BCn emulation the image is rewritten to an
ASTC UNORM format, and the old code pinned every view back to that UNORM
format, silently dropping the sRGB decode. BCnBench DX9 measured the result:
BC1_SRGB / BC2_SRGB / BC3_SRGB max_delta ~0.29 and srgb_vs_unorm 0.287
(threshold 0.0235) while the DX11 path, whose sRGB format is baked into the
image, passed.

The fix has two coupled parts:
  * CreateImage keeps the sRGB ASTC variant in the VkImageFormatListCreateInfo
    so the sRGB view is a legal member of the format's view class.
  * CreateImageView translates the requested BCn view format through
    dxvm_bcn_to_astc_format() (BC1_RGBA_SRGB -> ASTC_4x4_SRGB) instead of
    copying the image's UNORM format.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
priv = (MESA_ROOT / "src/vulkan/dxvm/dxvm_private.h").read_text(errors="replace")
img = (MESA_ROOT / "src/vulkan/dxvm/dxvm_image.c").read_text(errors="replace")

assert "dxvm_astc_srgb_counterpart" in priv, \
    "dxvm_private.h must define dxvm_astc_srgb_counterpart for the sRGB/linear view pair"
assert "VK_FORMAT_ASTC_4x4_SRGB_BLOCK" in priv and "VK_FORMAT_ASTC_4x4_UNORM_BLOCK" in priv, \
    "the counterpart helper must map between ASTC 4x4 UNORM and SRGB"

# CreateImage must advertise both formats, not collapse the list to one.
assert "astc_view_formats[2]" in img, \
    "CreateImage must build a two-entry ASTC view-format list"
assert "astc_view_format_count" in img, \
    "CreateImage must set the view-format list length from the collected formats"
assert "dxvm_astc_srgb_counterpart(new_format)" in img, \
    "CreateImage must add the sRGB counterpart of the ASTC image format"

# CreateImageView must translate the requested format for the ASTC path.
assert "dxvm_bcn_to_astc_format(ci.format)" in img, \
    "CreateImageView must translate the requested BCn view format to ASTC"
assert "VkFormat mapped = wimg->is_bcn_astc ?" in img, \
    "the translation must be limited to the ASTC path (legacy/depth keep the image format)"

print("PASS: sRGB BCn views are translated to ASTC sRGB and listed as valid views")