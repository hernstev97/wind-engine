# Wind Engine

Wind Engine is a C++20 engine for building and testing small 3D worlds on Linux.
You can already dig a lake, lay out a path and replay edits from a text file.
The window shows calibration scenes. The tools for drawing those edits directly
in the viewport are still [on the roadmap](roadmap.md).

## Try a lake edit

From the repository root, follow the [Linux setup](../../README.md#run-the-foundation-on-linux)
through the CPU build. These commands leave the example world intact.

```sh
mkdir -p runs/lake
tool=build/cpu-only/bin/worldctl
"$tool" apply examples/world/empty.json --command examples/world/lake.json --out runs/lake/scene.json
"$tool" inspect runs/lake/scene.json --id lake-01
```

The [command](../../examples/world/lake.json) describes a basin with a radius
of 7,000 mm and a water level 400 mm below the original ground. The first
command saves a new world. The second reads back the edit by its permanent ID.
Both report a `world_hash` so you can check which state you are inspecting.
The [world guide](../agents/world-data.md) continues with undo, redo and replay.

## What happens to an edit

1. **The world records it.** A complete stroke or placement is one transaction.
   Invalid input leaves the last accepted world intact. The saved history keeps
   undo and redo available after a reload.
2. **The terrain changes locally.** The 64 m square is split into four chunks.
   The world rebuilds affected meshes and publishes a read-only snapshot.
   A path or prop can find its footing by intersecting the actual triangles.
3. **The simulation runs on the CPU.** Jolt steps at 60 ticks per second.
   Separate models calculate wind, tracks that recover over time and the load
   that breaks a bridge plank. You can test them without a graphics driver.
4. **The renderer reads a snapshot.** The window and the capture tool use the
   same Vulkan scene passes. The [outdoor comparison](../../reports/wind-2/README.md)
   shows how a scanned rock, material samples and their shadows compare with
   a separate Blender Cycles rendering.

The [status page](status.md) lists which parts work together today. Phase 0
ends with a single mountain-and-lake scene that a person can edit, play,
save and reopen without writing code.
