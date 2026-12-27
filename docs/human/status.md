# What works today

Wind Engine is in Phase 0. The `bb0e7c8` baseline supports command-line
editing, physics, replay and two rendering examples. The terrain update
in `dd1a947` adds a landscape test. Integrating the simulations and the
five editing tools in that landscape remains open.

## Worlds and simulation

| Component | What you can do | Where to check |
| --- | --- | --- |
| `world_core` and `worldctl` | Apply terrain, lake, path, placement and playback commands. Save, undo, redo and replay the command history. Query the triangles of an immutable terrain snapshot. | [Lake example](overview.md#try-a-lake-edit) and [transaction tests](../../tests/world) |
| `sim_core` | Add terrain meshes and spheres to Jolt, step at 60 Hz, inspect contacts and remove bodies. A removed handle cannot be reused. | [Fixed-step tests](../../tests/sim/simulation_tests.cpp) |
| `nature_sim` | Move a wind front and gusts through a meadow, press tracks into it and watch them recover. Apply loads to six planks and record the tick at which each one breaks. | [Models and limits](../../engine/nature_sim/README.md) |
| `placement_core` | Fit curved path strips to terrain triangles, mark water crossings, exclude vegetation from paths and check prop slope, water and spacing. Route contacts to individual bridge planks and retire broken supports. | [Placement guide](../../engine/placement_core/README.md) and [Jolt support test](../../tests/placement/jolt.cpp) |
| `replay_core` | Save a world with body samples, trail depths and fractures. Read version 1 saves, write version 2, replay timed inputs and export three camera poses for one tick. | [Save and replay guide](../../engine/replay_core/README.md) and [process tests](../../tests/replay/contracts.py) |

Two distinctions matter when reading the tests. The default CPU meadow has
100,000 simulated cells. Drawing 100,000 blades of grass and measuring how
many move on screen remains a separate milestone. A saved body sample records
position, velocity and activity. To reproduce Jolt's internal contact state,
the host replays the original setup and inputs.

## Graphics and assets

- **`assets` and `wind_import`.** The offline importer checks the license and
  hashes of the pinned glTF scan, converts it to meters with Z up and reads
  back the cooked mesh before publishing it. The [outdoor asset pipeline](../reference/pbr.md)
  also prepares 4K rock and ground textures. The supported input is a static,
  single-material mesh. The importer belongs to the full build and can run
  without a display.
- **`render_vk`.** The renderer shades terrain from three directions and keeps
  scene light in FP16 HDR until the AgX display transform. A Hillaire-style
  sky models single scattering. Filtered sun shadows (PCF) and local ambient
  occlusion (GTAO) give the rock contact with the ground. The [Cycles comparison](../../reports/wind-2/README.md)
  uses matched cameras and lighting. Reflections between nearby objects are
  among the remaining differences.
- **`wind_editor` and `rendercheck`.** The SDL3 and Dear ImGui window supports
  playback, undo, redo, camera changes, shadow and GTAO controls, and watched
  scene updates. The capture tool records three 960 × 540 views at the same
  tick with color, linear depth, object IDs and [diagnostic images](../agents/rendercheck.md#output).
  Both use the same scene renderer. The [calibration rig](../reference/calibration.md)
  and the outdoor scan are separate examples.
- **Landscape test in `dd1a947`.** One stroke raises an island where four
  terrain chunks meet. The example checks the shoreline, reflections and
  wet soil before and after the edit. The playable scene still needs the
  moving meadow, path, bridge, sphere and robot to work together.

## Checks you can run offline

After [CPU setup](../agents/dependencies.md), `python3 scripts/verify_cpu.py`
builds and tests four CPU configurations, including the sanitizer builds.
`python3 scripts/wind_sim_probe.py --out runs/meadow` writes charts and tables
for the field, turning wind front and bridge. `scripts/inspect_diff.py` compares
saved images or reads a timing report. None of these commands starts a graphics
client. See the [tool guide](../agents/module-map.md#checks-and-evidence) for
inputs, dependencies and the separate GPU checks.

The [next milestones](roadmap.md) connect the editor, grass, default robot and
physics in one playable scene. Current calibration results do not establish
gameplay frame rates or editor usability.
