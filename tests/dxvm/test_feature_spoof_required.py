#!/usr/bin/env python3
"""Regression: DXVK 1.10.3 requires clip/cull distance features for every D3D11 feature level.

Break caught: hiding shaderClipDistance/shaderCullDistance makes DXVK reject
FL 11_0, 10_1 and 10_0 with "Requested feature level not supported". The real C
preprocessor is exercised on the real source block so the advertised features
are checked in both possible build configurations.
"""
from pathlib import Path
import subprocess
import tempfile

MESA_ROOT = Path(__file__).resolve().parents[2]
src = (MESA_ROOT / "src/vulkan/dxvm/dxvm_physical_device.c").read_text(errors="replace")

start_marker = "supported_features->geometryShader = true;"
end_marker = "supported_features->shaderCullDistance = true;"
start = src.index(start_marker)
end = src.index(end_marker, start) + len(end_marker)
block = src[start:end]
if "#ifdef" in block:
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

REQUIRED = ("multiViewport", "shaderClipDistance", "shaderCullDistance")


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

for feature in REQUIRED:
    assignment = "supported_features->%s = true;" % feature
    assert assignment in through, (
        "%s must be advertised; DXVK 1.10.3 rejects every D3D11 feature level without it"
        % feature
    )
    assert assignment in patched, (
        "%s must remain advertised when SPIRV-Tools lowering is enabled" % feature
    )

print("PASS: clip/cull/multiViewport stay advertised for DXVK 1.10.3")
