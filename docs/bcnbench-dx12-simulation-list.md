# BCnBench DX12 simulation list (revised)

Goal (milestone A): `BCnBench --api=dx12` runs end-to-end under
Bannerlator with the DXVM wrapper and simulates the D3D12 surface real
games use, so failures appear in BCnBench first. Companion document:
`vkd3d-dx12-requirements.md` (requirements and gap analysis).

Conventions: every item ends in a PASS/FAIL row in the DX12 RESULT
file, capability facts go to the Caps file, and nothing in this list
may crash the process; unsupported paths report `skipped=1` with a
reason. Implement in the order below: each phase only needs the
previous ones.

Sequencing note: the launcher redesign (API tabs, simplified cards)
and 5-language UI localization are separate milestones after this
suite works on the current launcher. Tab state, when it comes, caches
probed data only, never live device objects. Localization must keep
RESULT/Caps logs 100% English; add a host test that fails if any UI
string leaks into those files, and defer Linux Arabic shaping until
the Windows RTL path is proven.

## Phase 0: device probe (mirror the vkd3d-proton hard list)

- [ ] Create the D3D12 device on the DXGI adapter vkd3d picks, at
      feature level 12_0, and record the outcome as a Phase 0 row:
      negotiated level on success, or the exact HRESULT on failure.
      Detailed translator-side reasons are read from the Bannerlator
      logs, not captured by the app.
- [ ] Dump a Caps block with one line per hard requirement, in the
      same style as the existing DX11/DX12 caps output:
      `apiVersion`, descriptor indexing features (all bits),
      update-after-bind descriptor limits per type, sampler mirror
      clamp, shader draw parameters, robustness2 trio
      (robustBufferAccess2, robustImageAccess2, nullDescriptor),
      push descriptor, maintenance5, maintenance6,
      vertex attribute divisor, transform feedback queries,
      texel buffer single-texel alignment. Annotate each line with
      the Vulkan requirement it corresponds to (static mapping, for
      example ResourceBindingTier 3 comes from descriptor indexing
      plus update-after-bind limits), so a missing D3D12 capability
      names the likely Vulkan-side cause.
- [ ] Query feature structs version-safely: only request
      `CheckFeatureSupport` structs the negotiated device supports,
      and treat a FAILED return per struct as "unsupported" for that
      row instead of aborting the probe.
- [ ] Dump D3D12-side tiers as vkd3d reports them:
      ResourceBindingTier, maximum root signature dwords,
      TypedUAVLoadAdditionalFormats count,
      ConservativeRasterizationTier, TiledResourcesTier,
      shader model table (6.0/6.2/6.6/6.7 rows).
- [ ] PASS condition: device creation was attempted and its result
      row written, and the caps block is written even when
      individual features are missing.

## Phase 1: descriptor heaps (bindless surface)

- [ ] Allocate a CBV/SRV/UAV heap and a sampler heap; report their
      supported sizes from `GetCapability` queries.
- [ ] Heap stress ladder: 1K, 64K, then 1M descriptors, where each
      rung is capped by the update-after-bind limits from Phase 0
      (never purely by `--dx12-heavy`); a rung the device cannot
      allocate is `skipped=1` with the limit as the reason.
- [ ] Fill SRV entries (textures and buffers), bind the heap as a
      descriptor table, and read selected entries back from a
      compute shader by heap index (non-uniform indexing path). Use
      `cs_6_5` DXIL blobs for this; SM 6.5 is the floor for heap
      indexing and keeps the requirement minimal.
- [ ] Partially bound / variable descriptor count: bind a table
      larger than the used range and a runtime-sized array.
- [ ] PASS condition: readback values match what was written, per
      ladder step, with the achieved heap size in the result row.

## Phase 2: root signatures like games write them

- [ ] Root signature with descriptor tables (CBV, SRV, UAV), one
      32-bit root constant block of 64 dwords (the 256 byte ceiling),
      and static samplers. If the Phase 0 maximum is below 64 dwords,
      this row is `skipped=1` with that cap as the reason.
- [ ] Render one textured quad through it and read back pixels.
- [ ] A second signature using root descriptors (CBV/SRV/UAV roots)
      instead of tables, same readback check.
- [ ] PASS condition: both signatures render correctly; wrong results
      are failures, missing support is `skipped=1` with the caps line
      that explains it.

## Phase 3: fences, timelines, and queue families

- [ ] Signal fence values from the graphics queue, wait on CPU with
      a bounded timeout, assert observed value monotonicity.
- [ ] Cross-queue: compute queue signals, graphics queue waits, then
      a graphics dispatch reads the result.
- [ ] Async compute: heavy dispatch on the compute queue, barrier,
      graphics pass consumes the buffer; verify contents.
- [ ] Every wait uses the bounded timeout guard (5,000 ms default);
      on expiry the row fails and names the phase and queue that
      timed out, instead of hanging the suite.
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
      the device advertises it (capability query first, so the DXIL
      blob is never submitted to a device without mesh support);
      expected on Mali today: absent.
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
