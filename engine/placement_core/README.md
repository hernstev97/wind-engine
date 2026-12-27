# CPU placement

Link `placement_core`. Its public types use world metres (Z up), integer authoring
millimetres and SI loads. Only the integration test links the physics SDK.
A build or reset may allocate. Read queries and bridge steps use existing storage.
A rejected operation preserves the previous result. Keep borrowed views local
to one revision and copy any data needed after the next successful update.

## Path and props

1. Call `PathSpline::build(scene, scene.paths.at(i))` on an immutable snapshot, or
   pass integer `PathPoint` controls and a width directly. Rebuild when terrain,
   water, or controls change. The projected strip is separate from the legacy
   material IDs in the world mesh.
2. `samples()` includes every knot and both endpoints. Planar arc stations use
   centripetal Catmull–Rom interpolation with equal steps within each cubic.
   Tangents lie on the selected face. Adjust `origin_z_m` and `max_drop_m` to
   select a floor under an overhang. Folded local cross sections, gaps in
   support and downward-facing hits reject the build. The phase-zero domain
   has 2–128 controls within ±32 m and a maximum of 65,536 samples.
3. Draw only `strip()`. Each polygon follows a visible terrain triangle.
   The wet area is the part of a bed below a lake plane and inside its disk.
   A wet patch anywhere across the width cuts the whole cross section.
   `crossings()` contains merged arc intervals and projected centre points.
   A crossing can reach a route endpoint under water. Check for two dry banks
   before placing a bridge. A straight bridge follows the chord between them.
4. Use `distance_to_path_mm(x, y)` for centre-line distance or
   `excludes_vegetation(x, y, margin_mm)` for the closed half-width plus margin.
   Both use the same planar segments, including the crossings.
5. Call `PropPlacer::place(scene, origin_m, rules, accepted_hits)`. The returned
   hit is the prefab's foot pivot and geometric normal. Supply prior accepted
   hits for batch placement. Spacing checks three-dimensional pivot distances
   against those hits and saved placements. Prefab volume and orientation
   remain the caller's responsibility.

## Grass upload and CPU visibility

Use [meadow_packer.hpp](include/wind/placement/meadow_packer.hpp). On a new
revision, call `packer.build(scene, paths, scatter)`. Omit the masks to build
the snapshot's routes automatically. Prebuilt masks must match their routes
in order, including width and integer control points. Additional masks can
follow. The temporary XY index keeps triangle and chunk order for vertical
rays from 64 m. Exclude the closed path margin, faces below `min_normal_z`
and roots at or below each lake level plus vertical clearance inside its disk.
The stratum count per axis is 1–1,024. The default 336 gives 112,896 candidates
before exclusions. ID `1 + row * strata_per_axis + column` survives local edits.

At 60 Hz feed `field.read()` to `packer.update_from_meadow(view)`. A 256 × 256
grid at 0.25 m or an 800 × 800 grid at 0.08 m covers the entire landscape
from (−32, −32) m. Cells are centred half a step from the origin. Each call
replaces the full dynamic state. The outer half-cells clamp to their nearest
centres. Roots outside the half-open rectangle stay at the scatter height
with zero displacement and depth. The borrowed `instances()` span is ready
to copy before the next update. Each row below occupies 16 bytes.

| Byte | std430 fields |
| --- | --- |
| 0 | `vec3 anchor_m`, `float yaw_rad` |
| 16 | `vec3 normal`, `float height_m` |
| 32 | `vec2 bend_m` (horizontal tip displacement), `vec2 lay` (interpolated direction) |
| 48 | `float trample_depth_m`, `uint variation_seed`, `uint instance_id`, `uint reserved` (zero) |

For cumulative tracks, reset `GrassTrackHistory` with the field config.
After each successful meadow step, call `history.step(field.read())` once
and pass the successful result's view to the packer. The raw meadow keeps
the strongest contact. The optional mask recognizes a refreshed peak when
depth exceeds free recovery. Following at least one tick of release, a
peak of depth `p` compresses the remaining standing fraction, yielding
`d + p * (1 - d / height)` for recovered prior depth `d`. A held load keeps
one baseline. A weaker pass that never exceeds the recovering peak is
indistinguishable from recovery. Recovery uses the meadow's 1:1 biological
clock. This visual mask leaves the underlying wind and contact solver intact.

Allocate one `uint32_t` per accepted root. Compare sorted compute IDs with
the first `visible_count` entries from `GrassFrustumCuller::cull`. IDs are
sparse, so carry the packed index separately for draw lookup. Use float32
without contraction, six inward planes, inclusive squared 3D range and
`(variation_seed & ((1u << lod) - 1u)) == 0` for LOD 0–31. The reference
tests anchors only. Occlusion and actual drawn pixels require renderer checks.
A short span reports the required length without writing any output.

## Bridge

Pass two ground pivots to `BridgeAssembly::reset`. The two abutments compensate
for unequal bank heights. Six equal rectangular beams span them side by side.
Use the box centre, half extents and horizontal local X axis to create rigid
boxes. Keep a body handle per stable plank ID, independent of the order of the
remaining boxes.

Call `step` once per 60 Hz tick. Supply contact points on the nominal deck
top within 1 mm. Split supported mass among simultaneous contacts. An optional
additional downward impulse contributes `J / (1/60 s)` to `m g`. When a solver
reports total normal impulse including weight, pass zero mass to avoid counting
gravity twice. Contacts on a shared edge go to the positive local Y side.
Gaps, missing planks and off-deck points carry no force. A plank supports at
most 16 nonzero point loads per tick. Excess rejects the entire step.

`nature::Bridge` computes simply supported bending, reactions and failure at
the configured peak stress. The deflection is a quasi-static midspan reading.
It returns to zero on unloading. The rigid support boxes stay at rest until
failure. A failure immediately removes its box from `colliders()`. Consume
`events()` before the next successful step to retire the matching static body.
The event includes the released box for a later debris simulation.

The impulse boundary test uses a 2 m × 0.2 m × 0.04 m specimen with a strength
of 2.8125 MPa. A 5 N s central impulse in one tick produces 300 N and reaches
that stress. The default 18 MPa material has a different failure load.

See the [physical support test](../../tests/placement/jolt.cpp) and the
[geometry and history tests](../../tests/placement/geometry.cpp).
