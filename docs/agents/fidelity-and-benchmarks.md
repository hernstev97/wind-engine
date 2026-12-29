# Fidelity Standard & Phase 0 Benchmark Contract

## Visual Fidelity Baseline

1. **Color & Lighting:** Scene-linear pipeline with **AgX tonemapping**, physical **Hillaire/Bruneton sky atmosphere**, three stable directional shadow cascades with PCSS, screen-space sun contacts and **GTAO**.
2. **Calibrated PBR:** Verified 4K scan assets (CC0 / licensed glTF 2.0 + PNG/KTX2). Offline importer checks meter scale, Z-up axis conversion `(x, -z, y)`, normals, UVs, and material slots, and aborts on missing license manifest entries.
3. **Triplanar Terrain Shading:** Active from day one so steep slopes and future 3D voxel/SDF cuts never stretch UVs.
4. **Reference-Lock Verification:** Every visual milestone freezes a target reference image at matched sun angle and gameplay distance. `rendercheck` outputs three synchronized 960×540 views (color PNG, linear Float32 depth in meters, UInt32 object IDs) plus debug passes (Albedo, Roughness, Normal, Lighting) in `< 2.0 s`.

All visual look-development and water test scenes must use the
[4K CC0 nature library](nature-assets.md) for visible rock, bank and bed
surfaces. Keep low-poly heightfield blocks and proxy shapes out of beauty views.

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

## Phase 0 GPU Pass Budget (P95 unless specified, 1080p)

| Pass | Budget |
| --- | ---: |
| Upload, compute culling & indirect draw lists | 0.6 ms |
| Shadows | 1.1 ms |
| Terrain, bridge, rock, sphere/robot & direct lighting | 1.8 ms |
| Compute grass (wind + persistent trails) | 1.8 ms |
| Static lake & sky (WIND-9) | 1.0 ms |
| Integrated atmospheric volume (WIND-29, inside total) | 0.8 ms |
| Post-processing & output | P50 ≤ 0.700 ms **and** P95 ≤ 1.100 ms |
| Unallocated reserve | 1.0 ms |
| **Total (direct GPU timestamp)** | **8.0 ms** |

WIND-23 measured occasional increases of about 0.30–0.40 ms in individual
GPU timestamp intervals during preemption on a shared 120 Hz desktop.
For each launch, sum `gtao + compose + taa_display` per frame. Gameplay
`composite` already includes `taa_display`. The median (mean of sorted
samples 900 and 901, one-based) limits typical shader cost. The nearest-rank
P95 (sample 1,710) independently limits the tail. Both limits are hard.
Keep all 1,800 measurements, including interruptions. Do not pause host
processes, subtract delays or pool launches. The direct frame budget and
all other pass limits remain unchanged.

WIND-29 records `fog_ms` separately. Its P95 ceiling is **0.8 ms**. There is
no additional frame allowance. Use `scripts/bench_atmosphere.py --out runs/optics-bench`
for the validation probe, motion and scene checks, three validated routes
and nine measured launches in full, rapids, meadow order. Recompute from
the saved reports with `--check runs/optics-bench`. All launches must pass
both post limits, all pass budgets, the allocation and VRAM checks and the
direct frame limits individually. Reconcile all 1,800 timestamp sums per
launch with `gpu_ms` to 1e-8 ms before ranking.

| GPU queries in submission order | Charge |
| --- | --- |
| 0 → 1 | Preparation, including any particle update or field upload |
| 1 → 11 → 2 | Grass cull, then shadow atlas. Without grass the atlas starts at 1 |
| 2 → 3 | Reflection |
| 3 → 12 → 13 → 4 | Opaque with grass draw (12 → 13) removed. Without grass use 3 → 4 |
| 4 → 8 → 9 | Water snapshot and draw, including resolved-depth mist when active |
| 9 → 5 | Final resolve, charged to scene alongside opaque |
| 5 → 6 | GTAO |
| 6 → 37 → 38 → 39 | GI, sun contacts, then froxel integration including its sampled transition |
| 39 → 10 | Composition including separate receiver and spray volume lookups |
| 10 → 7 | Temporal reconstruction, metering, bloom, display transform |
| 0 → 7 | Direct GPU total |

An inactive GI, contact or fog interval reports exactly zero and the next
interval starts at the last active boundary. Post comprises 5 → 6 and
39 → 7 with all passes enabled. Bloom and metering stay in post. Rapids
charges particle work to water and subtracts it from preparation exactly
once. Keep the 1.8 ms scene and opaque limits, 1.8 ms grass limit and
1.0 ms lake or 3.5 ms rapids water limits. See the
[atmosphere checks](rendercheck.md#atmosphere-and-optics-wind-29).

WIND-28 gates **shadow maps plus screen-space contacts at P95 ≤ 1.2 ms**.
Add the shadow raster interval and `contact_ms` of the **same frame** before
ranking all 1,800 samples in each launch. Retain the 1.1 ms shadow map limit.
The contact interval starts after GI and ends at the sampled-image transition.
Receiver-side PCSS runs inside the existing shading passes and is charged
there. The combined interval does not measure that filtering separately.
Keep all three launches per scene, both post limits and direct 8 ms total.
See [shadow controls and measurements](rendercheck.md#directional-shadows-wind-28).

WIND-27 additionally gates **GI P95 ≤ 1.2 ms** at 1920×1080 with TAA.
This diagnostic ceiling shares the existing 8.0 ms frame. It grants no
extra frame time or changes to the limits above. Measure the GPU interval
from the end of GTAO through tracing, bilateral reconstruction and the
transition to sampled GI. Record all 1,800 values as `gi_ms` per launch.
The final blend and TAA/display remain charged to post. Use direct frame
timestamps for the total. Do not sum independently ranked percentiles.
Keep all three consecutive launches, including failed subpasses. Compare
the grass scene with and without the placement in `examples/gi/boulder.json`
and run the WIND-25 benchmark separately. See [GI controls](rendercheck.md#diffuse-global-illumination-wind-27).

The local particle patch (WIND-24) replaces the static lake. Its alternative
water P95 limits on the RTX 4070 Ti are **1.2 ms at 64k, 2.0 ms at 128k,
3.5 ms at 250k**. Charge all substeps, reconstruction, field transfer, opaque
snapshot and surface shading per frame before taking the percentile. The sky
lookup is warm. Stone wetness remains in opaque shading. Larger tiers need
measured slack elsewhere in the scene. The direct 8.0 ms frame limit, native
1080p at 100 FPS, frame stability and memory gates above still apply to every
tier. Report AA mode explicitly and keep failed runs. See the [flume protocol](rendercheck.md#particle-overwash-wind-24).

## Hard VRAM Guard

Check `max(vma_and_direct_bytes, vk_heap_usage)` before every local GPU block allocation and once per frame against `VkPhysicalDeviceMemoryBudgetPropertiesEXT`. Exceeding `4.0 GiB` or dropping below `1.0 GiB` remaining budget rejects the allocation, exits with code `4`, and preserves the last valid state.

## Review evidence

### Offline diagnostics

Run these at the repository root. They never start a graphics process.

```sh
python3 scripts/verify_cpu.py --setup
python3 scripts/wind_sim_probe.py --out runs/meadow
python3 scripts/wind_sim_probe.py --check runs/meadow
python3 scripts/inspect_diff.py a.png b.png --montage --timings report.json --out runs/diff
python3 -m unittest discover -s tests/tools -v
```

* Omit `--setup` after installing the [CPU dependencies](dependencies.md). The four presets use
  `build/verify-cpu/` with graphics off. See `runs/verify_cpu.json` for tests, tool exits, links,
  text privacy and active P95. After 3,600 calm ticks the excited grid must settle without
  nonfinite values, residuals or subnormals. Its P95 over 300 steps must stay within 2× an
  identical never-excited control. `--privacy-only` scans tracked and unignored text.
* The simulation probe samples and checks the field, front and six planks. The 2 s limit includes
  any helper build with Clang. It reports sampling, encoding, file I/O and readback separately.
  `--check` rereads the three CSV/SVG pairs without rewriting.
* The diff needs NumPy and Pillow. Use PNG/WebP or linear Rec.709 EXR (OpenEXR Python bindings)
  and little-endian `.rgba16f.bin` (`--size 960x540`). RGB8 statistics cover all channels,
  using a fixed `(x/(1+x))^(1/2.2)` preview for HDR. The heatmap uses the largest channel error.
  HDR adds absolute linear error and signed EV (B minus A, blue darker, orange brighter,
  luminance floor 1e-6). Defaults reject MAE > 2, peak > 64, more than three 8-connected
  pixels at ≥ 16, linear peak > 0.25 or |EV| > 1. See `--help` for overrides. Exit 3 preserves
  the maps and `report.json`. Boxes use top-left coordinates with exclusive right/bottom edges.
  `--timings` also works alone on saved capture/build reports. Missing phases stay unmeasured.
  Readback or file I/O warns at ≥ 100 ms, > 3× median above 10 ms or ≥ 40% of wall time above 25 ms.

### Visible changes

Run `scripts/wind_doctor.py` after the release build to check the real device,
heap budget and sync hazard. Use `scripts/acceptance_bundle.py` to freeze the
[measured end-to-end change](anti-friction-rules.md#end-to-end-proof-for-every-visible-thread)
and benchmark runs for both reviewers. See the [commands](../../README.md#acceptance-and-review).

### WIND-24 flume measurements

RTX 4070 Ti, native 1920 × 1080 TAA, three alternating launches per tier,
300 warmup and 1,800 measured frames each. Each column gives the highest
nearest-rank P95 in ms across the three launches, except minimum mean FPS.
Stage percentiles are independent. Compute includes the field copy. Water
adds the opaque snapshot and surface draw before percentile calculation.

| Particles | Hash | Scan/sort | Density | Forces | SDF | Reconstruction | Compute | Water | Frame GPU | FPS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64k | 0.0082 | 0.0154 | 0.0174 | 0.0383 | 0.0061 | 0.4116 | 0.4949 | 0.9246 | 2.3447 | 526.3 |
| 128k | 0.0113 | 0.0236 | 0.0328 | 0.0734 | 0.0072 | 0.4096 | 0.5758 | 0.9324 | 2.3750 | 508.0 |
| 250k | 0.0225 | 0.0543 | 0.1505 | 0.2785 | 0.0266 | 0.2724 | 0.8381 | 1.2724 | 2.6705 | 452.4 |

Peak local memory during these runs was 393,216,000 bytes. The separate 64k 4× MSAA
comparison **missed** the water target at 1.638 ms. Keep the two AA paths
separate. These numbers cover the closed flume with a fixed sun and camera.
In the 600-tick sweep particle volume drift was zero for all tiers. Maximum
display-volume discrepancies were 2.07%, 1.83% and 1.21%, respectively.

### WIND-30 · native cliff valley

Use the [valley capture recipe](rendercheck.md#wind-30-valley-visibility).
Count the full-resolution scan instances once. The 82 authored placements
have 5,822,716 source triangles. The candidate buffer holds 218,099
clusters including all three levels. Report selected clusters separately
from total candidates, deferred work separately from net occlusion, and
submitted triangles separately from source triangles. The unculled
control retains the same projected-size LOD selection.

The RTX 4070 Ti contract is three new 1920×1080 TAA starts, 300 warm-up
frames and 1,800 moving frames each. Require ≥100 FPS, GPU P95 ≤8 ms,
frame P99 ≤16.67 ms, peak VRAM ≤4 GiB, ≥1 GiB headroom and zero steady
heap calls. Run synchronization validation separately. The offline gate
rejects reused traces, inactive effects, invalid visibility partitions,
absent pass-two recovery and any depth or ID difference. Require at least
10% additional rejection among frustum survivors. For the 48-frame
approach the central 144×96 crop must cross from under 5% to at least
99% full detail. Limit the largest step to six percentage points and
the mean absolute RGB8 change to three codes per frame.

Measured with the allocation probe and the default valley route:

| Start | FPS | GPU P95 ms | Frame P99 ms | Peak bytes | Steady calls |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 262.80 | 4.237 | 4.450 | 2,225,209,344 | 0 |
| 2 | 262.08 | 4.268 | 4.407 | 2,225,209,344 | 0 |
| 3 | 262.30 | 4.266 | 4.640 | 2,225,209,344 | 0 |

Each run selected 189,122,274 clusters over 1,800 frames. Frustum
rejection removed 49,555,290 and cones removed 9,884,124. The two depth
passes removed another 91,886,630 after restoring 404,871. Total rejection
was 80.01% of selected clusters, or 72.92% additional rejection among
frustum survivors. The main view submitted 1,008,080 cliff triangles per
frame on average. Its scene interval peaked at 2.149 ms P95.

At a 77.77° turn the second pass contributed 13,686 visible pixels.
All 16,588,800 samples matched the unculled reference in ID and depth.
The LOD approach matched another 99,532,800 samples and showed at most
4.53 percentage points of change and 1.30 mean RGB8 codes per step.
At 13 and 65 equal-depth intersections respectively a different instance
won the depth test. The winning level never differed on the same instance.

For the existing full, rapids and meadow workloads use
`python3 -B scripts/bench_atmosphere.py --out runs/regression` and
`python3 -B scripts/bench_atmosphere.py --check runs/regression`.
All nine regular starts passed. Across them the minimum was 215.62 FPS
and the maxima were 4.962 ms GPU P95, 5.307 ms frame P99, 0.141 ms fog,
0.572/0.821 ms post P50/P95, 0.737 ms atlas plus contacts, 0.336 ms GI,
1.516 ms opaque and 1.581 ms scene. The 1.8 ms opaque/scene regression
limit applies to those three existing workloads.

## WIND-19 underwater acceptance

Run the [underwater controls](rendercheck.md#underwater-optics) before
timing. Require the flat transition within 0.5° of asin(1/1.333), sky
at 47°, no air transmission from 50°, and a reflected rock that vanishes
when either the model or the mirror is removed. Reconstruct incidence
from the packed wave normals and reject a fixed window. Compare linear
HDR at known path lengths with zero, one and two traversals. The single
traversal must fit both the stone and the interface with per-channel RMS
error below 0.001 and at least tenfold separation from both controls.
Adding the submerged rock must leave all shared air paths unchanged.
In the flat upward shot all refracted land must connect to the rim.

The 480-frame dive must cross twice, have no empty rows, and keep the
projected waterline and held RGB edge within one pixel. Require zero
accepted history in the guard, active TAA elsewhere, and exact agreement
with the no-TAA control across the wet side plus eight air rows. Report
any one-code deviations farther into the dry region. Check the 250k
upper and lower pools, air below the datum and dry grid exterior separately.
Require complete coverage and correct underside classification in both
pools, with a mirror hit on every TIR pixel. The upper view contains
open sky. The lower view looks into the enclosed canyon wall.

```bash
python3 -B scripts/bench_underwater.py --out runs/underwater
python3 -B scripts/bench_underwater.py --check runs/underwater
python3 -B scripts/bench_atmosphere.py --out runs/regression
python3 -B scripts/bench_atmosphere.py --check runs/regression
```

The lake route uses a submerged moving 537 kg sphere, a scanned boulder
and an upward camera. The pilot must resolve both transmission and
reflected geometry. Run sync validation separately from three independent
1,800-frame launches per workload. Keep 1080p TAA, 100 FPS minimum,
GPU P95 at most 8 ms and frame P99 at most 16.67 ms. In milliseconds,
the P95 ceilings are 0.8 for fog, 1.1 for post (also P50 ≤0.700),
1.2 each for atlas plus contacts and GI, 1.8 each for opaque and scene,
and 1.0 for lake water or 3.5 for rapids. Charge reflection and field
upload to water. Require zero steady heap calls, ≤4 GiB peak VRAM
and ≥1 GiB headroom. Keep the original three full, three rapids and
three meadow starts independent of the underwater starts.
