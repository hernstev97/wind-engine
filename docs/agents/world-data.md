# World data and transactions

`world_core` owns the command log and creates immutable CPU snapshots. The editor,
`worldctl` and replay all enter the same transaction processor. The public entry
points are [World](../../engine/world_core/include/wind/world/world.hpp) and
[TerrainChunkMesh](../../engine/world_core/include/wind/world/terrain.hpp).

## Try a round trip

From the repository root, after building the CPU preset, run the following commands.

```sh
tool=build/cpu-only/bin/worldctl
mkdir -p runs/world
"$tool" schema --json
"$tool" validate examples/world/empty.json
"$tool" apply examples/world/empty.json --command examples/world/lake.json --out runs/world/next.json
"$tool" inspect runs/world/next.json --id lake-01
"$tool" replay runs/world/next.json --inputs examples/world/inputs.json --ticks 600 --report runs/world/replay.json
printf '%s\n' '{"schema":1,"id":"u-01","op":"undo"}' > runs/world/undo.json
printf '%s\n' '{"schema":1,"id":"r-01","op":"redo"}' > runs/world/redo.json
"$tool" apply runs/world/next.json runs/world/undo.json
"$tool" apply runs/world/next.json runs/world/redo.json
```

**Positional `apply scene.json command.json` edits the scene in place.** Use
`--out` for a separate result. The destination directory must already exist.
Saves use a unique temporary file in that directory, file sync, close and
atomic rename. A failed parse, domain check or write leaves the previous file
intact. On Linux, cooperating `worldctl apply` processes lock the destination
directory across read, revision check, command execution and rename. Readers
can keep reading the old inode. A writer outside this protocol can still
replace the file.

The optional trailing `--if-revision N` compares the **source** command
count with N. Each appended command advances this count, including undo
and redo. This protects in-place edits from stale writers. An independent
rewrite at the same command count can change the world hash without
changing this revision. Use the hash to identify content.

Each invocation writes one JSON object to stdout. Examine `code`, `pointer`
(JSON Pointer), `op_id` and `file` for failures. Human diagnostics use stderr.
The [CLI protocol](command-protocol.md) specifies exit codes. A missing file
or failed save returns 5, an exhausted input or history budget returns 4, and
an empty undo stack or redundant play transition returns 3.

## Format 1

The smallest scene is `{"schema":1,"commands":[]}`. Run `worldctl schema --json`
and read `contract.$defs` for the JSON Schema definitions of scenes, individual
commands and replay inputs. Keys are unique and unknown fields are rejected.
Coordinates and distances use integer millimeter tokens. Decimal points,
exponents and booleans are invalid for these fields, even if a generic JSON
Schema validator would interpret a decimal as an integer.

Every command requires `schema: 1`, a unique `id` and an `op`. IDs and prefab
names contain 1–64 ASCII letters, digits, periods, underscores or hyphens and
begin with a letter or digit. Every axis is bounded to ±32,000 mm.

| Operation | Additional fields | Effect |
| --- | --- | --- |
| `terrain.stroke` | `center_mm` (XY), `radius_mm`, nonzero signed `delta_mm`, `falloff`, optional `profile` and `trail_mm` | Applies one displacement per vertex along a stroke, rounded to millimeters and clamped to the vertical range. |
| `lake` | `center_mm` (XY), `radius_mm`, `depth_mm`, `water_level_mm`, `falloff`, optional `wet_band_mm` | Lowers the bed toward level minus depth. Strokes can raise it again. The free surface stays at the authored level. |
| `lake.level` | `lake_id`, `water_level_mm` | Changes the surface level of an active lake without excavating the basin again. |
| `path` | `points_mm` (2–128 XY pairs), `width_mm` | Marks cells within half the width of the polyline. Adjacent points must differ. |
| `place` | `position_mm` (XYZ), `prefab` | Records a manual placement at an explicit world position. The command ID is its persistent ID. |
| `play`, `stop` | None | Change playback state. New worlds start stopped. |
| `undo`, `redo` | None | Move one step back or forward, including playback changes. |

Radius ranges from 1,000 to 32,000 mm. Falloff is `linear` or `smooth` (cubic
smoothstep). Stroke magnitude and lake depth range from 1 to 16,000 mm.
Lake level ranges from −16,000 to 0 mm. Width ranges from 1,500 to 32,000 mm.
Use exactly one level field. The legacy spelling `level_mm` is still accepted.
The wet band is 1–4,000 mm high and defaults to 350 mm. Its coordinate is 1
at water level and 0 one band above. Interpolate first and then apply cubic
smoothstep. Water is confined to the brush footprint. A positive band
coordinate must connect to a flooded triangle along positive mesh edges at
the same lake level. This keeps a hollow behind a dry ridge dry even if it
falls inside the brush and below the upper edge of the band.

The optional `trail_mm` array adds 1–127 XY samples after `center_mm`.
Consecutive points must differ. The strongest local brush weight applies
once per stroke. Undo removes the entire stroke in one transaction.
The default `plain` stroke raises or lowers the ground. A negative `crater`
stroke adds a raised lip with a peak 18% of the stroke magnitude at 78% of
the radius. The `ridge` profile modulates the flank with seeded world-space
noise while preserving the displacement at the center and outer boundary.
See the [hill and lake](../../examples/terrain/hill_and_lake.json) and the
[stroke across all four corners](../../examples/terrain/raise_island.json).

A new edit after undo discards the redo branch. All issued IDs, including
those on discarded branches and history controls, stay reserved. The saved
log retains the commands needed to reconstruct the same history on restart.
`inspect` returns the canonical command for an active ID. Each input file is
bounded to 4 MiB and the format accepts up to 1,024 commands including history
controls. Budget exhaustion rejects the edit without evicting older history.

## Replay and identity

[Example inputs](../../examples/world/inputs.json) contain a version and an
ordered array of `{tick, command}` events. Ticks are absolute unsigned 32-bit
integers, starting at or after the scene's tick. Equal ticks keep list order.
`--ticks N` applies events through tick N inclusively as one transaction and
writes the resulting report. Replay samples the command timeline. The
60 Hz physics step belongs to `sim_core`. For a second sample, reload the
original scene before replaying the same input sequence.

Saves include `generator`, a validated `base_world_hash`, current `tick` and
a nondecreasing `command_ticks` array parallel to `commands`. Generator 2 and
seeded generator 1 also write unsigned 32-bit `seed` and `revision` together.
Generator 1 with seed zero preserves the original serialized bytes for existing
replay tapes. Handwritten scenes may omit these fields. Missing ticks and seeds
default to zero. The revision is always the log length, even when omitted.

`world_hash` is a deterministic FNV-1a 64-bit state fingerprint. Its input is
the base fingerprint of `wind/flat-64m/generator-N` for generator N, a
`/seed=N/` segment for a nonzero seed, the decimal current tick
and the concatenated compact JSON of active commands with sorted keys,
each followed by its decimal command tick. The snapshot also counts
`playing_ticks`, which excludes stopped intervals.
History controls, discarded edits and runtime generations are excluded so
undo restores the prior fingerprint at the same tick. This is a replay
identifier. Asset integrity uses SHA-256 separately.
The CLI also emits four `mesh_hashes` over the resulting little-endian vertex,
normal, triangle, shore and water data. These detect a change in derived
geometry even when the command stream is identical.

## Runtime boundary

A successful load publishes four 32 m chunks in SW, SE, NW, NE order.
The private mesher uses 1 m spacing for generator 1 (the compatible default)
and 250 mm for generator 2. Both evaluate the same integer coordinates on the
shared edge and one extra sample on either side for centered normals. Edits
invalidate overlapping chunk bounds, including the halo. A changed wet path
can also update the shore channel of a neighboring chunk. The producer
matches boundary vertices at identical XYZ coordinates and copies a
previously shared mesh only when its channel changes.
Material 1 denotes soil and 2 marks a path. Consumers receive triangle indices,
positions in meters, unit normals and one `ShoreSample` per solid vertex.
Water is a separate set of clipped triangles with depth to the final bed.
Overlapping lakes at the same elevation share a plane. Jolt consumes only
the solid faces. Call `replace_terrain` with the original handle and updated
chunk to retain its identity and wake nearby bodies.

Use `raycast` or `surface_below` to query the
nearest triangle, including stacked surfaces and vertical faces. No consumer
needs to know the mesher's sampling scheme. The `contracts.terrain_boundary`
CTest checks the Clang AST of the public interface, Ninja's actual include
dependencies and consumer sources. It also checks deliberate leaks.

Keep the `shared_ptr<const Snapshot>` alive while reading mesh or placement
references. A placement handle belongs to one World. Undo retires it, and
redo or reload issues a fresh generation. A previous snapshot stays readable.
A concurrent publisher that loses a revision race gets `REVISION_CONFLICT`
(exit 2). Re-read the snapshot before deciding whether to retry.
