# Wind Engine — Roadmap & Phase Gates

Wind Engine grows in strict, measurable phases. A phase only ends when every exit criterion is verified on real hardware.

## Phase 0 — 14-Day Vertical Spike (Current)

**Goal:** Prove that the agent-first workflow, visual fidelity baseline, physics destruction, and 5-tool editor feel great and hit hard performance targets — within a strict cap of 14 days / 24 human hours (with a hard Go/No-Go checkpoint at 12 hours).

* **Scene:** 64×64 m (four 32 m chunks), sculpted hill, lake basin with wet shoreline, path spline, 4K PBR rock, 100,000+ compute-culled grass blades with wind waves and persistent trails, rolling physics sphere, and a 6-plank wooden footbridge with a destructible joint.
* **Fidelity baseline:** AgX tonemapping, physical Hillaire/Bruneton sky, GTAO contact shadows, shadow map, triplanar terrain shading, and `< 2 s` 3-camera offscreen reference captures.
* **Hard gates (1080p native on RTX 4070 Ti, Linux/Vulkan):**
  * Incremental build P95 `< 3.0 s`
  * Warm scene edit P95 `<= 250 ms`
  * Offscreen 3-view capture P95 `< 2.0 s`
  * Frame rate `>= 100 FPS` mean, GPU P95 `<= 8.0 ms`, Frame P99 `<= 16.67 ms`
  * Local VRAM `<= 4.0 GiB` with `>= 1.0 GiB` free headroom, zero Vulkan sync validation errors
  * 5-minute human usability test: sculpt hill + lake + path, undo/redo, place bridge + sphere, trigger break, save, reload — zero code touched.

## Phase 1 — 5-Minute Playable Vertical Slice (Weeks 3–6)

* Expand destruction to a 12-part bridge/structure with clean graph splitting and instant `< 2 s` reset, OR bring the procedural default robot online as a playable explorer on the exact same terrain/physics core.
* Independent playtest by two outside testers completing the slice in 3–7 minutes without instructions.

## Phase 2 — Reactive Nature, Chemistry & 3D Terraforming (Months 2–4)

* Real rain shielding, wet/dry material response, and coupled fire/material chemistry (single source of truth between visuals and physics).
* Multi-LOD reactive trees (contact branches near camera, branch hierarchy mid-range, unified wind field far).
* Optional hardware ray-traced shadows and NVIDIA DLSS Ray Reconstruction (with mandatory non-RT raster fallback).
* **Optional 3D Voxel / SDF Terraforming backend** (tunnels, caves, destructible cliffs like *Enshrouded* / *Donkey Kong Bananza*) plugged cleanly behind the `TerrainChunkMesh` boundary built in Phase 0.

## Phase 3 — First Small Release Cycle (Month 5+)

* Windows x64 Vulkan package alongside Linux reference build, tested on both NVIDIA and AMD hardware.
* SDL3 audio mix, crash-safe savegame migration, optional lightweight text quest/dialogue editor, and platform abstraction prep for future console ports.

## Strictly Out of Scope in Phase 0 & 1

* Open-world streaming, active 3D voxel meshing (interface only in P0/P1), full fluid simulation, full RT-GI, DLSS-RR, console SDK code, second graphics backend, human/animal mocap pipelines, visual node-scripting, or multi-user editing.
