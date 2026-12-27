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
intact. Serialize writes to the same destination across separate processes.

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
| `terrain.stroke` | `center_mm` (XY), `radius_mm`, nonzero signed `delta_mm`, `falloff` | Adds a radial displacement, rounded to millimeters and clamped to the vertical range. |
| `lake` | `center_mm` (XY), `radius_mm`, `depth_mm`, `level_mm`, `falloff` | Lowers the bed toward level minus depth. The snapshot keeps the water level at the lake center's Z. |
| `path` | `points_mm` (2–128 XY pairs), `width_mm` | Marks cells within half the width of the polyline. Adjacent points must differ. |
| `place` | `position_mm` (XYZ), `prefab` | Records a manual placement at an explicit world position. The command ID is its persistent ID. |
| `play`, `stop` | None | Change playback state. New worlds start stopped. |
| `undo`, `redo` | None | Move one step back or forward, including playback changes. |

Radius ranges from 1,000 to 32,000 mm. Falloff is `linear` or `smooth` (cubic
smoothstep). Stroke magnitude and lake depth range from 1 to 16,000 mm.
Lake level ranges from −16,000 to 0 mm. Width ranges from 1,500 to 32,000 mm.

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

Saves include generator version 1, a validated `base_world_hash`, current
`tick` and a nondecreasing `command_ticks` array parallel to `commands`.
Handwritten scenes may omit these fields. Missing ticks default to zero.

`world_hash` is a deterministic FNV-1a 64-bit state fingerprint. Its input is
the base fingerprint of `wind/flat-64m/generator-1`, the decimal current tick
and the concatenated compact JSON of active commands with sorted keys,
each followed by its decimal command tick. The snapshot also counts
`playing_ticks`, which excludes stopped intervals.
History controls, discarded edits and runtime generations are excluded so
undo restores the prior fingerprint at the same tick. This is a replay
identifier. Asset integrity uses SHA-256 separately.

## Runtime boundary

A successful load publishes four 32 m chunks in SW, SE, NW, NE order.
The current private mesher samples a one-meter grid with a shared normal
halo. Edits invalidate only overlapping chunk bounds, including the halo.
Material 1 denotes soil and 2 marks a path. Consumers receive triangle indices,
positions and normals in meters. Use `raycast` or `surface_below` to query the
nearest triangle, including stacked surfaces and vertical faces. No consumer
needs to know the mesher's sampling scheme.

Keep the `shared_ptr<const Snapshot>` alive while reading mesh or placement
references. A placement handle belongs to one World. Undo retires it, and
redo or reload issues a fresh generation. A previous snapshot stays readable.
A concurrent publisher that loses a revision race gets `REVISION_CONFLICT`
(exit 2). Re-read the snapshot before deciding whether to retry.
