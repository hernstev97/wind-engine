# CPU placement

Link `placement_core`. Its public types use world metres (Z up), integer authoring
millimetres and SI loads. The physics SDK stays behind `sim_core`.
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

## Editing a layout

Both the editor and `worldctl` build a candidate [Layout](include/wind/placement/layout.hpp)
before publishing an edit. It owns the projected strips, wet chords and bank
proposals. Preview and commit use the same surface queries, rounded XY
coordinates and conservative XY footprints. A rock needs a dry pivot on a
slope up to 38°, a ball up to 32° and both bridge feet up to 34°. Stored
pivots must be within 1 mm of the hit. Moving terrain out from underneath
a grounded object rejects the candidate.

* A `path` carries the entire `points_mm` array and `width_mm`. To edit one
  route, pass its original ID as `replace_id` and give the operation a fresh
  `id`. Control drags preview a temporary snapshot and commit one command on
  release. Undo and redo retain the original route slot.
* For `place`, `rock` uses the ground hit in `position_mm`. A `jolt-ball` with
  `"anchor":"ground"` stores its foot, and its centre lies one radius along
  the geometric normal. Without the anchor flag the legacy position is the
  centre. Reposition the single ball with `replace_id`.
* A `timber-bridge` stores its two bank pivots in `position_mm` and `end_mm`.
  The editor snaps to a wet interval with two dry banks. The resulting
  structure remains in place when the route changes. A second structure or
  prop cannot intersect its swept footprint. The two landings take 1.5 m
  each and leave a 32 mm gap at the ends of the clear span.

See the [authoring commands](../../examples/bridge) and the
[interactive checks](../../reports/wind-5/README.md).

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

[`GrassField`](include/wind/placement/grass_field.hpp) uses a 256 × 256
meadow with `accumulate_tracks` enabled. Its `step` accepts a terrain
contact in meters and a post-solve impulse in N·s. A missing contact ends
the sweep. The 0.458 m disk is the intersection of the 0.5 m sphere with
a 0.3 m canopy. The pressure curve reaches half depth at 1,200 Pa.
The renderer uses a 290 mm path margin and also masks oriented bridge
decks without paths. Call `pack` after the last tick of a frame.

For an external mask on a raw field, reset `GrassTrackHistory` with the field config.
After each successful meadow step, call `history.step(field.read())` once
and pass the successful result's view to the packer. The raw meadow keeps
the strongest contact. The optional mask recognizes a refreshed peak when
depth exceeds free recovery. Following at least one tick of release, a
peak of depth `p` compresses the remaining standing fraction, yielding
`d + p * (1 - d / height)` for recovered prior depth `d`. A held load keeps
one baseline. A weaker pass that never exceeds the recovering peak is
indistinguishable from recovery. Recovery uses the meadow's 1:1 biological
clock. The standalone mask leaves the raw wind and contact solver intact.
With the built-in mode, the compressed height also limits the spring target.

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
The event includes the released box and the response at failure.

The impulse boundary test uses a 2 m × 0.2 m × 0.04 m specimen with a strength
of 2.8125 MPa. A 5 N s central impulse in one tick produces 300 N and reaches
that stress. The default 18 MPa material has a different failure load.

The editor uses `timber_spec` for six 440 × 80 mm sections. The scored
plank at negative local Y has a calibrated failure stress of
`1.5 × (5 N s / Δt) × span / (width × thickness²)`. This represents a
designed weak point. An off-centre hit has a shorter moment arm. The scored
section uses an effective Young's modulus of 1.15 GPa. The five intact
sections use 10 GPa and are exempt from failure. The two-click crossing
in the solver test also checks their response to a second, harder impact
as the ball drops past the newly exposed edge.

In the [Jolt integration](../sim_core/src/ball.cpp) an added or persisted
contact identifies the supporting face. Each of four substeps measures the
ball's solved vertical impulse as `m × (Δv_z − g_z Δt)` after applying
buoyancy. Simultaneous top contacts share this resultant equally, an
approximation at joints. Accumulate impulse-weighted contact positions for
one 60 Hz tick. The rigid support stays at nominal deck height while the
renderer bends the board using the measured midspan deflection. On failure,
the same preallocated body becomes dynamic and receives the opposite
impulse at the contact point. The released plank has density 550 kg/m³.
Jolt clips its oriented volume at the lake plane for buoyancy in fresh water.

The [solver boundary test](../../tests/placement/bridge_physics.cpp) launches
1 kg into a 2 m clear span. It measures the delivered impulse, release
velocity and fall, checks the reinforced control and counts heap calls from
the first update. The separate replay compares the binary poses of the ball
and all six bodies across two processes.

See the [physical support test](../../tests/placement/jolt.cpp) and the
[geometry and history tests](../../tests/placement/geometry.cpp).
