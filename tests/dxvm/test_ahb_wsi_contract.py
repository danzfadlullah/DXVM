#!/usr/bin/env python3
"""Contract test for the native AHardwareBuffer WSI ABI surface.

Reads the Mesa WSI sources and asserts that the declarations required by the
AHardwareBuffer swapchain path are present.  Later tasks append assertions
here as the implementation grows, so this stays the single contract test.

Usage:
    python3 /root/workspace/mesa/tests/dxvm/test_ahb_wsi_contract.py
"""
import re
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]


def source(relative_path: str) -> str:
    return (MESA_ROOT / relative_path).read_text(errors="replace")


private_h = source("src/vulkan/wsi/wsi_common_private.h")
common_h = source("src/vulkan/wsi/wsi_common.h")
meson_build = source("src/vulkan/wsi/meson.build")

assert "WSI_IMAGE_TYPE_AHB" in private_h
assert "struct AHardwareBuffer_Desc *ahardware_buffer_desc" in private_h
assert "struct AHardwareBuffer *ahardware_buffer" in private_h
assert "bool wants_ahardware_buffer" in common_h
assert "GetAndroidHardwareBufferPropertiesANDROID" in common_h
assert "wsi_common_ahardware_buffer.c" in meson_build

ahb_path = MESA_ROOT / "src/vulkan/wsi/wsi_common_ahardware_buffer.c"
assert ahb_path.is_file(), "AHB module missing"
ahb_c = ahb_path.read_text(errors="replace")

# Both entry points consumed by wsi_common.c must be exported definitions.
assert re.search(r"^enum wsi_swapchain_blit_type\nwsi_get_ahardware_buffer_blit_type\(",
                 ahb_c, re.MULTILINE)
assert re.search(r"^VkResult\nwsi_configure_ahardware_buffer_image\(",
                 ahb_c, re.MULTILINE)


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


format_body = function_body(ahb_c, "to_ahardware_buffer_format")
for fmt in ("VK_FORMAT_R8G8B8A8_UNORM", "VK_FORMAT_B8G8R8A8_UNORM",
            "VK_FORMAT_R5G6B5_UNORM_PACK16", "VK_FORMAT_A2R10G10B10_UNORM_PACK32"):
    assert f"case {fmt}:" in format_body, f"missing AHB format case {fmt}"
assert "unreachable" not in format_body

x11_path = MESA_ROOT / "src/vulkan/wsi/wsi_common_x11.c"
x11_c = x11_path.read_text(errors="replace")

assert "wants_ahardware_buffer" in x11_c
assert "AHardwareBuffer_sendHandleToUnixSocket" in x11_c
assert "socketpair(AF_UNIX, SOCK_STREAM, 0" in x11_c
assert "1255" in x11_c

# Task 4: one-time AHB capability probe and the DXVM_WSI_AHB decision.
instance_c = source("src/vulkan/dxvm/dxvm_instance.c")
physical_c = source("src/vulkan/dxvm/dxvm_physical_device.c")

assert "DXVM_WSI_AHB" in instance_c
assert 'setenv("MESA_VK_WSI_DEBUG", "sw", 0)' not in instance_c
assert "dxvm_ahb_importable" in physical_c
assert "VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT" in physical_c
# Forced AHB must clear a stale SW WSI selection, which takes precedence
# over wants_ahardware_buffer in wsi_common_x11.c.
assert 'unsetenv("MESA_VK_WSI_DEBUG")' in instance_c

# Task 5: AHB allocation/socket cleanup and WLOGE diagnostics on error paths.
assert "WLOGE(" in ahb_c, "AHB module has no WLOGE diagnostics"
assert "AHardwareBuffer_release(" in ahb_c
for ahb_fn in ("wsi_create_ahardware_buffer_image_mem",
               "wsi_create_ahardware_buffer_blit_context"):
    body = function_body(ahb_c, ahb_fn)
    assert f'WLOGE("{ahb_fn}:' in body, \
        f"{ahb_fn}() lacks function-tagged WLOGE diagnostics"
    assert "release_ahardware_buffer(" in body or "AHardwareBuffer_release(" in body, \
        f"{ahb_fn}() does not release the AHB on an error path"

x11_init_body = function_body(x11_c, "x11_image_init")
ahb_present = x11_init_body[x11_init_body.index("if (image->base.ahardware_buffer != NULL)"):]
assert ahb_present.count('WLOGE("x11_image_init:') >= 4, \
    "x11_image_init AHB error paths lack function-tagged WLOGE diagnostics"
assert ahb_present.count("close(sock_fds[0])") >= 4, \
    "an AHB error path leaks sock_fds[0]"
assert ahb_present.count("close(sock_fds[1])") >= 4, \
    "an AHB error path leaks sock_fds[1]"
# The socket must never be adopted as the image's dma_buf_fd on an error exit.
assert ahb_present.count("image->base.dma_buf_fd = -1") >= 5, \
    "an AHB exit path leaves a socket fd owned by the image"

# Final fix wave: forced AHB on a driver without AHB support must fail with a
# clean Vulkan error instead of dereferencing a NULL dispatch callback.
assert "VK_ERROR_EXTENSION_NOT_PRESENT" in ahb_c, \
    "AHB module has no clean missing-extension Vulkan error"

def guard_precedes_first_use(body: str, first_use: str, callbacks: tuple) -> None:
    """Require a NULL check of every callback before its first invocation."""
    use_at = body.find(first_use)
    assert use_at >= 0, f"callback use {first_use!r} not found"
    guard_at = body.find("== NULL")
    assert 0 <= guard_at < use_at, \
        "NULL-callback guard must precede the first callback use"
    guard_block = body[body.rfind("if (", 0, guard_at):body.find("}", guard_at)]
    for cb in callbacks:
        assert cb in guard_block, \
            f"NULL-callback guard does not check {cb}"


configure_body = function_body(ahb_c, "wsi_configure_ahardware_buffer_image")
guard_precedes_first_use(configure_body, "wsi_configure_image(",
                         ("GetAndroidHardwareBufferPropertiesANDROID",
                          "GetPhysicalDeviceImageFormatProperties2"))

blit_body = function_body(ahb_c, "wsi_get_ahardware_buffer_blit_type")
guard_precedes_first_use(blit_body, "wsi->GetAndroidHardwareBufferPropertiesANDROID(",
                         ("GetAndroidHardwareBufferPropertiesANDROID",
                          "GetPhysicalDeviceImageFormatProperties2"))

for ahb_fn in ("wsi_create_ahardware_buffer_image_mem",
               "wsi_create_ahardware_buffer_blit_context"):
    guard_precedes_first_use(function_body(ahb_c, ahb_fn),
                             "wsi->GetAndroidHardwareBufferPropertiesANDROID(",
                             ("GetAndroidHardwareBufferPropertiesANDROID",))

assert "dispatch_table.GetPhysicalDeviceImageFormatProperties2 == NULL" in physical_c, \
    "dxvm_ahb_importable does not guard the physical-device dispatch callback"

# The X11 AHB handle handshake must bound its wait and check read().
ahb_handshake = ahb_present[ahb_present.index("xcb_dri3_pixmap_from_buffers_checked"):
                            ahb_present.index("goto out_fence")]
assert "poll(" in ahb_handshake, "AHB handle ack handshake has no poll() deadline"
assert re.search(r"#define\s+AHB_ACK_TIMEOUT_MS\s+\d+", x11_c), \
    "AHB handle ack handshake has no bounded timeout constant"
assert re.search(r"read\(sock_fds\[0\],\s*&buf,\s*1\)\s*!=\s*1", ahb_handshake), \
    "AHB handle ack read() return value is not checked"

# Both switch sites in wsi_common.c must wire WSI_IMAGE_TYPE_AHB.
common_c = source("src/vulkan/wsi/wsi_common.c")
assert common_c.count("case WSI_IMAGE_TYPE_AHB:") >= 2, \
    "wsi_common.c is missing WSI_IMAGE_TYPE_AHB wiring"

print("PASS: AHB WSI contract")
