# Module map

Start with [AGENTS.md](../../AGENTS.md). This map covers the build graph,
headless operation (WIND-10), compute grass (WIND-6), unit-07 (WIND-8), lake optics (WIND-9)
and offline review tools. The
[architecture laws](architecture-laws.md) also cover planned systems.
Run commands below from the repository root.

## CPU graph

Public includes below are relative to each module's `include/wind/` directory.
Dependencies are direct CMake links. Keep external SDK types out of public headers.

| Target | Headers or entry point | Dependencies and responsibility |
| --- | --- | --- |
| [`world_core`](../../engine/world_core/include/wind/world) | `world/world.hpp`, `world/terrain.hpp` | Private nlohmann/json. Owns transactions, snapshots, chunk meshes, queries and atomic scene saves. |
| [`sim_core`](../../engine/sim_core/include/wind/sim) | `sim/simulation.hpp`, `sim/ball.hpp`, `sim/robot.hpp` | Public `world_core`, private Jolt, `placement_core`, `wind_json` and optional static physics extension. Terrain bodies, handles, 60 Hz ball and character controllers. |
| [`nature_sim`](../../engine/nature_sim/include/wind/nature) | `nature/types.hpp`, `nature/wind_field.hpp`, `nature/meadow.hpp`, `nature/surface_loads.hpp`, `nature/bridge.hpp` | No linked engine or vendor library. Wind schedules, springs, tracks, beam response and break events. |
| [`placement_core`](../../engine/placement_core/include/wind/placement) | `placement/path_spline.hpp`, `placement/prop_placer.hpp`, `placement/bridge_assembly.hpp`, [`placement/meadow_packer.hpp`](../../engine/placement_core/include/wind/placement/meadow_packer.hpp), `placement/grass_field.hpp` | Public `world_core` and `nature_sim`. Project paths, place props, route loads to six supports, pack and cull grass. Placement tests can link Jolt directly. The library stays independent of the physics SDK. |
| [`replay_core`](../../engine/replay_core/include/wind/replay) | `replay/status.hpp`, `replay/save_package.hpp`, `replay/replay_tape.hpp`, `replay/camera_sync.hpp` | Public `sim_core`, private `wind_json`. Versioned saves, prepared input playback and three synchronized camera poses. The host steps physics. |
| [`worldctl`](../../tools/worldctl/main.cpp) | CLI, `live.hpp` and `live.cpp` | `world_core` and nlohmann/json. `replay` applies commands through `World` without stepping Jolt. The optional [IPC client](command-protocol.md#live-editor-commands) uses the header-only socket path helper. |

`wind_json` is the interface target behind `nlohmann_json::nlohmann_json`.
The CPU preset needs only the pinned JSON and Jolt sources. Jolt's graphics
backends are disabled. Keep CPU tests, benchmarks and tools independent of
graphics headers, loaders, device access and the GPU lock.

**Terrain boundary.** Only `world_core` reads the terrain samples. Pass
`TerrainChunkMesh`, `Snapshot::raycast` or `Snapshot::surface_below` to consumers.
Hold the immutable snapshot while reading its geometry. Copy borrowed nature
and placement spans before the next update or a cross-thread handoff. Author
integer millimeters in JSON, simulate in meters, use Z up and the XY ground plane.

### Terrain, ball and grass

- [`world_core/src/shore.cpp`](../../engine/world_core/src/shore.cpp) derives water
  triangles and connected shore samples. [`engine/common/fingerprint.hpp`](../../engine/common/fingerprint.hpp)
  supplies the shared fingerprint helper. `scripts/check_terrain_boundary.py`
  checks the public API and compiled consumers in `contracts.terrain_boundary`.
- [`sim_core/src/ball.cpp`](../../engine/sim_core/src/ball.cpp) owns the isolated
  `BallRun`. `contact.cpp` checks sampled poses against the authored surface.
  [`tests/sim/ball_test.cpp`](../../tests/sim/ball_test.cpp) covers both routes
  and F9 replay. `reject_offset.py` requires a 50 mm error to fail.
- [`sim_core/src/robot.cpp`](../../engine/sim_core/src/robot.cpp) solves rigid
  leg contact and springs. `simulation.cpp` owns the Jolt capsule and collision
  queries. `decks.hpp` shares bridge supports with the ball. `robot_spec.cpp`
  validates the bind pivots and motion parameters.
- [`tests/sim/robot_test.cpp`](../../tests/sim/robot_test.cpp) checks the transformed
  sole against the terrain triangles and bent planks independently of Jolt.
  It also replays recorded editor controls, tests both signs of a 50 mm collision
  error and counts heap calls during steady ticks.
- [`placement_core/src/meadow_packer.cpp`](../../engine/placement_core/src/meadow_packer.cpp)
  builds 64-byte std430 rows with stable IDs. `GrassTrackHistory` accumulates
  repeated passes. Compare sorted GPU IDs against `GrassFrustumCuller` before
  checking occlusion. [`tests/placement`](../../tests/placement) holds
  `meadow_scene.hpp`, `meadow_packer_tests.cpp`, `meadow_replay.py`,
  `meadow_allocations.cpp` and `meadow_bench.cpp`. The fixture packs 106,120
  instances and selects 44,036 roots. See the [layout and lifetime rules](../../engine/placement_core/README.md#grass-upload-and-cpu-visibility).
- [`placement_core/src/grass_field.cpp`](../../engine/placement_core/src/grass_field.cpp)
  owns a 256 × 256 `Meadow`, a `WindField` gust schedule and the packer.
  [`BallRun::advance_tracked`](../../engine/sim_core/src/ball.cpp) reports the
  post-solve terrain impulse and contact point each tick. `Playback` passes
  that load to `GrassField::step` even when it batches several ticks before
  one `pack`. Free flight ends the sweep. Plank reactions stay on the bridge.
- [`nature_sim/src/track_history.cpp`](../../engine/nature_sim/src/track_history.cpp)
  holds the pressure history. With `MeadowConfig::accumulate_tracks` enabled,
  `Meadow::read()` exposes cumulative depth directly. The external
  `placement::GrassTrackHistory` alias still accepts consecutive raw fields.
  [`grass_field_tests`](../../tests/placement/grass_field.cpp) checks every
  anchor, the return pass, allocation count, deck masks and edge coordinates.

## Asset tools and full build

The first two targets and `rock_tests` also build with `WIND_GRAPHICS=OFF`
and `WIND_IMPORTER=ON`. See [CPU asset setup](nature-assets.md). The remaining
targets require the full build.

| Target | Interface | Direct links and use |
| --- | --- | --- |
| [`wind_assets`](../../engine/assets/scan.hpp) | `scan.hpp` | Public `world_core`, private `wind_json` and `wind_sha256`. Verify sources, mesh and cooked textures. |
| [`wind_import`](../../tools/wind_import/main.cpp) | CLI | `wind_assets`, fastgltf, MikkTSpace and `wind_json`. Offline static glTF import. No GPU at runtime. |
| [`platform_pc`](../../engine/platform_pc/include/wind/platform) | `gpu_lock.hpp`, `channel.hpp`, `socket_path.hpp`, `watcher.hpp` | No linked engine library. Exclusive machine-wide lock, local IPC and inotify watches. |
| [`render_vk`](../../engine/render_vk/include/wind/render) | `wind/render/renderer.hpp`, `wind/render/asset.hpp` | Public `world_core` and `platform_pc`, private `placement_core`, VMA and `wind_assets`. Slang shaders, Vulkan scene passes, live model data, presentation and readback. |
| [`wind_live_assets`](../../tools/capture/asset.cpp) | `tools/capture/asset.hpp`, `robot_asset.hpp` | Public `world_core`, `sim_core`, private `wind_assets`, LodePNG, `wind_json` and fastgltf. Loads static glTF assets and the pinned unit-07 rig without creating device objects. |
| [`wind_capture`](../../tools/capture) | `application.hpp` for clients, `session.hpp` for implementation | Public `render_vk` and `placement_core`, private `sim_core`, `wind_assets`, `wind_live_assets`, LodePNG and nlohmann/json. Shares scene loading, playback, reload and capture between clients. |
| [`rendercheck`](../../tools/rendercheck/main.cpp) | CLI | `wind_capture`. Three offscreen views of one tick. Requires a GPU even without a window. |
| [`wind_editor`](../../apps/wind_editor/main.cpp) | Interactive and headless entry point | `wind_capture`, volk, Dear ImGui with SDL3 and nlohmann/json. Interactive terrain, lake, camera, lighting and playback controls. |

[`engine/common/failure.hpp`](../../engine/common/failure.hpp) is a private helper
using `world::Status`. It has no target of its own. The [dependency guide](dependencies.md)
covers the vendor targets and offline setup.

### Editor and capture paths

| Location | Responsibility |
| --- | --- |
| [`apps/wind_editor`](../../apps/wind_editor) | `input.cpp` feeds SDL or scripted samples to the same controls. `layout.cpp` records panel, item and text bounds. `viewport.cpp` handles surface picking and brush samples. `software.cpp` draws the UI and frozen frame during GPU pause. |
| [`engine/platform_pc/src`](../../engine/platform_pc/src) | `channel.cpp` polls local clients at frame boundaries. `watcher.cpp` watches directories so atomic file replacements still trigger reload. |
| [`tools/capture`](../../tools/capture) | `session.hpp` shares state. `document.cpp` handles drafts, IPC and saves. `window.cpp` handles the event loop and GPU pause. `playback.hpp` and `playback.cpp` advance the ball. `repro.cpp` records F9 inputs and poses. `benchmark.hpp` and `benchmark.cpp` collect frame timings. `output.cpp` writes synchronized attachments. |
| [`tools/capture/script.cpp`](../../tools/capture/script.cpp) | `script_input.cpp` validates and advances the event stream. `script.cpp` records the resulting actions, visible revisions, layouts and images. `video.cpp` streams the composited pixels to FFmpeg. |
| [`tools/capture/reload.cpp`](../../tools/capture/reload.cpp) | Validates new scenes and swaps shader and asset generations. `scripts/editor_shaders.py` checks all fifteen shader entries in directory mode. `scripts/editor_asset.py` generates the static marker. [`tests/render`](../../tests/render) uses `asset_probe.cpp` and `assets.py` for loader tests. |
| [`engine/render_vk/src/grass.cpp`](../../engine/render_vk/src/grass.cpp) | Owns the scheduled upload, direct reference, indirect commands, storage barriers and ID readback. `scene_pass.cpp` places grass in the shadow and main passes. `device.cpp` splits out both timestamp intervals. |
| [`engine/render_vk/shaders/grass_cull.slang`](../../engine/render_vk/shaders/grass_cull.slang) | `grassCull` classifies rows into masks. `grassCompact` scatters stable indices and writes two indirect draws. `grass_shape.slang` shares leaf positions between diagnostics, shadow and main views. `grass.slang` applies sky, PCF, transmission and the shared brush ring. |
| [`examples/grass`](../../examples/grass) | `views.json` fixes the landscape, gust and backlight cameras. `film.json` and `events.json` record both passes and reset. `edits.json` exercises rejected and committed edits, history, playback and the grass switch. |
| [`engine/render_vk/src/water.cpp`](../../engine/render_vk/src/water.cpp) | Takes the opaque snapshots after grass, preserves multisample attachments, draws the depth-tested lake and reads optional probes. `placement::wind_at` supplies the shared gust schedule. |
| [`engine/render_vk/shaders/water.slang`](../../engine/render_vk/shaders/water.slang) | Checks four refracted taps against the nearest opaque depth, attenuates scene-linear radiance and combines caustics, reflection, sun and contact. [`landscape.slang`](../../engine/render_vk/shaders/landscape.slang) shades the connected wet bank and gravel bed. |
| [`examples/water`](../../examples/water) | `scene.json`, `film.json` and `events.json` exercise a loaded rolling ball, bridge failure and an orbit from steep to grazing. `bank.json`, `brush.json` and `edits.json` exercise level changes and an island. [Submersion tests](../../tests/placement/bridge_physics.cpp) cover mass and timber density separately. |
| [`scripts/verify_water.py`](../../scripts/verify_water.py) | [Water proof](rendercheck.md#lake-transmission-and-reflection). `water_pixels.py` reconstructs rays and filtered footprints. `water_editor.py` checks history, ID parity, IPC and video. `water_compare.py` builds both historical controls. `water_checks.py` runs the full gate. |
| [`examples/terrain`](../../examples/terrain) | `hill_and_lake.json`, `raise_island.json`, `views.json` and `joins.json` exercise the four-chunk junction. [Terrain reference](../reference/terrain.md), [diagram](../reference/terrain.svg) and [WIND-3 window pair](../../reports/wind-3/README.md). |
| [`examples/editor`](../../examples/editor) | `scene.json`, `bank.json`, `basin.json`, `island.json`, `model.json` and `play.json` supply commands and inputs. `views.json` and `finish-views.json` fix the cameras. [WIND-4 controls and window pair](../../reports/wind-4/README.md). |
| [`scripts/verify_editor.py`](../../scripts/verify_editor.py) | `editor_window.py` drives the native offscreen editor by default. `editor_design.py`, `editor_ipc.py` and `editor_reload.py` exercise edits, live history and recovery. `editor_clip.py` records both routes and reload. `bench_editor.py` measures live edits, cold starts and 1080p gameplay. `check_editor_evidence.py` reads back saved results. |
| [`scripts/verify_grass.py`](../../scripts/verify_grass.py) | Runs native offscreen controls. `grass_evidence.py` checks IDs, metric bend, grid depth, world heights and decoded video. `grass_bench.py` measures live edits, cold starts and alternating 1080p runs. |
| [`scripts/verify_headless.py`](../../scripts/verify_headless.py) | Replays [scripted edits](../../examples/headless), measures motion and checks negative cases. `editor_layout.py` rechecks clipping and live event receipts. [`headless_window.py`](../../scripts/headless_window.py) audits the host and isolates real SDL tests such as `swapchain_smoke.py`. |

The WIND-3 and WIND-4 report directories each contain `window-before.png`
and `window-after.png`. Use the original capture folders for ID and depth checks.

### unit-07 asset pipeline

[`assets/characters/default-robot`](../../assets/characters/default-robot) contains
`unit-07.blend`, `unit-07.glb` and `unit-07.manifest.json`. The `modes/` directory
adds `unit-07-combat.glb`, `unit-07-flight.glb`, `unit-07-terraforming.glb`
and `unit-07-modes.manifest.json`. The [preview sheets](../../assets/characters/default-robot/previews)
are `turnaround.webp`, `parts.webp`, `poses.webp`, `modes.webp` and `assembly.webp`.
All four GLBs passed Khronos validation with zero errors and zero warnings.

The [runtime guide](robot.md) covers the base rig, controls and reproducible crossing.
[`robot_asset.cpp`](../../tools/capture/robot_asset.cpp) decodes the embedded
textures and indexed primitives, validates each node and matches the rigid
hierarchy to the specification. [`robot_import`](../../tests/render/robot_import.cpp)
checks the imported sole against the controller's contact polygon on each foot.
[`tools/capture/robot.cpp`](../../tools/capture/robot.cpp) handles selection,
camera-relative movement, recording and replay. `Playback::walk` submits
separate terrain impulses to `GrassField` and updates the rigid palette.
`geometry.cpp` preserves triangle order while sharing terrain and robot vertices.
`scene.slang` uses that palette for depth, reflection and color.

Follow [`tools/blender/README.md`](../../tools/blender/README.md) for the isolated
`cpu.sh` wrapper and the [pivot spec](default-robot-spec.json).

| Stage | Files in `tools/blender/` |
| --- | --- |
| Generate | `build_unit07.py`, `build_unit07_modes.py`, `unit07_parts.py`, `unit07_mesh.py`, `unit07_outfit.py`, `unit07_combat.py`, `unit07_terraforming.py` |
| Pose and deploy | `unit07_acting.py`, `unit07_assembly.py`, `unit07_deployment.py`, `unit07_intervals.py`, `unit07_shift.py` |
| Inspect | `check_unit07_scene.py`, `check_unit07_modes.py`, `verify_unit07.py`, `verify_unit07_modes.py`, `test_unit07.py`, `test_unit07_modes.py` |
| Preview | `unit07_shots.py`, `render_unit07.py`, `render_unit07_modes.py`, `clip_unit07.py`, `sheets_unit07.py`, `sheets_unit07_modes.py` |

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
target files into `wind_modules.json` next to `compile_commands.json`.
[`scripts/build_modules.py`](../../scripts/build_modules.py) resolves both files. Sources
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
| CPU | `python3 -m unittest discover -s tests/tools -v` | CLI and negative controls, including a real four-preset run. [`test_build_tools.py`](../../tests/tools/test_build_tools.py) also runs `test_offline_acceptance.py` with `acceptance_fixture.py` and `test_offline_visual.py` in each preset. |
| CPU | `scripts/check_build.py`, `check_cpu.py`, `check_headers.py`, `test_setup_deps.py`, `test_physics_option.py` | CTest contracts for compile lines, links, standalone headers, dependency tampering and the optional extension. `bench_rebuild.py` measures 30 private edits in a disposable tree. |
| Offline files | `python3 scripts/inspect_diff.py a.png b.png --montage --out runs/diff` | Pixel differences and heatmaps. `--timings report.json` can run alone. See [formats and thresholds](fidelity-and-benchmarks.md#offline-diagnostics). |
| Offline files | [`scripts/preflight_visual.py`](../../scripts/preflight_visual.py) | [Required 30-second check](anti-friction-rules.md#30-second-visual-preflight) of target pixels, changes and panel text before long runs. |
| Offline files | [`scripts/check_water_evidence.py`](../../scripts/check_water_evidence.py) | Recompute WIND-9 optical measurements, inspect history and comparison pairs, and verify paired timing series, binaries and observer receipts. |
| Offline files | [`scripts/check_grass_evidence.py`](../../scripts/check_grass_evidence.py) | Recompute WIND-6 counts, track heights, edit and video measurements and GPU budgets. Optionally require matching embedded binaries and active desktop observers. |
| Offline files | [`scripts/check_robot_evidence.py`](../../scripts/check_robot_evidence.py) | Verify the binary pins, controls, decoded film, contact trace, matched light and track comparisons, timestamps and host audit. |
| Exclusive GPU | [`scripts/verify_robot.py`](../../scripts/verify_robot.py) | Run the [native robot proof](robot.md). `robot_editor.py` controls the editor, `robot_evidence.py` measures saved outputs and `robot_bench.py` checks the moving 1080p workload. Freeze with `acceptance_bundle.py --label NAME --robot`. |
| Offline files | `scripts/acceptance_bundle.py --verify BUNDLE --sha256 PIN`, `--compare OLD NEW` or `--handoff BUNDLE --sha256 PIN` | Verify a frozen manifest, compare two snapshots or print a verified Markdown handoff. |
| Full build, offline | `scripts/test_import.py`, `test_scan.py`, `setup_pbr.py --verify-only` | Validate import failures, mesh readback and the cached package. `render_reference.py` creates independent CPU Cycles references. |
| Exclusive GPU | `scripts/wind_doctor.py`, `verify_gpu.py`, `bench_capture.py`, `verify_pbr.py` | Device, memory, validation hazard, movement, timing and matched image checks. |
| Exclusive GPU | `scripts/verify_terrain.py`, `scripts/verify_editor.py` | Terrain, brush, ball, IPC, reload and timing runs. `scripts/terrain_pixels.py` supplies offline geometry and image checks. |
| Exclusive GPU | `scripts/verify_headless.py`, `scripts/verify_bridge.py`, `scripts/verify_grass.py --bench` | Native editor scripts, window audits, track and contact checks. [Grass command and artifacts](rendercheck.md#compute-grass). |
| Exclusive GPU | `scripts/acceptance_bundle.py --label LABEL [--resume]` and `scripts/test_acceptance.py` | [Create or resume a snapshot](anti-friction-rules.md#resume-and-handoff) or exercise tamper controls and the live doctor. |

For GPU work, close competing clients first. Contention must return
`GPU_BUSY` (exit 5). Never delete or bypass the lock. A CPU-only task must
skip the doctor, both graphics clients, GPU tests, bundle creation and the
live acceptance test. Only a separate [visual proof](anti-friction-rules.md#end-to-end-proof-for-every-visible-thread)
can establish that an effect appears on screen.
