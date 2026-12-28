# What works today

Wind Engine is in Phase 0. The [robot scene](../../examples/robot/scene.json)
brings together the terrain editor, Jolt, a meadow and a footbridge over the lake.

## Walking across the bridge

Choose **Roboter** at the bottom of the stopped editor and press **Play**.
Hold **WASD** to walk relative to the camera. Turn with the right mouse button,
hold **Shift** to sprint and press **Space** to jump. The head follows the view
at rest and turns toward the direction of travel at speed. **Stopp** restores
the draft, the camera, the grass and all six planks. Select **Kugel** to
return to the original ball controls. The ball remains the default.

The [scripted crossing](../../examples/robot/events.json) starts above the
west bank. Watch the feet press two alternating tracks into the grass, the
change in arm swing as the robot accelerates and the deck flexing under load.
The [verification guide](../agents/robot.md) explains how to replay it without
a desktop window and inspect a matched run with tracks disabled.

## Editor v1

[WIND-4](../../reports/wind-4/README.md) lets you raise or lower the ground,
dig a lake and change its level. **Play** runs a Jolt ball on the edited
triangles at 60 Hz. **Stopp** restores the draft and camera. Try the
[two routes](overview.md#try-the-editor) and undo the basin to recover the
first trajectory.

Local IPC commands and brush strokes share one undo history. Scenes, shaders
and supported static models can reload while the window stays open. Invalid
edits leave the last good frame visible. One click on **GPU pausieren**
releases the GPU. You can still undo and redo over the frozen image.

The [WIND-4 benchmark](../../scripts/bench_editor.py) averaged **457.3 FPS**
with GTAO at native 1920 × 1080 and 4× MSAA. The three runs measured
449.7, 457.0 and 465.1 FPS over 1,800 frames each after 300 warmup frames.
These results cover the original rolling-ball scene. The [editor report](../../reports/wind-4/README.md)
also tracks an open Linux host-memory finding during graphics shutdown.

**WIND-10** runs the editor with the same controls and renderer on an offscreen
target. The [scripted workflow](../agents/rendercheck.md) records the final
image with the HUD, checks label bounds and sends frames directly to FFmpeg.
The host observer checks for desktop windows on X11 and KWin. The separate
swapchain smoke test uses an isolated headless compositor.

## Watching the bridge break over the lake

**WIND-9** makes the gravel, rolling ball and broken plank visible through
the [lake](../../examples/water/scene.json). Look down to see the shallows
and moving bands of sunlight. Lower the camera to see the mountain and sky
take over in the reflection. The grass and water share the same wind.
Adding `--no-wind` gives a smooth surface at the same camera pose.

The ordinary bridge preview uses a buoyant ball and dry timber. This example
assigns a 620 kg mass to the same half-meter-radius ball and a density of
1,100 kg/m³ to the timber. Both sink under gravity and buoyancy after impact.
These two options affect the preview only. Existing scenes keep their original
masses, and **Stopp** restores the intact bridge.

```sh
build/release/bin/wind_editor examples/water/scene.json --views examples/water/film.json \
  --grass --no-crossings --ball-mass-kg 620 --timber-kg-m3 1100 --height 1080 \
  --headless --script examples/water/events.json --out runs/lake-film \
  --video runs/lake-film/window.mp4
```

The [water checks](../agents/rendercheck.md#lake-transmission-and-reflection)
test the submerged silhouettes, the shadowed bank, brush history, foreground
occlusion and moving highlights. Wind changes the shading normal. The water
level and the collision and buoyancy surfaces stay fixed.

## Rolling through the meadow

**WIND-6** adds **Gras** under **Licht** in the stopped editor. Enable it
with the checkbox or `--grass`. Grass stays off by default for existing scenes.
Try the following from the repository root after a full release build. Use a
fresh output directory for each recording.

```sh
build/release/bin/wind_editor examples/grass/scene.json --views examples/grass/film.json \
  --grass --no-crossings --height 1080 --headless --script examples/grass/events.json \
  --out runs/meadow-film --video runs/meadow-film/window.mp4
```

In **Play**, gusts cross the field while a Jolt sphere rolls between two hills.
The camera returns to the same strip after each pass. The second pass lays
the grass lower. **Stopp** restores the original field and camera. Try raising
the ground, painting water or adding a path in the draft. Undo and redo rebuild
the roots for that revision.

The 64 × 64 m scene has **102,331** rooted plants. Each plant has a curved
main blade and smaller shoots. The close camera resolves over **27,000**
distinct roots after depth testing at tick 90. The [meadow checks](../../scripts/verify_grass.py)
compare wind with calm air and measure the height of the track and an
untouched strip. Add `--bench` to measure the full 1080p scene with the
six-plank bridge, 4× MSAA, sun shadows and GTAO. See the [capture guide](../agents/rendercheck.md#compute-grass)
for the controls and raw measurements.

## Worlds and simulation

| Component | What you can do | Where to check |
| --- | --- | --- |
| `world_core` and `worldctl` | Apply terrain, lake, path, placement and playback commands. Save, undo, redo and replay the command history. Query the triangles of an immutable terrain snapshot. | [Lake example](overview.md#try-a-lake-edit) and [transaction tests](../../tests/world) |
| `sim_core` | Add terrain meshes and spheres to Jolt, step at 60 Hz, inspect contacts and remove bodies. A removed handle cannot be reused. | [Fixed-step tests](../../tests/sim/simulation_tests.cpp) |
| `nature_sim` | Move a wind front and gusts through a meadow, press tracks into it and watch them recover. Apply loads to six planks and record the tick at which each one breaks. | [Models and limits](../../engine/nature_sim/README.md) |
| `placement_core` | Fit curved path strips to terrain triangles, mark water crossings, exclude vegetation from paths and check prop slope, water and spacing. Route contacts to individual bridge planks and retire broken supports. | [Placement guide](../../engine/placement_core/README.md) and [Jolt support test](../../tests/placement/jolt.cpp) |
| `replay_core` | Save a world with body samples, trail depths and fractures. Read version 1 saves, write version 2, replay timed inputs and export three camera poses for one tick. | [Save and replay guide](../../engine/replay_core/README.md) and [process tests](../../tests/replay/contracts.py) |

The [grass packer](../../engine/placement_core/README.md#grass-upload-and-cpu-visibility)
anchors plants to triangles and excludes paths, steep slopes and flooded soil.
Of 112,896 candidates in the [test scene](../../tests/placement/meadow_scene.hpp),
106,120 survive. The reference culler selects 44,036 roots for the test camera.
These numbers belong to the separate CPU fixture. The playable scene uses
256 × 256 wind and pressure cells at 0.25 m spacing for the full terrain.

A saved body sample records position, velocity and activity. To reproduce
Jolt's internal contact state, replay the original setup and inputs.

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
- **`wind_editor` and `rendercheck`.** The capture tool records three 960 × 540 views at the same
  tick with color, linear depth, object IDs and [diagnostic images](../agents/rendercheck.md#output).
  Both use the same scene renderer. The [calibration rig](../reference/calibration.md)
  and the outdoor scan are separate examples.
- **[Landscape and lake](../../reports/wind-3/README.md).** One stroke raises an island
  where four chunks meet. The connected wet bank follows the shoreline.
  Depth attenuates the transmitted light and small waves refract the view.
- **[unit-07 (WIND-8)](default-robot.md).** The rigid one-meter robot has a
  Blender source, four animated GLBs (base, combat, flight and terraforming)
  and [five preview sheets](../../assets/characters/default-robot/previews).
  The Khronos validator reported zero errors and zero warnings for every GLB.
  The base GLB runs in Vulkan with procedural rigid joints. The three
  equipped variants remain separate asset previews.

## Checks you can run offline

After [CPU setup](../agents/dependencies.md), `python3 scripts/verify_cpu.py`
builds and tests four CPU configurations, including the sanitizer builds.
`python3 scripts/wind_sim_probe.py --out runs/meadow` writes charts and tables
for the field, turning wind front and bridge. `scripts/preflight_visual.py`
checks saved views for visibility, motion and clipped labels.
`scripts/inspect_diff.py` compares saved images or reads a timing report.
None of these commands starts a graphics
client. See the [tool guide](../agents/module-map.md#checks-and-evidence) for
inputs, dependencies and the separate GPU checks.

The [five-minute usability test](roadmap.md) is still open.
