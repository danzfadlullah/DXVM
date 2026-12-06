#!/usr/bin/env python3
"""Regression: the opt-in graphics pipeline state dump must stay wired in.

Diagnostic build for the AIO/BCnBench D3D9 native crash: with
DXVM_LOG_PIPELINE_STATE=1 the wrapper must print the full
VkGraphicsPipelineCreateInfo (pNext chain, rasterization/depth-stencil/blend,
attachment formats, resolved shader modules) right before it calls the driver,
so the last dump before a fault identifies the crashing pipeline.
"""
from pathlib import Path

MESA_ROOT = Path(__file__).resolve().parents[2]
dev = (MESA_ROOT / "src/vulkan/dxvm/dxvm_device.c").read_text(errors="replace")

assert "dxvm_log_graphics_pipeline_state(" in dev, \
    "dxvm_device.c must define the pipeline state dump helper"
assert 'CHECK_FLAG("DXVM_LOG_PIPELINE_STATE")' in dev, \
    "the dump must be gated by DXVM_LOG_PIPELINE_STATE"
assert "dxvm_log_graphics_pipeline_state(i, &create_infos[i])" in dev, \
    "the dump must run for each pipeline right before the driver call"
for field in ("pNext sType=", "raster polygonMode=", "depthStencil depthTest=",
              "colorBlend logicOp=", "stage[%u] stage=0x%x"):
    assert field in dev, f"pipeline dump must log {field!r}"

print("PASS: graphics pipeline state dump is wired in")
