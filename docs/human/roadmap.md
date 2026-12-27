# Roadmap and phase gates

## Phase 0 — Build one editable scene

The [current components](status.md) have separate tests and calibration scenes.
The next test is a person building and playing a small mountain-and-lake world
in one viewport. The planning limit is 14 days and 24 hours of hands-on work,
with a go/no-go review at 12 hours.

| Work left | How to tell it works |
| --- | --- |
| Interactive editor v1 | Sculpt terrain, draw a lake and a path, place objects and switch between play and stop. Each completed edit goes through the same command history as `worldctl`. |
| Compute grass | Place at least 100,000 valid blades. Draw at least 25,000 in the close view. At least 90% of visible, untouched blades must bend by 1 cm or more. Check moving gusts and persistent tracks against a wind-off capture. |
| Default robot | Build the [one-meter rigid character](default-robot.md) and verify the mechanical pivots and gripper motion against the [specification](../agents/default-robot-spec.json). |
| Integrated scene | Join four 32 m chunks into a 64 × 64 m landscape. Include a sculpted mountain, lake and wet shore, a path, the scanned rock, moving grass, a rolling sphere and a six-plank footbridge that can lose a support. |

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
