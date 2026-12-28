# Nature simulation for WIND-5 and WIND-6

Link `nature_sim` and include the needed [public headers](include/wind/nature).
The library owns no terrain or rendering state. One owner advances each instance.
A second thread can run an independent instance with the same inputs.

## Tick and read contract

1. Configure the wind schedule and plank section with `reset`. Call `Meadow::reset`
   to allocate the field. The default 400 × 250 grid covers 32 × 20 m.
2. At 60 Hz call `WindField::step` once, then `Meadow::step` with that field and
   the current contacts. A sole is one disk. A rolling contact supplies the
   previous and current XY positions. Use separate disks across a teleport.
3. Pass this tick's six load sets to `Bridge::step`. Map contact positions to
   distance along each span. Supply the downward force in N or a uniform
   pressure in Pa over the whole face. Count each load once. A failed step
   preserves that instance's state, clock and events.
4. Read `Meadow::read()` as contiguous float channels. Index `y * columns + x`
   addresses the centre at `origin_m + (x + 0.5, y + 0.5) * cell_m`. Bend is a
   horizontal tip displacement, depth is lost standing height, and lay is the
   last dominant sweep's direction. Obtain actual root positions and normals
   from the host's surface queries. Copy channels, `Bridge::planks()` and
   `Bridge::events()` into caller-owned storage before handing off across
   threads or advancing again. The spans borrow live storage.

## Models and limits

- Wind uses the [neutral log profile](https://doc.openfoam.com/2312/tools/processing/boundary-conditions/rtm/derived/atmospheric/atmBoundaryLayer/)
  with zero displacement height. The multiplier is
  `log(1 + z / z0) / log(1 + zref / z0)` for height above the surface.
  A delayed turning front rotates the mean. Up to 16 drifting spherical
  gusts add XYZ velocity with a smooth ramp and compact radial support.
  This is prescribed flow with no obstacle or pressure solve.
- The horizontal [drag force](https://www1.grc.nasa.gov/beginners-guide-to-aeronautics/drag-equation/)
  is `0.5 * rho * CdA * |u| * u` with air density 1.225 kg/m³. Divide by
  stiffness for the equilibrium tip displacement, capped at 85% of standing
  height. The 3.2 Hz spring (damping ratio 0.81) advances analytically for a
  constant target over the tick and settles at float resolution.
- Mean contact pressure is `(mass * 9.80665 + impulse / stop_time) / area`.
  The parabolic pressure profile integrates to the applied force. Peak pressure along the sweep
  sets a saturating depth `height * p / (p + half_depth_pa)`. Overlaps keep
  the deeper mark. Recovery uses a 60 s default half-life and a fixed 1:1
  biological clock. Marks below 1 µm clear. The grid samples cell centres,
  so choose spacing fine enough to resolve the footprint. Capacity is
  1,048,576 cells and 32 sweeps per tick.
- Set `MeadowConfig::accumulate_tracks` for repeated crossings. The field
  keeps the raw peak for contact detection and compresses the remaining
  standing height on re-entry. Both `read().depth_m` and the spring's drag
  limit use the accumulated depth. A held pressure keeps one baseline.
  Leave the flag off for the original peak response or an external
  `GrassTrackHistory` mask. Applying that mask twice is rejected.
- Each plank is an independent, simply supported rectangular beam. For
  width b and thickness h, `I = b h³ / 12`. Reactions balance the uniform
  line load `w = pressure * b` and up to 16 point forces. The shear zero
  or sign change gives the peak moment. Midspan sag superposes the
  small-deflection solutions. `M h / (2 I) >= strength_pa` emits one event
  with the pre-break response and clears support. Subsequent ticks leave
  the plank broken until reset. Stiffness and strength are configurable
  game parameters. Self-weight, fatigue and fragment dynamics are outside
  this quasi-static model.

## CPU verification

Run these checks at the repository root with Clang and strace installed.

```sh
set -e
python3 scripts/setup_deps.py --cpu-only
for p in cpu-only debug-asan debug-tsan release
do
  cmake --preset "$p" -DWIND_GRAPHICS=OFF
  cmake --build --preset "$p" -j 6
  ctest --preset "$p" -V
done
cmake --build --preset cpu-only --target format-check
cmake --build --preset cpu-only --target tidy
python3 scripts/bench_rebuild.py --out build/rebuild.json --strace "$(command -v strace)" --seed 636
```

The [tests](../../tests/nature) compare closed forms, independent integration,
and every tick of two concurrent 180-tick replays on the same build. Changing
one gust must change the recording. The ASan allocation test checks the hook
against initialization, then covers 120 complete ticks including a fracture.

The [Release workload](../../tests/nature/workload.hpp) advances 100,000
springs, two travelling gusts, two moving contacts and six loaded planks.
The timer covers the full CPU step and excludes setup and final readback.
Each process warms up for 180 ticks and measures 1,000 wall-clock samples.
The test requires motion, traces and intact loaded planks, and exits 4 if
nearest-rank P95 exceeds 3 ms. CPU counts establish simulation activity only.

On an i7-13700F with Clang 23.1.5 (`-O3`), three alternating pairs of fresh
processes produced the following wall-clock measurements in milliseconds.
The second case reverses gust travel. No samples were dropped.

| Case | P95, run 1 | P95, run 2 | P95, run 3 | Worst single step |
| --- | ---: | ---: | ---: | ---: |
| Forward | 1.944 | 1.933 | 1.950 | 2.986 |
| Reverse | 1.514 | 1.980 | 1.961 | 3.216 |

Each final field had 97,720 unmarked tips bent at least 1 cm, 2,280 marks
deeper than 1 mm and at least 24,016 tips moving over 10 µm in Y in the last
tick. These timings apply to this workload and host.

```sh
for run in 1 2 3
do
  taskset -c 10 build/release/bin/nature_bench
  taskset -c 10 build/release/bin/nature_bench --reverse
done
```

## Local water flow (WIND-14)

[ShallowWater](include/wind/nature/shallow_water.hpp) runs one real-time 60 Hz
tick per `step()`. Evaporation uses the same 1:1 clock. At reset, provide a
local hydraulic bed in metres, including the tops of solid obstacles. The
caller can sample surface queries or rasterize chunk geometry. The solver
has no access to terrain storage. Coordinates follow the meadow convention.
Each spring divides its full discharge equally among covered cell centres
inside the patch. A disk covering no centre is rejected. Reset copies inputs
and reserves all channels and one possible emitter per internal face.
Views borrow storage until the next successful step, reset or move.

### Transport

Each internal face has one signed velocity. Reconstruct the two wet depths
`a, b` above the higher bed, clipped at zero. For cell width L and substep dt,

```text
u* = u + g dt (a - b) / L                    g = 9.80665 m/s²
h  = upwind depth above the sill (a or b)
u' = u* / (1 + dt (drag + g n² |u*| / h^(4/3)))
Q  = L h u'                                  m³/s
```

This local-inertia model uses wide-channel Manning resistance and linear
drag. It omits horizontal momentum advection. The two cells book opposite Q.
Open sides drain outward at critical speed sqrt(g h). Other sides are sealed.
Each tick adds springs and removes at most the available depth by evaporation,
then subcycles. With c = sqrt(g max_depth) and U the previous maximum absolute
face speed, dt is at most `0.24 L / (max(U, c) + 1.25 c)` for a moving or wet
grid. Pressure can add at most 0.24 c. Each face can therefore transfer at
most 24% of its donor and the two-axis Courant sum is at most 0.48.
Depths below 0.1 µm remain stored but cannot drive outflow. Trial speeds
below 1e-10 m/s snap to zero. Values below 1e-100 in magnitude are treated as
zero on input to the bed, origin and depth channels.

`WaterTick` records total external volumes over the tick. The last substep
supplies instantaneous flux, face-averaged velocity and a dimensionless
foam proxy from normal velocity differences divided by local wave speed.
For an exposed drop above threshold with sufficient discharge, a jet leaves
the face midpoint at upstream surface height, normal to the edge. For drop H
to the neighbouring water surface, flight time is sqrt(2 H / g). The landing
point assumes that plane continues horizontally. It can lie outside the patch.
Emitters describe the flow already transferred to the neighbour. They do
not remove more water or simulate airborne storage, spray or 3D collisions.

### Operating range and checks

Use up to 262,144 cells of side 0.1–100 m, initial depths 0–100 m, bed levels
within ±100 km and up to 64 fixed sources with combined local rise at most
1 m/tick. A tick starting above 1,000 m depth returns a capacity error.
The CPU budget applies to the measured patch and flow. Deep water on small
cells needs more substeps. Replay is bitwise on the same build and platform.

```sh
python3 scripts/verify_cpu.py -j 4
build/verify-cpu/release/bin/nature_tests water
build/verify-cpu/debug-asan/bin/nature_tests allocations
build/verify-cpu/release/bin/water_bench
```

The [hydraulic tests](../../tests/nature/water.cpp) include a 2,000-tick
closed basin, an initially dry valley, matched obstacle runs and a 3 m
cliff. The [Release benchmark](../../tests/nature/water_benchmark.cpp)
checks 64² and 128² wet sloping patches with an open east boundary, 120
warmup and 1,000 timed ticks each (wall P95 ≤ 3 ms). After 100,000 ticks
of wet relaxation, P95 must stay within twice both active and unexcited
control P95. The ASan allocation test fills every internal edge with jets.

## Lake interaction

[LakeWaveField](include/wind/nature/lake_wave_field.hpp) is a small-amplitude
disturbance around a fixed lake level. It takes a copy of the wet mask and
depth in metres. It does not transport hydraulic volume between basins,
update the shoreline, or read terrain. Use ShallowWater for bulk flow.
All clocks here run at 1:1, 60 Hz. No ecological time scale applies.

1. Reset with a southwest origin and row-major depth. Dry cells are zero.
2. Submit BodyContact at world XY for a foot, ball or plank. Supply positive
   downward entry speed once and XY travel every moving tick at the updated
   position. A dry or outside centre is ignored. The caller supplies contact
   area, effective mass and footprint radius. No physics SDK is needed.
3. Call step(wind) once per tick with the shared WindField. Advance wind
   once in the caller after sampling all consumers. Read borrowed spans
   before the next mutation. Add height_m to level_m for world Z.
   velocity_m_s is the last substep's vertical rate. landings counts wet
   returns this tick. Droplet slots with remaining_s > 0 are live.

### Waves and stability

Each wet east/north face stores normal speed u and harmonic depth D.
Dry and exterior faces carry zero flux, giving a reflecting boundary.
With cell width L, elevation h, linear viscous drag rate r, and substep dt,

```text
(1 + r dt/2) u' = (1 - r dt/2) u - dt g grad(h)
v' = -div(D u')
h' = h + dt v'
```

This discretizes h_tt + r h_t = g div(D grad h), with long-wave speed
sqrt(g D) at constant depth. Equal substeps keep sqrt(g max_depth) dt/L
at most 0.65, below the 2D bound 1/sqrt(2). energy_j() uses the staggered
wave energy in joules, excluding foam, contacts and airborne spray.

```text
E = rho L²/2 [sum_cells(g h²) + sum_faces(D u (u - dt g grad(h)))]
```

The cross term accounts for the half-step velocity offset. Summation by
parts cancels the pressure work, leaving a loss per unforced substep of
rho L² r dt sum_faces(D ((u'+u)/2)²), up to rounding and the rest cutoff.
Values below 1e-14 in magnitude snap to zero. Once per second the field
clears residual offsets if all heights and speeds are below 1e-12 in SI.

### Contact and spray model

For mass M and area A, the entrained mass m is 1000 kg/m³ times A times
the lesser of radius R and depth D. The inelastic transfer factor is
M/(M+m). Horizontal speed U sweeps a fraction min(1, U step_s/(2 R))
per tick. Add this fraction of U to entry speed, multiply by the transfer
factor and m, and divide by the water mass under max(A, L²) at depth D.
Ten percent of this speed drives a radial face pulse via differences of
a squared parabolic footprint (minimum radius 1.5 cells). Overlapping
footprints produce the wake. Foam uses the same contact drive before
depth dilution, scaled by 0.25 s/m, clamped to unity and decayed at 2/s.

Spray uses the transferred speed from entry plus 35% of travel speed.
At least 1 m/s and 0.5 N s are required. Emit two drops plus one per
whole N s, limited to 32 and ring capacity. A seeded generator distributes
directions uniformly, radial speeds at 15–45% and vertical at 35–75% of
spray speed, with 25% of body travel added. These coefficients are
empirical. The cyclic writer overwrites old slots on wrap. Spray is a
tracer effect, with no mass subtraction or back reaction on bodies.

Each tick integrates dv/dt = k (wind - v) - g Z analytically with air
sampled at world XY and height above the local surface. End-of-tick
cell tests retire drops over land, outside the patch, after 5 s or upon
water entry. A wet hit can add 0.1% of downward speed (capped at 5 mm/s)
to a secondary pulse without spawning more spray. No swept collision,
breaking waves or inundation is modeled.

Up to 262144 cells, 0.05–100 m spacing, depth 1e-6–100 m or dry, and
65536 slots. Replay is bitwise on the same platform and build. The budget
covers the tested workload. Deep fine grids require more substeps.

```sh
build/verify-cpu/release/bin/nature_tests lake
build/verify-cpu/debug-asan/bin/nature_tests allocations
build/verify-cpu/release/bin/lake_bench
```

The benchmark uses 1 m depth, 0.25 m cells, 256 slots, a 3 m/s moving
contact with entry every eighth tick and 8,2 m/s reference wind. Each
64² and 128² run warms up for 180 ticks and times 1000 active ticks
including contact submission. After 18000 calm ticks, require zero wave
energy and compare 1000 alternating settled and unexcited timings.
Active wall P95 must stay within 2 ms and settled P95 within twice both
active and control. The separate 100000-tick test scans all public fields.
