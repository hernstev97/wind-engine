# Architecture Laws (Spec v1)

## The 8 Non-Negotiable Laws

1. **Text as source of truth.** Worlds, material parameters, prefabs, quests, tests, and replay inputs live in versioned UTF-8 JSON. Raw source assets (meshes, textures) live in a verified manifest with SHA-256 hash and license proof. Binary build artifacts are strictly derived and reproducible.
2. **Single command processor.** `editor_app`, `worldctl`, and replay runs execute through the exact same transaction engine. Every completed brush stroke is one atomic command with full lossless Undo/Redo.
3. **Strict CPU / GPU separation.** Only the CPU owns game state and simulation time. `world_core`, `sim_core`, and CPU unit tests compile without graphics headers and run with zero GPU device access. Only one GPU process may hold the machine-wide GPU lock (`GPU_BUSY`, exit `5`).
4. **Immutable snapshots to the renderer.** `render_vk` consumes read-only frame snapshots. Rendering never mutates physics, gameplay state, or event queues.
5. **Local chunk invalidation & stable IDs.** Edits rebuild only dirty chunks. Manual overrides and stable object IDs survive procedural regeneration.
6. **Truth gates on every visual effect.** Every rendered effect requires a reference target, an active-element counter, an on/off toggle, and an automated visual check. Disabled wind, stale PNGs, or occluded targets must fail dedicated negative tests.
7. **Performance by design.** Hot simulation/culling data uses Struct-of-Arrays (SoA). GPU compute culling drives indirect draws. Every pass has a hard GPU budget. Zero heap allocations inside steady-state tick and draw loops. Disabled modules consume zero CPU/GPU/VRAM.
8. **One visible goal per task.** Freeze reference, starting state, expected effect, and budget before coding. Stop after three failed repair attempts on the same defect and isolate a minimal repro.

## Module Graph

This is the target architecture. See the [module map](module-map.md) for
the targets, public headers and dependencies currently in the build.

```text
editor_app (SDL3, ImGui) ──┐
worldctl (CPU only) ───────┴─> commands ─> world_core <── events ── sim_core
                                             │   └── TerrainChunkMesh ──> Jolt
                                             │
                                     immutable snapshot
                                             │
game_app / editor_app / rendercheck ──────> render_vk ──> Window or Offscreen
```

* `world_core`: Terrain backend, water level/shore mask, path splines, scatter rules, manual overrides, command history, save deltas, optional fracture graph and chemistry fields.
* `sim_core`: Jolt Physics (`60 Hz`, right-handed, meters, `Z` up), fracture trigger coupling, optional procedural robot controller/IK, optional chemistry stepping (`15 Hz`, 1 step per 4 Jolt ticks).
* `render_vk`: Vulkan 1.3 + VMA + Slang (SPIR-V). Offscreen verification executes the exact same scene passes as runtime.
* `editor_app`: Thin German UI (`Gelände`, `See`, `Weg`, `Platzieren`, `Play/Stopp`). Never linked into `game_app`.
* `platform_pc`: Encapsulates OS file IO, timing, input, and SDL3 audio (keeping future console backends cleanly isolated).

## Mandatory `TerrainChunkMesh` Boundary (3D Terraforming Readiness)

To support full volumetric 3D terraforming (tunnels, caves, overhangs, destructible terrain like *Enshrouded* / *Donkey Kong Bananza*) in Phase 2 without rewriting the engine:

* No module outside `world_core` may read a raw 2.5D `height(x, z)` grid.
* `world_core` emits explicit per-chunk triangle geometry (`TerrainChunkMesh`: positions, normals, material IDs) and exposes local surface/ray queries.
* Terrain shaders use triplanar mapping from day one.
* Vegetation, props, and character feet anchor to surface points and normals rather than `(x, z)` height lookups.
* Phase 0/1 uses a fast 2.5D heightfield backend behind this interface (supporting sculpt, craters, and dam-breach basins). Phase 2 can swap in a 3D voxel/SDF chunk mesher (Dual Contouring / Marching Cubes) behind the exact same interface.
