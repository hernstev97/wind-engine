# Wind Engine — Overview for Humans

Wind Engine is a lean 3D game engine designed from day one so that **coding agents can build, test, and verify features in seconds**, while a human creator gets a **fast, clutter-free editor** for shaping worlds and testing gameplay.

## What makes it different

* **Everything readable is text:** Terrain edits, lakes, paths, object placements, materials, and test replays are saved as clean JSON files. You can inspect changes, undo every step, and compare versions in Git without opaque binary blobs.
* **Fast by default:** Built in C++20 on top of Vulkan 1.3 and Jolt Physics. No legacy editor runtime ships inside the game binary, and disabled systems cost zero CPU or GPU time.
* **Simple world-building editor:** One clean viewport and five direct tools — Terrain, Lake, Path, Place, and Play/Stop. No node graphs or deep sub-menus required to sculpt a valley and test it immediately.
* **Built for reactive worlds:** Designed around dense wind-reactive grass with persistent trails, physical destruction, and modular material/chemistry interactions — plus a clean chunk-mesh terrain interface prepared for full 3D voxel/SDF terraforming (tunnels, caves, destructible cliffs) in Phase 2.
* **No human-mocap bottleneck:** Instead of struggling with expensive human motion capture, Wind Engine ships with a rigid-part mechanical default robot character whose limbs, suspension, and tool arms are driven cleanly by physics and procedural IK.

## How the pieces fit together

```text
  Human Editor (SDL3 + ImGui) ──┐
  Agent CLI (worldctl) ─────────┴──> Unified Command Processor (Undo/Redo)
                                              │
                                              ▼
                                         world_core (CPU, 0% GPU)
                                         sim_core   (Jolt 60 Hz)
                                              │
                                    Immutable Frame Snapshot
                                              ▼
                                         render_vk  (Vulkan 1.3 + Slang)
```

Because `world_core` and `sim_core` never touch the GPU, coding agents can verify terrain rules, physics thresholds, save/load, and undo/redo in milliseconds before a single frame is rendered.
