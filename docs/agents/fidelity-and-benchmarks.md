# Fidelity Standard & Phase 0 Benchmark Contract

## Visual Fidelity Baseline

1. **Color & Lighting:** Scene-linear pipeline with **AgX tonemapping**, physical **Hillaire/Bruneton sky atmosphere**, directional shadow map, and **GTAO/SSAO** contact shadows.
2. **Calibrated PBR:** Verified 4K scan assets (CC0 / licensed glTF 2.0 + PNG/KTX2). Offline importer checks meter scale, Z-up axis conversion `(x, -z, y)`, normals, UVs, and material slots, and aborts on missing license manifest entries.
3. **Triplanar Terrain Shading:** Active from day one so steep slopes and future 3D voxel/SDF cuts never stretch UVs.
4. **Reference-Lock Verification:** Every visual milestone freezes a target reference image at matched sun angle and gameplay distance. `rendercheck` outputs three synchronized 960×540 views (color PNG, linear Float32 depth in meters, UInt32 object IDs) plus debug passes (Albedo, Roughness, Normal, Lighting) in `< 2.0 s`.

## Phase 0 Hard Gates (Linux / Vulkan 1.3 / RTX 4070 Ti)

| Metric | Pass Threshold |
| --- | --- |
| Incremental C++20 build (30 private edits) | P95 `< 3.0 s` |
| Warm scene edit (30 edits: shore, path, density) | P95 `<= 250 ms` to visible new revision |
| Cold-process `rendercheck` (3 views + depth + IDs + report, 30 warm-cache starts) | P95 `< 2.0 s` |
| 1080p native gameplay (3× 1,800 frames after 300 warmup, no VSync/upscaling/validation) | Mean `>= 100 FPS`, GPU P95 `<= 8.0 ms`, Frame P99 `<= 16.67 ms`, no repeated `> 33.33 ms` spike |
| CPU simulation / render-prep | Each P95 `<= 3.0 ms` |
| VRAM ceiling & stability | App `<= 4.0 GiB` local VRAM, `>= 1.0 GiB` free headroom, `0` OOM, `<= 64 MiB` drift across 30 reload cycles (non-monotonic medians) |
| Vulkan validation | `VK_LAYER_KHRONOS_validation` + `validate_sync=true`: `0` errors, `0` open warnings, mandatory negative sync-hazard test |
| Active effect proof (grass wind) | `>= 100,000` valid blades, `>= 25,000` drawn in close view, `>= 90%` visible untouched blades deflect `>= 1 cm` |

## Phase 0 GPU Pass Budget (P95, 1080p)

| Pass | Budget |
| --- | ---: |
| Upload, compute culling & indirect draw lists | 0.6 ms |
| Shadows | 1.1 ms |
| Terrain, bridge, rock, sphere/robot & direct lighting | 1.8 ms |
| Compute grass (wind + persistent trails) | 1.8 ms |
| Water & sky | 1.0 ms |
| Post-processing (AgX, GTAO) & output | 0.7 ms |
| Unallocated reserve | 1.0 ms |
| **Total (direct GPU timestamp)** | **8.0 ms** |

## Hard VRAM Guard

Check `max(vma_and_direct_bytes, vk_heap_usage)` before every local GPU block allocation and once per frame against `VkPhysicalDeviceMemoryBudgetPropertiesEXT`. Exceeding `4.0 GiB` or dropping below `1.0 GiB` remaining budget rejects the allocation, exits with code `4`, and preserves the last valid state.

## Review evidence

Run `scripts/wind_doctor.py` after the release build to check the real device,
heap budget and sync hazard. Use `scripts/acceptance_bundle.py` to freeze the
[measured end-to-end change](anti-friction-rules.md#end-to-end-proof-for-every-visible-thread)
and benchmark runs for both reviewers. See the [commands](../../README.md#acceptance-and-review).
