# Roadmap and phase gates

## Phase 0 — Build one editable scene

At `0ad1066`, the [working components](status.md) cover three parts of this goal.

- **WIND-4** delivered editor v1 with terrain and lake brushes, Play/Stopp
  for the Jolt ball, live reload, shared undo over local IPC and one-click GPU
  pause. The rolling-ball benchmark averaged 457 FPS at 1080p with GTAO.
- **WIND-6** delivered the CPU packer and reference culler. The test meadow
  has 106,120 packed instances.
- **WIND-8** delivered [unit-07](default-robot.md) as a Blender scene, four
  GLBs and five preview sheets. All four files passed Khronos validation with
  zero errors and zero warnings.

The planning limit is 14 days and 24 hours of hands-on work, with a go/no-go
review at 12 hours.

| Work left | How to tell it works |
| --- | --- |
| Paths, placement and bridge (WIND-5) | Draw a path, place objects and test the six-plank bridge in the viewport. Undo each edit through the shared command history. |
| Compute grass (WIND-6) | Compare compute results with the CPU reference. Draw at least 25,000 of at least 100,000 valid blades in the close view. At least 90% of visible, untouched blades must bend by 1 cm or more. Check gusts and persistent tracks against a wind-off capture. |
| Vulkan character (WIND-8) | Load the rigid robot in the engine. Check its scale, mechanical pivots and gripper motion against the [specification](../agents/default-robot-spec.json). |
| Planned water pass | See the lake bed in shallow water. Check depth-dependent absorption and refraction against the same view with each effect switched off. |
| Integrated scene (WIND-7) | Edit, save and reopen the 64 × 64 m landscape with a mountain, lake, wet shore, path, scanned rock, moving grass, rolling sphere and a footbridge that can lose a support. Repeat the performance checks in this scene. |

**Five-minute usability test.** A person must be able to sculpt the hill, add
the lake and path, undo and redo an edit, place the bridge and sphere, trigger
a break, save and reload without changing code.

### Performance and evidence

These are exit criteria for Linux on an RTX 4070 Ti. P95 means 95% of the
samples must finish within the stated time. Measure gameplay at native 1080p.

| Measurement | Required result |
| --- | --- |
| Private C++ edit through relink | P95 under 3 s across 30 edits |
| Warm scene edit to a visible revision | P95 at most 250 ms across 30 edits |
| Three-view capture with depth, IDs and report | P95 under 2 s across 30 fresh processes with warm caches |
| CPU simulation and render preparation | Each P95 at most 3 ms |
| Gameplay | Mean at least 100 FPS, GPU P95 at most 8 ms, frame P99 at most 16.67 ms, no repeated spikes above 33.33 ms |
| Local video memory | At most 4 GiB used, at least 1 GiB free, no allocation failure, drift at most 64 MiB over 30 reloads |
| Synchronization validation | Zero errors or open warnings, and the layer must catch an intentionally missing barrier in a separate test |

For each visible effect, hold the camera and time fixed, switch the effect
off and on, count active objects and measure the image difference. Check
[the full benchmark contract](../agents/fidelity-and-benchmarks.md) before
claiming a pass.

## Phase 1 — A short playable route

Expand the breakable structure to 12 parts with a reset under two seconds, or
make the robot a playable explorer. Two outside testers should each finish
the route in three to seven minutes without instructions.

## Phase 2 — More ways for the world to react

Test rain shielding, wet and dry materials, fire and wind-driven trees.
An optional volumetric terrain backend could add caves and overhangs behind
the existing triangle interface. Optional ray-traced shadows and reconstruction
must retain a raster path.

## Phase 3 — First small release

Package for Windows x64 alongside Linux, test on AMD and NVIDIA, and add audio,
save migration and crash recovery. A small text-based dialogue editor is optional.

Open-world streaming, active voxel meshing, full fluid simulation, ray-traced
global illumination, DLSS Ray Reconstruction, console SDKs, a second graphics
backend, motion capture, visual scripting and multi-user editing remain outside
Phases 0 and 1.
