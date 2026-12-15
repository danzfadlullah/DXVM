#!/usr/bin/env python3
"""Contract test for the native AHardwareBuffer WSI ABI surface.

Reads the Mesa WSI sources and asserts that the declarations required by the
AHardwareBuffer swapchain path are present.  Later tasks append assertions
here as the implementation grows, so this stays the single contract test.

DXVM sources now resolve from this repo (ROOT) and Mesa WSI sources from
DXVM_MESA_ROOT, instead of a hard-coded Mesa checkout.

Usage:
    python3 /root/workspace/mesa/tests/dxvm/test_ahb_wsi_contract.py
"""
import os
import re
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
    "src/vulkan/wsi/wsi_common_private.h",
    "src/vulkan/wsi/wsi_common.h",
    "src/vulkan/wsi/meson.build",
    "src/vulkan/wsi/wsi_common_ahardware_buffer.c",
    "src/vulkan/wsi/wsi_common_x11.c",
    "src/vulkan/wsi/wsi_common.c",
)


def source(relative_path: str) -> str:
    base = MESA_ROOT if relative_path.startswith("src/vulkan/wsi/") else ROOT
    return (base / relative_path).read_text(errors="replace")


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
assert ahb_present.count('WLOGE("x11_image_init:') >= 3, \
    "x11_image_init AHB error paths lack function-tagged WLOGE diagnostics"
assert ahb_present.count("close(sock_fds[0])") >= 3, \
    "an AHB error path leaks sock_fds[0]"
assert ahb_present.count("close(sock_fds[1])") >= 3, \
    "an AHB error path leaks sock_fds[1]"
# The socket must never be adopted as the image's dma_buf_fd on an error exit.
assert ahb_present.count("image->base.dma_buf_fd = -1") >= 4, \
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
assert 'WLOGE("wsi_configure_ahardware_buffer_image: AHB desc' in configure_body, \
    "AHB configure does not log the allocated format and usage"
assert "AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE" not in configure_body, \
    "AHB swapchain desc still adds GPU_SAMPLED_IMAGE, unlike the reference"

blit_body = function_body(ahb_c, "wsi_get_ahardware_buffer_blit_type")
guard_precedes_first_use(blit_body, "wsi->GetAndroidHardwareBufferPropertiesANDROID(",
                         ("GetAndroidHardwareBufferPropertiesANDROID",
                          "GetPhysicalDeviceImageFormatProperties2"))

for ahb_fn in ("wsi_create_ahardware_buffer_image_mem",
               "wsi_create_ahardware_buffer_blit_context"):
    guard_precedes_first_use(function_body(ahb_c, ahb_fn),
                             "wsi->GetAndroidHardwareBufferPropertiesANDROID(",
                             ("GetAndroidHardwareBufferPropertiesANDROID",))

assert 'WLOGE("wsi_create_ahardware_buffer_blit_context: AHB props' in \
    function_body(ahb_c, "wsi_create_ahardware_buffer_blit_context"), \
    "AHB blit context does not log format, external format and memory bits"

assert "dispatch_table.GetPhysicalDeviceImageFormatProperties2 == NULL" in physical_c, \
    "dxvm_ahb_importable does not guard the physical-device dispatch callback"

# The original wrapper presents AHB with modifier 1255 unconditionally. It
# never gates the modifier on has_dri3_modifiers and never falls back to
# DRM_FORMAT_MOD_INVALID. The old diagnostic query was itself misleading: it
# was skipped entirely when has_dri3_modifiers=0, so has_1255=0 was never
# evidence that the server rejects 1255.
ahb_handshake = ahb_present[:ahb_present.index("if (image->base.drm_modifier")]

assert "image->base.drm_modifier = 1255;" in ahb_handshake, \
    "AHB present must always use modifier 1255 like the original wrapper"
assert "chain->has_dri3_modifiers ? 1255" not in ahb_handshake, \
    "AHB present still gates modifier 1255 on has_dri3_modifiers"
assert "DRM_FORMAT_MOD_INVALID" not in ahb_handshake, \
    "AHB present retained an invalid-modifier fallback"
assert "xcb_dri3_get_supported_modifiers(" not in ahb_handshake, \
    "AHB present still queries server-supported DRI3 modifiers"

# The X11 AHB handle handshake follows the original wrapper exactly:
# checked DRI3 request -> flush -> read one ack byte from sock_fds[0] ->
# close both socket ends -> xcb_request_check -> clean Vulkan error on failure.
assert "xcb_dri3_pixmap_from_buffers_checked(" in ahb_handshake, \
    "AHB present must use the checked DRI3 pixmap request"
assert "xcb_dri3_pixmap_from_buffers(" not in ahb_handshake.replace(
    "xcb_dri3_pixmap_from_buffers_checked(", ""), \
    "AHB present still uses an unchecked DRI3 pixmap request"
assert "xcb_flush(chain->conn)" in ahb_handshake, \
    "AHB present must flush before reading the server ack"
poll_at = ahb_handshake.index("poll(&ahb_pfd")
ack_at = ahb_handshake.index("read(sock_fds[0]", poll_at)
close_at = ahb_handshake.index("close(sock_fds[0])", ack_at)
assert 0 <= ack_at < close_at, \
    "AHB present must read the server ack before closing sock_fds[0]"
check_at = ahb_handshake.index("xcb_request_check(chain->conn, ahb_cookie)")
assert check_at > close_at, \
    "AHB present must check the DRI3 request after the socket handshake"
assert "xcb_discard_reply(chain->conn, ahb_cookie.sequence)" not in ahb_handshake, \
    "AHB present must not discard the DRI3 request error"
# A dead or hung X server must not block vkCreateSwapchainKHR forever.  The
# one-byte ack wait is bounded by poll(); on timeout/hangup/error the wrapper
# closes the socket pair and returns a clean Vulkan error with diagnostics.
assert "#define AHB_ACK_TIMEOUT_MS" in x11_c, \
    "AHB ack timeout constant is missing"
assert "poll(&ahb_pfd" in ahb_handshake, \
    "AHB present must bound the server ack wait with poll()"
assert "POLLIN" in ahb_handshake and "POLLHUP" in ahb_handshake, \
    "AHB present must handle ack readiness and server hangup"
assert poll_at < ack_at < close_at < check_at, \
    "AHB present must poll before reading, close, then check the request"
assert "goto fail_image" in ahb_handshake[poll_at:ack_at], \
    "AHB present must fail cleanly when the server never sends an ack"
assert 'WLOGE("x11_image_init: AHB ack wait failed' in ahb_handshake, \
    "AHB ack failure lacks a boundary diagnostic"
assert 'WLOGE("x11_image_init: AHB' in ahb_handshake, \
    "AHB image init lacks a boundary diagnostic"
assert "VK_ERROR_INITIALIZATION_FAILED" in ahb_handshake[check_at:], \
    "AHB present does not fail cleanly on a DRI3 request error"

# v0.2.12 wrapper-only diagnostics: prove socketpair direction at runtime and
# record the XCB cookie plus the fd actually handed to the X server.
assert "AHB request sent sock=" in ahb_handshake, \
    "AHB present does not log the socket fds and XCB sequence"
assert "errno = 0" in ahb_handshake[:poll_at], \
    "AHB ack poll must clear stale errno before waiting"

# v0.2.13: sequence 0 means XCB failed to send the request; check before
# waiting for an ACK that can never arrive.
assert "xcb_connection_has_error(chain->conn)" in ahb_handshake, \
    "AHB present does not log the XCB connection error state"
assert "ahb_cookie.sequence == 0" in ahb_handshake, \
    "AHB present does not detect an unsent XCB request"
req_at = ahb_handshake.index("AHB request sent sock=")
fail_at = ahb_handshake.index("ahb_cookie.sequence == 0")
assert req_at < fail_at < poll_at, \
    "unsent-request check must run before the ACK poll"

# v0.2.14: XCB_CONN_CLOSED_EXT_NOTSUPPORTED (2) means XCB believes an
# extension is absent. Log the cached DRI3 QueryExtension data before sending.
assert "xcb_get_extension_data(chain->conn, &xcb_dri3_id)" in ahb_handshake, \
    "AHB present does not log the cached DRI3 extension data"
assert "DRI3 extension present=" in ahb_handshake, \
    "AHB present lacks a DRI3 present/opcode diagnostic"
ext_at = ahb_handshake.index("DRI3 extension present=")
assert ext_at < req_at, \
    "DRI3 extension diagnostic must precede the PixmapFromBuffers request"

# v0.2.15: the XCB error state is already set before the request; trace where.
swapchain_body = function_body(x11_c, "x11_surface_create_swapchain")
assert swapchain_body.count("xcb_connection_has_error(conn)") >= 3, \
    "swapchain creation must trace XCB connection state at entry, after Present query, and before image init"
assert "xcb_error=%d" in ahb_handshake[ext_at:req_at], \
    "AHB extension diagnostic must include the XCB connection error state"

# Root cause: Bannerlator's X server has no XFixes extension, but Mesa X11 WSI
# called xcb_xfixes_create_region unconditionally. XCB marked the connection
# XCB_CONN_CLOSED_EXT_NOTSUPPORTED (2) before any DRI3 request was sent.
x11_init_body = function_body(x11_c, "x11_image_init")
assert "has_xfixes" in x11_init_body[:x11_init_body.index("if (image->base.ahardware_buffer")], \
    "x11_image_init must guard XFixes create with has_xfixes"
destroy_at = x11_c.rindex("xcb_xfixes_destroy_region(")
assert "has_xfixes" in x11_c[destroy_at - 200:destroy_at], \
    "XFixes destroy must be guarded by has_xfixes"

# Original-wrapper parity: close the socketpair immediately after the ACK so
# each DRI3 request sees one fresh ancillary fd (queued=0 on the server).
assert "close(sock_fds[0]);\n      close(sock_fds[1]);\n      image->base.dma_buf_fd = -1;\n\n      xcb_generic_error_t" in ahb_handshake, \
    "AHB socketpair must be closed on the success path like the original wrapper"
assert "ahb_sock_fds" not in x11_c, \
    "AHB socketpair retention must be reverted"

# Original-wrapper parity: no extra in-process handle round-trip; the extra
# socketpair/recvHandle was an artifact of the diagnostic builds.
assert "AHB handle loopback" not in ahb_handshake, \
    "AHB present still has the extra loopback diagnostic"
assert "AHardwareBuffer_recvHandleFromUnixSocket(" not in ahb_handshake, \
    "AHB present still calls recvHandle locally"

ahb_c = source("src/vulkan/wsi/wsi_common_ahardware_buffer.c")
assert "blit ? 0x333u" in ahb_c, \
    "AHB blit desc usage must match the original wrapper's fixed 0x333"

assert "socketpair probe" not in ahb_handshake, \
    "AHB present still has the extra socketpair probe I/O"

# leegao/bionic-vulkan-wrapper uses XSync fences, not DRI3 FenceFromFD. The
# latter sends a second SCM_RIGHTS fd per image, which Bannerlator queues and
# later feeds to AHardwareBuffer_recvHandleFromUnixSocket (ENOTSOCK).
assert "xcb_sync_create_fence(chain->conn," in ahb_handshake, \
    "AHB present must use an XSync fence without passing an fd"
assert "xcb_dri3_fence_from_fd" not in ahb_handshake, \
    "AHB present still sends an extra dmabuf fd via FenceFromFD"

# The AHB fence lives in the X server, so present/acquire must drive it via
# XSync. Newer Mesa's xshmfence calls still operate on image->shm_fence, which
# is NULL for AHB images and caused the second present to hang.
present_body = function_body(x11_c, "x11_present_to_x11_dri3")
assert "xcb_sync_reset_fence(chain->conn, image->sync_fence);" in present_body, \
    "AHB present must reset the XSync fence"
assert "if (image->base.ahardware_buffer)" in present_body, \
    "AHB present must branch on the AHB image type"
acquire_body = function_body(x11_c, "x11_acquire_next_image")
assert "xcb_sync_await_fence(chain->conn, 1," in acquire_body, \
    "AHB acquire must await the XSync fence"

# Pipeline patches must not mutate caller-owned Vulkan structs: DXVK reuses
# its VkGraphicsPipelineCreateInfo, and in-place edits are written back into
# the app's state (and state cache), which corrupts the next API's pipelines.
device_c = source("src/vulkan/dxvm/dxvm_device.c")
patch_body = function_body(device_c, "dxvm_patch_pipeline_dxvk3")
assert "TEMP_ARRAY(wdev, temp, VkPipelineColorBlendAttachmentState" in patch_body, \
    "dual-source blend patch must copy the attachment array before editing"
assert "TEMP_OBJECT(wdev, temp, VkPipelineRasterizationStateCreateInfo" in patch_body, \
    "depth-clip patch must copy the rasterization state before editing"
assert "vk_structure_type_size(item->sType)" in patch_body, \
    "depth-clip patch must deep-copy the whole pNext chain"
assert "TEMP_ALLOC(wdev, temp, VkBaseInStructure" in patch_body, \
    "pNext nodes must be allocated in the temporary object list"
assert "copy->pNext = NULL" in patch_body, \
    "copied pNext nodes must be relinked, not left pointing at caller memory"

# Original wrapper does not advertise VK_EXT_depth_clip_enable to DXVK 1.10.3.
# DXVM did, so D3D11 enabled that extension and hit our depth-clip emulation
# path, which hangs the pipeline compiler on Mali-G615.
phys_c = source("src/vulkan/dxvm/dxvm_physical_device.c")
assert "exts->EXT_depth_clip_enable = false" in phys_c, \
    "DXVK 1.10.3 must not see VK_EXT_depth_clip_enable, matching the original wrapper"

# Bannerlator's X server keeps SYNC fence IDs in a global map. D3D9 teardown
# buffered xcb_sync_destroy_fence without flushing, so D3D11 reused the IDs and
# got BadIDChoice on CreateFence (major 152, minor 14).
destroy_body = function_body(x11_c, "x11_swapchain_destroy")
assert "xcb_flush(chain->conn);" in destroy_body, \
    "swapchain teardown must flush fence destroy requests before the process exits"

# A process that exits without vkDestroySwapchainKHR still leaves its SYNC
# fence IDs registered in Bannerlator's global map. Make AHB fence IDs unique
# per process so a later D3D11 process cannot collide with D3D9's IDs.
assert "getpid()" in x11_c, \
    "AHB SYNC fence IDs must be namespaced by PID"
assert "x11_sync_fence_id(" in ahb_handshake, \
    "AHB image init must use PID-namespaced SYNC fence IDs"

# DXVK should identify the ICD as DXVM(<GPU>) <version> instead of the bare
# driver name, which is what the BCnBench adapter line reports. The name gained
# the version suffix after this contract was first written.
# DXVM_ORIGINAL_BRAND keeps the original wrapper spelling for A/B diagnostics.
assert '"%s(%s) %s"' in phys_c, \
    "physical device name must be a brand prefix, (<GPU>) and the version"
assert 'CHECK_FLAG("DXVM_ORIGINAL_BRAND")' in phys_c, \
    "original-brand diagnostic must be available without changing the default"

# Mesa software WSI is the default path: the native AHardwareBuffer present
# path intermittently froze the display under DXVK 3.1.1, so AHB is now opt-in
# with DXVM_WSI_AHB=1 and unset/0 selects the software path. This contract was
# inverted after it was first written (AHB used to be the default).
instance_c = source("src/vulkan/dxvm/dxvm_instance.c")
assert 'if (ahb && strcmp(ahb, "1") == 0)' in instance_c, \
    "DXVM_WSI_AHB=1 must opt into the native AHB path"
assert 'if (!ahb || strcmp(ahb, "0") == 0)' in instance_c, \
    "unset DXVM_WSI_AHB must select Mesa software WSI"
assert 'setenv("MESA_VK_WSI_DEBUG", "sw", overwrite)' in instance_c, \
    "software WSI default must set MESA_VK_WSI_DEBUG=sw"

# Both switch sites in wsi_common.c must wire WSI_IMAGE_TYPE_AHB.
common_c = source("src/vulkan/wsi/wsi_common.c")
assert common_c.count("case WSI_IMAGE_TYPE_AHB:") >= 2, \
    "wsi_common.c is missing WSI_IMAGE_TYPE_AHB wiring"

# The AHB blit swapchain reuses wsi_cmd_blit_image_to_image(); a DXGI-only
# assert there aborts vkCreateSwapchainKHR before any image is presented.
blit_image_body = function_body(common_c, "wsi_cmd_blit_image_to_image")
assert "WSI_IMAGE_TYPE_AHB" in blit_image_body, \
    "image-to-image blit rejects the AHB swapchain image type"
assert "assert(info->image_type == WSI_IMAGE_TYPE_DXGI);" not in blit_image_body, \
    "image-to-image blit still asserts the DXGI-only image type"

# A failed swapchain creation must not leave the caller's output handle
# uninitialized.  WineVulkan turns garbage handle use into 0xc0000005.
swapchain_body = function_body(x11_c, "x11_surface_create_swapchain")
handle_set_at = swapchain_body.find("*swapchain_out = VK_NULL_HANDLE;")
first_if_at = swapchain_body.find("if (")
assert 0 <= handle_set_at < first_if_at, \
    "x11_surface_create_swapchain must initialize the output handle to VK_NULL_HANDLE"

print("PASS: AHB WSI contract")
