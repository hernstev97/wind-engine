# Command & CLI Protocol

## Single Transaction Format

Every world mutation — whether drawn with a mouse in `editor_app` or submitted by an agent via `worldctl` — is an atomic UTF-8 JSON transaction using integer millimeters relative to world origin:

```json
{
  "schema": 1,
  "id": "lake-01",
  "op": "lake",
  "center_mm": [0, 0],
  "radius_mm": 7000,
  "depth_mm": 1400,
  "water_level_mm": -400,
  "wet_band_mm": 350,
  "falloff": "smooth"
}
```

The core supports `terrain.stroke`, `lake`, `lake.level`, `path`, `place`, `undo`, `redo`, `play` and `stop`.

## CLI Tools

```sh
worldctl schema --json
worldctl validate world.json
worldctl apply world.json --command op.json --out next.json
worldctl inspect next.json --id lake-01
worldctl replay next.json --inputs run.json --ticks 600 --report cpu.json
worldctl apply examples/terrain/hill_and_lake.json examples/terrain/raise_island.json --out island.json --if-revision 8
rendercheck capture next.json --inputs run.json --tick 180 --views views-3.json --out run-001
wind_import .cache/pbr/source runs/rock.mesh
```

Append `--if-revision N` to validate, apply, inspect or replay to require
that source command count. A stale precondition returns `REVISION_CONFLICT`
and exit 2 before writing anything. See [world data](world-data.md) for
stroke profiles, lake bounds, generator versions and mesh fingerprints.

## Contract & Determinism Rules

* **Validation:** Unknown fields, duplicate IDs, wrong units, or out-of-range parameters leave both disk and active state untouched.
* **Structured stdout JSON:** Every CLI invocation prints JSON containing at least:
  `schema`, `status`, `code`, `file`, `pointer`, `op_id`, `tick`, `world_hash`, `elapsed_ms`. Human diagnostics go to `stderr`.
* **Exit codes:**
  * `0` — Pass
  * `2` — Invalid input or merge/ID conflict
  * `3` — Domain/simulation failure
  * `4` — Performance or VRAM budget violation
  * `5` — Missing prerequisite or `GPU_BUSY`
* **Atomic saves:** Write to temporary file + atomic rename. Savegames store base world hash, schema/generator version, tick, sorted event state, and deltas for trails/fractures/bodies. Unknown future versions fail cleanly without touching the original file.
* **Hot reload:** Rebuild only dirty chunks; swap shaders only after reflected descriptor-layout match; retire old GPU resources strictly after their last fence completes. Broken edits keep the last valid frame visible and flag the rejected revision.

The offline scan importer also emits `asset_id`. Missing provenance
(`LICENSE_REQUIRED`), data differing from declared hashes (`ASSET_HASH`)
and malformed documents (`INVALID_GLTF`) return 2. A rejected import leaves
the last published mesh intact. See the [outdoor reference](../reference/pbr.md)
for the supported subset.

## Live editor commands

Start the [editor on a working copy](../human/overview.md#try-the-editor)
with an explicit `--ipc` endpoint. From another terminal, set `work` to that
same directory. The initial scene has revision 6 and generation 0.

```sh
tool=build/release/bin/worldctl
"$tool" --ipc "$work/editor.sock" status
"$tool" --ipc "$work/editor.sock" apply examples/editor/island.json --if-revision 6 --if-generation 0
```

Only the local user can connect. Each connection carries one request of
at most 64 KiB. Live `apply` requires `--if-revision`. Read `generation`
from status and include `--if-generation` whenever it is nonzero. A reload
can replace history without increasing the revision. On `REVISION_CONFLICT`,
read status again before retrying. Finish a brush stroke, close prompt or
play session before applying another edit.

The editor validates the command and owns the undo history. Ctrl+Z undoes
the island and Ctrl+Y restores it. Each step increments the revision.
Ctrl+S saves the draft. [Live reload and pause](rendercheck.md#interactive-editor)
use the same session.
