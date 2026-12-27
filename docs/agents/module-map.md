# Module map

Start with [AGENTS.md](../../AGENTS.md). This page describes the build graph
and public interfaces. The [architecture laws](architecture-laws.md) also
cover planned systems. Run commands below from the repository root.

## CPU graph

Public includes below are relative to each module's `include/wind/` directory.
Dependencies are direct CMake links. Keep external SDK types out of public headers.

| Target | Headers or entry point | Dependencies and responsibility |
| --- | --- | --- |
| [`world_core`](../../engine/world_core/include/wind/world) | `world/world.hpp`, `world/terrain.hpp` | Private nlohmann/json. Owns transactions, snapshots, chunk meshes, queries and atomic scene saves. |
| [`sim_core`](../../engine/sim_core/include/wind/sim) | `sim/simulation.hpp` | Public `world_core`, private Jolt and optional static physics extension. Terrain bodies, spheres, handles and contacts at 60 Hz. |
| [`nature_sim`](../../engine/nature_sim/include/wind/nature) | `nature/types.hpp`, `nature/wind_field.hpp`, `nature/meadow.hpp`, `nature/surface_loads.hpp`, `nature/bridge.hpp` | No linked engine or vendor library. Wind schedules, springs, tracks, beam response and break events. |
| [`placement_core`](../../engine/placement_core/include/wind/placement) | `placement/path_spline.hpp`, `placement/prop_placer.hpp`, `placement/bridge_assembly.hpp` | Public `world_core` and `nature_sim`. Project paths, check pivots and route moving loads to six supports. Only the Jolt integration test links the physics SDK directly. |
| [`replay_core`](../../engine/replay_core/include/wind/replay) | `replay/status.hpp`, `replay/save_package.hpp`, `replay/replay_tape.hpp`, `replay/camera_sync.hpp` | Public `sim_core`, private `wind_json`. Versioned saves, prepared input playback and three synchronized camera poses. The host steps physics. |
| [`worldctl`](../../tools/worldctl/main.cpp) | CLI, no public header | `world_core` and nlohmann/json. `replay` applies a command timeline through `World`. It does not step Jolt or load a `ReplayTape`. |

`wind_json` is the interface target behind `nlohmann_json::nlohmann_json`.
The CPU preset needs only the pinned JSON and Jolt sources. Jolt's graphics
backends are disabled. Keep CPU tests, benchmarks and tools independent of
graphics headers, loaders, device access and the GPU lock.

**Terrain boundary.** Only `world_core` reads the terrain samples. Pass
`TerrainChunkMesh`, `Snapshot::raycast` or `Snapshot::surface_below` to consumers.
Hold the immutable snapshot while reading its geometry. Copy borrowed nature
and placement spans before the next update or a cross-thread handoff. Author
integer millimeters in JSON, simulate in meters, use Z up and the XY ground plane.

## Full build only

| Target | Interface | Direct links and use |
| --- | --- | --- |
| [`wind_assets`](../../engine/assets/scan.hpp) | `scan.hpp` | Public `world_core`, private `wind_json` and `wind_sha256`. Verify sources, mesh and cooked textures. |
| [`wind_import`](../../tools/wind_import/main.cpp) | CLI | `wind_assets`, fastgltf, MikkTSpace and `wind_json`. Offline static glTF import. No GPU at runtime. |
| [`platform_pc`](../../engine/platform_pc/include/wind/platform/gpu_lock.hpp) | `wind/platform/gpu_lock.hpp` | No linked engine library. Owns the exclusive machine-wide lock. |
| [`render_vk`](../../engine/render_vk/include/wind/render/renderer.hpp) | `wind/render/renderer.hpp` | Public `world_core` and `platform_pc`, private VMA and `wind_assets`. Slang shaders, Vulkan scene passes, presentation and readback. |
| [`wind_capture`](../../tools/capture) | `application.hpp` for clients, `output.hpp` and `reload.hpp` for implementation | Public `render_vk`, private `wind_assets`, LodePNG and nlohmann/json. Shares scene loading, playback, reload and capture between clients. |
| [`rendercheck`](../../tools/rendercheck/main.cpp) | CLI | `wind_capture`. Three offscreen views of one tick. Requires a GPU even without a window. |
| [`wind_editor`](../../apps/wind_editor/main.cpp) | Desktop entry point | `wind_capture`, volk and Dear ImGui with SDL3. Presents the calibration view and controls. |

[`engine/common/failure.hpp`](../../engine/common/failure.hpp) is a private helper
using `world::Status`. It has no target of its own. The [dependency guide](dependencies.md)
covers the vendor targets and offline setup.

The terrain update in `dd1a947` adds water triangles and shore samples to
`TerrainChunkMesh`, a private `engine/common/fingerprint.hpp` helper and
`contracts.terrain_boundary`. Its `scripts/check_terrain_boundary.py` inspects
the public API and compiled consumers on the CPU. `scripts/verify_terrain.py`
and `acceptance_bundle.py --terrain --label LABEL` require exclusive GPU access.

## Add a CPU module

Create `engine/<module>/CMakeLists.txt` and declare each static library,
executable, test and benchmark with `wind_target`. For example, a module
with a public include tree and tests in `tests/tide` could use the following.

```cmake
add_library(tide STATIC src/tide.cpp)
wind_target(tide)
target_include_directories(tide PUBLIC include)
target_link_libraries(tide PUBLIC world_core)

if(BUILD_TESTING)
  add_subdirectory(../../tests/tide "${PROJECT_BINARY_DIR}/tests/tide")
endif()
```

Call `wind_target` on the test executable in its own directory too. Register
each suite with `add_test`. Declare link dependencies by target name. Directory
discovery is alphabetical, so a sibling may be defined later.

[Root CMake](../../CMakeLists.txt) discovers `engine/*/CMakeLists.txt` on
configure and on Ninja's glob recheck. The ordered `wind_full_dirs` list
reserves the full-build subtrees. A new CPU module needs no central list edit.
The CPU scope of `wind_target` registers targets and applies
`-fno-fast-math -ffp-contract=off -fno-associative-math`. Leave these flags
out of new module files.

[Checks.cmake](../../cmake/Checks.cmake) collects the final source lists and
target files into `wind_modules.json` next to `compile_commands.json`. Sources
are relative to the checkout, binaries to the build. `contracts.toolchain`
checks actual flags, source coverage, Jolt, sccache and mold.
`contracts.cpu_links` audits the same targets plus Jolt with `nm` and `ldd`.
Run [the CPU gate](anti-friction-rules.md#cpu-iteration) before handoff.

## Checks and evidence

| Scope | Command or script | Evidence |
| --- | --- | --- |
| CPU | `python3 scripts/verify_cpu.py` | All four presets with graphics off, CTest, links, sanitizers, active workload, decay, format, tidy and privacy in `runs/verify_cpu.json`. |
| CPU | `python3 scripts/tidy.py clang-tidy build/cpu-only --cpu-only --changed origin/main -j 4` | Changed units and transitive header consumers. Omit `--changed` for all CPU units. Omit both filters for all project units in the database. |
| CPU | `python3 scripts/wind_sim_probe.py --out runs/meadow`, then `--check runs/meadow` | Field, turning front and bridge CSV/SVG pairs. The second command reads them back. |
| CPU | `python3 -m unittest discover -s tests/tools -v` | CLI and negative controls, including a real four-preset run. `contracts.build_tools` runs just the build-tool cases. |
| CPU | `scripts/check_build.py`, `check_cpu.py`, `check_headers.py`, `test_setup_deps.py`, `test_physics_option.py` | CTest contracts for compile lines, links, standalone headers, dependency tampering and the optional extension. `bench_rebuild.py` measures 30 private edits in a disposable tree. |
| Offline files | `python3 scripts/inspect_diff.py a.png b.png --montage --out runs/diff` | Pixel differences and heatmaps. `--timings report.json` can run alone. See [formats and thresholds](fidelity-and-benchmarks.md#offline-diagnostics). |
| Offline files | `scripts/acceptance_bundle.py --verify BUNDLE --sha256 PIN` or `--compare OLD NEW` | Check a frozen manifest against an external pin or compare two manifests. |
| Full build, offline | `scripts/test_import.py`, `test_scan.py`, `setup_pbr.py --verify-only` | Validate import failures, mesh readback and the cached package. `render_reference.py` creates independent CPU Cycles references. |
| Exclusive GPU | `scripts/wind_doctor.py`, `verify_gpu.py`, `bench_capture.py`, `verify_pbr.py` | Device, memory, validation hazard, movement, timing and matched image checks. |
| Exclusive GPU | `scripts/acceptance_bundle.py --label LABEL` and `scripts/test_acceptance.py` | Create a review snapshot or exercise tamper controls and the live doctor. [Review procedure](../../README.md#acceptance-and-review). |

For GPU work, close competing clients first. Contention must return
`GPU_BUSY` (exit 5). Never delete or bypass the lock. A CPU-only task must
skip the doctor, both graphics clients, GPU tests, bundle creation and the
live acceptance test. Only a separate [visual proof](anti-friction-rules.md#end-to-end-proof-for-every-visible-thread)
can establish that an effect appears on screen.
