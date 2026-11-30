#!/usr/bin/env python3
"""Regression: clip/cull/multiViewport must not be faked without patched SPIR-V tools.

Break caught: advertising these features while lower_eliminate_clip_distance()
is a pass-through makes DXVK emit raw BuiltIn ClipDistance SPIR-V that Mali
discards. The real C preprocessor is exercised on the real source block so both
compile-time branches are checked, not just the presence of a string.
"""
from pathlib import Path
import subprocess
import tempfile

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")

start_marker = "supported_features->geometryShader = true;"
end_marker = "supported_features->shaderCullDistance = true;"
start = src.index(start_marker)
end = src.index(end_marker, start)
end = src.index("#endif", end) + len("#endif")
block = src[start:end]

TU = """struct vk_features {
   int geometryShader, presentId, multiViewport, depthClamp, depthBiasClamp;
   int memoryMapPlaced, memoryUnmapReserve, textureCompressionBC;
   int fillModeNonSolid, shaderClipDistance, shaderCullDistance;
};
void apply(struct vk_features *supported_features) {
%s
}
""" % block

GATED = ("multiViewport", "shaderClipDistance", "shaderCullDistance")
UNGATED = ("geometryShader", "presentId", "depthClamp", "depthBiasClamp",
           "memoryMapPlaced", "memoryUnmapReserve", "textureCompressionBC",
           "fillModeNonSolid")


def preprocess(with_patched_tools):
    with tempfile.TemporaryDirectory(dir="/tmp/opencode") as tmp:
        path = Path(tmp) / "feature_block.c"
        path.write_text(TU)
        cmd = ["cc", "-E", "-P"]
        if with_patched_tools:
            cmd.append("-DDXVM_USE_PATCHED_SPIRV_TOOLS")
        cmd.append(str(path))
        return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


through = preprocess(False)
patched = preprocess(True)

for feature in GATED:
    assignment = "supported_features->%s = true;" % feature
    assert assignment not in through, (
        "%s is advertised without patched SPIRV-Tools; DXVK will emit raw ClipDistance"
        % feature
    )
    assert assignment in patched, (
        "%s must still be advertised when SPIRV-Tools lowering is available" % feature
    )

for feature in UNGATED:
    assignment = "supported_features->%s = true;" % feature
    assert assignment in through, "unexpectedly disabled in pass-through build: %s" % feature
    assert assignment in patched, "unexpectedly disabled in patched build: %s" % feature

print("PASS: clip/cull/multiViewport spoof is gated by DXVM_USE_PATCHED_SPIRV_TOOLS")
