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
  "level_mm": -400,
  "falloff": "smooth"
}
```

Supported core operations: `terrain.stroke`, `lake`, `path`, `place`, `undo`, `redo`, `play`, `stop`.

## CLI Tools

```sh
worldctl schema --json
worldctl validate world.json
worldctl apply world.json --command op.json --out next.json
worldctl inspect next.json --id lake-01
worldctl replay next.json --inputs run.json --ticks 600 --report cpu.json
rendercheck capture next.json --inputs run.json --tick 180 --views views-3.json --out run-001
wind_import .cache/pbr/source runs/rock.mesh
```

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

## WIND-4 outlook

Broader asset and shader reload, live IPC undo through the same transaction
history and a one-click editor GPU pause remain future editor requirements.
The [calibration window](rendercheck.md) already watches scene revisions,
scan input validity and one reflected compute entry.
