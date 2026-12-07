# BCnBench DX12 simulation list

Goal (milestone A): `BCnBench --api=dx12` runs end-to-end under
Bannerlator with the DXVM wrapper and simulates the D3D12 surface real
games use, so failures appear in BCnBench first. Companion document:
`vkd3d-dx12-requirements.md` (requirements and gap analysis).

Conventions: every item ends in a PASS/FAIL row in the DX12 RESULT
file, capability facts go to the Caps file, and nothing in this list
may crash the process; unsupported paths report `skipped=1` with a
reason. Implement in the order below: each phase only needs the
previous ones.

## Phase 0: device probe (mirror the vkd3d-proton hard list)

- [ ] Create the D3D12 device on the DXGI adapter vkd3d picks, at
      feature level 12_0, and log the negotiated level.
- [ ] Dump a Caps block with one line per hard requirement, in the
      same style as the existing DX11/DX12 caps output:
      `apiVersion`, descriptor indexing features (all bits),
      update-after-bind descriptor limits per type, sampler mirror
      clamp, shader draw parameters, robustness2 trio
      (robustBufferAccess2, robustImageAccess2, nullDescriptor),
      push descriptor, maintenance5, maintenance6,
      vertex attribute divisor, transform feedback queries,
      texel buffer single-texel alignment.
- [ ] Dump D3D12-side tiers as vkd3d reports them:
      ResourceBindingTier, maximum root signature dwords,
      TypedUAVLoadAdditionalFormats count,
      ConservativeRasterizationTier, TiledResourcesTier,
      shader model table (6.0/6.2/6.6/6.7 rows).
- [ ] PASS condition: device creation succeeds and the caps block is
      written even when individual features are missing.

## Phase 1: descriptor heaps (bindless surface)

- [ ] Allocate a CBV/SRV/UAV heap and a sampler heap; report their
      supported sizes from `GetCapability` queries.
- [ ] Heap stress ladder: 1K, 64K, then 1M descriptors where
      supported. Fill SRV entries (textures and buffers), bind the
      heap as a descriptor table, and read selected entries back from
      a compute shader by heap index (non-uniform indexing path).
- [ ] Partially bound / variable descriptor count: bind a table
      larger than the used range and a runtime-sized array.
- [ ] PASS condition: readback values match what was written, per
      ladder step, with the achieved heap size in the result row.

## Phase 2: root signatures like games write them

- [ ] Root signature with descriptor tables (CBV, SRV, UAV), one
      32-bit root constant block of 64 dwords (the 256 byte ceiling),
      and static samplers.
- [ ] Render one textured quad through it and read back pixels.
- [ ] A second signature using root descriptors (CBV/SRV/UAV roots)
      instead of tables, same readback check.
- [ ] PASS condition: both signatures render correctly; wrong results
      are failures, missing support is `skipped=1` with the caps line
      that explains it.

## Phase 3: fences, timelines, and queue families

- [ ] Signal fence values from the graphics queue, wait on CPU,
      assert observed value monotonicity.
- [ ] Cross-queue: compute queue signals, graphics queue waits
      (`ID3D12CommandQueue` fence waits via `Wait` on the other queue
      path vkd3d exposes), then a graphics dispatch reads the result.
- [ ] Async compute: heavy dispatch on the compute queue, barrier,
      graphics pass consumes the buffer; verify contents.
- [ ] PASS condition: all waits complete with correct values and no
      timeout; record any queue-family fallback vkd3d reports.

## Phase 4: GPU-driven work

- [ ] ExecuteIndirect without predication: argument buffer authored
      on CPU, one draw, readback of an indirect-written counter.
- [ ] ExecuteIndirect with a count buffer, and with predication
      enabled (predicate 0 draws nothing, predicate 1 draws).
- [ ] Multi-draw indirect (several command signatures in one buffer).
- [ ] PASS condition: drawn counters match expectations per case.

## Phase 5: UAV and format edge cases

- [ ] `ClearUnorderedAccessViewUint/Float` on a buffer and a texture
      viewed without format (typeless UAV), then read back.
- [ ] Typed UAV load (`ReadWithoutFormat` equivalents) across the
      format set vkd3d-proton expects, including BCn formats; report
      per-format supported/not-supported instead of failing creation.
- [ ] Append/consume structured buffer round-trip in a compute shader.
- [ ] PASS condition: clears and round-trips match; unsupported
      formats are rows with `skipped=1`, not aborts.

## Phase 6: typeless depth-stencil

- [ ] Create a typeless D24S8 texture, make depth-only and
      stencil-only views, render depth, read back and compare.
- [ ] Depth readback through a copy to a buffer with row pitch
      handling (this is the DIRECT-map style layout path games hit).
- [ ] PASS condition: depth values match the rendered geometry.

## Phase 7: BCn through DX12 (the wrapper path)

- [ ] Upload BC1, BC2, BC3, BC5 and BC7 textures via copy queues,
      sample them in a shader, read back, and compare with the same
      thresholds the DX11 suite uses (ASTC-aware values).
- [ ] BC4/BC5 SNORM through DX12 as well (SNORM view handling differs
      per API; keep the row separate from DX11).
- [ ] PASS condition: per-format error within threshold; this phase
      is the acceptance test for milestone A together with Phase 0.

## Phase 8: probe-only tiers (report, never fail)

- [ ] Mesh shader capability and a minimal mesh-shader draw only if
      the device advertises it; expected on Mali today: absent.
- [ ] Variable-rate shading tiers (per-draw, per-image) probe.
- [ ] Sampler feedback probe.
- [ ] Ray tracing caps probe (expected absent on Mali; report only).
- [ ] PASS condition: tiers printed in Caps; absence is information,
      not failure.

## CLI integration

- [ ] Phases 0 and 8 run as part of the normal `--full` DX12 suite.
- [ ] Phases 1-7 run under the existing verification flags; add one
      opt-in flag only if runtime cost becomes a problem
      (for example `--dx12-heavy` for the 1M heap ladder), keeping
      default `--full` runs short enough for device testing.
- [ ] Exit codes keep the existing meaning: 0 pass, 1 any executed
      check failed, 2 required capability skipped or bad arguments.
