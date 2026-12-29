# Editor and capture contract

Run commands at the repository root. See [dependency setup](dependencies.md) and
the [procedural rig](../reference/calibration.md) or the
[outdoor material reference](../reference/pbr.md). The former selects
`rotor`, `beacon` and `marker` prefabs. The latter adds a licensed scan and
calibration objects. Unknown render prefabs are rejected. The integer
command format is in [world data](world-data.md).

## Windowless agent tests

**Agent tests always run without a visible desktop window.** Use
`wind_editor --headless` or, for real SDL3 swapchain checks only,
`scripts/headless_window.py`. Never show a window on the user’s desktop,
steal focus, grab the desktop or fall back to a visible launch. The
`--visible` switch on `verify_editor.py` and `verify_bridge.py` is reserved for
human debugging. It cannot record a clip. Start each run with fresh paths.

```sh
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin
"$tool/wind_editor" examples/editor/scene.json --headless --validate --script examples/headless/events.json \
  --out runs/first-editor --video runs/first-editor/window.mp4
python3 scripts/preflight_visual.py --layout runs/first-editor/layout.json
"$tool/rendercheck" capture examples/calibration/scene.json --views examples/calibration/views.json \
  --tick 0 --validate --verify-motion --out runs/first
```

The native editor creates no SDL window, platform surface or swapchain.
The hardware Vulkan 1.3 renderer blits the scene to an RGBA8 image and
draws the same Dear ImGui overlay into it. A transfer-to-host barrier, fence
and mapped-memory invalidation precede the readback. The editor keeps the
same resolution as its interactive counterpart. Choose `--height 540`, `720`
or `1080`. File-based scripts default to 540 rows. The [gallery](#scene-gallery)
defaults to 1080. Place a file before the flags and use a working copy for saves.

### Input and evidence

[The short example](../../examples/headless/events.json) uses schema 1 with
an `events` array. The first frame initializes the UI. Each subsequent frame
represents two 60 Hz ticks for a file or one for a gallery scene. `--tick`
freezes playback. The same controls handle SDL and scripted inputs. The
script delivers physical client coordinates with the origin at top left.
Button transitions have an idle frame for deferred ImGui actions.

| Event | Fields and behavior |
| --- | --- |
| `move`, `down`, `up` | `x`, `y` in pixels. Press and release take `button` 1 (left), 2 (middle) or 3 (right). |
| `click` | Give `x`, `y` or an exact enabled `widget` label. The latter resolves its current center. Missing, ambiguous, disabled or missed targets fail. |
| `drag` | `points` contains 2–256 pixel pairs. Optionally select a `button`. Camera drags (2 or 3) accept `"continuous":true` for one held position per frame. |
| `wheel` | Use `x`, `y`, signed nonzero `delta` in −32…32 and optional `ctrl` or `shift`. |
| `key` | `key` is `ctrl+z`, `ctrl+y`, `ctrl+shift+z`, `ctrl+s`, `space`, `w`, `e`, `p`, `b`, `c`, `g`, `escape` or `f9`. |
| `key_down`, `key_up` | Hold or release `w`, `a`, `s`, `d`, `shift` or `space` during robot Play. Use `wait` to advance with the keys held. |
| `focus` | `focused` simulates focus loss or return inside this ImGui context. |
| `capture`, `wait` | Hold for one frame or for the requested `frames` count. |
| `await_ipc` | Requires `--ipc SOCKET`. Wait up to 15 seconds for `changes` accepted live transactions without advancing simulation time. |

A regular file may contain at most 1 MiB, 4096 steps and 18000 scripted
frames. On any step add `"capture":"name"` for a subdirectory or
`"expect":{"revision":7,"action":"commit"}` for exact receipt checks.
A rejected placement records `rejected_placement` and leaves the draft
unchanged. A missed click or failed assertion exits 3 with evidence.
Use [the bridge script](../../examples/headless/bridge.json) through
`verify_headless.py` so live commands reach both IPC barriers.

- `events.jsonl` records input, actual widget and ID, action, action frame,
  completed frame, revision, world hash, motion tick and diagnostics. For
  editor commands `action_code` and `op_id` identify the actual transaction
  result. `code` reports the script assertion result. Frame
  indices start at zero. IPC receipts include accepted edits and rejections.
  Draft and visible hashes can differ during Play, a preview or a paused edit.
- `layout.json` contains every frame, panel ID, label, rectangle and clip
  rectangle, with widget IDs, labels, rectangles, full text bounds and
  interaction flags. Coordinates are `[left, top, right, bottom]` in pixels.
  Static text has ImGui ID zero. A slider has a separate text label and a
  null value rectangle. The editor fails on clipped controls or text.
  The offline `--layout` gate recomputes containment and checks all counts.
  The optional top-level `panel_width` and `panel_height` override tool-panel
  dimensions in 540p design units for right and bottom edge negative tests.
- `rgb.png` includes the controls. Top-level `"planes":true` adds matching
  `scene.png`, `id.u32.bin` and `depth.f32.bin` before UI composition. Requesting
  these planes preserves the brush ring in RGB. Depth and IDs stay unchanged.
  The frozen background during GPU pause excludes the ring.
  Each named capture and the last frame have a report. `--video FILE.mp4` pipes all
  completed RGBA frames directly to CPU FFmpeg (`-hwaccel none`, libx264,
  30 fps for files, 60 fps for gallery scenes). Choose a fresh file directly in the output folder or outside it.
- `--script -` accepts one JSON event per line on stdin in real time. End with
  EOF or `{"event":"end"}`. The driver reads the atomically replaced
  `frame.rgba` (native uint64 frame number then RGBA bytes) and waits for
  receipts. Each real-time clip sample records its `editor_frame` index for
  lookup in the layout dump. Direct `--video`
  requires a regular fixed-clock script.

### Real swapchain and host audit

```sh
python3 -B scripts/verify_headless.py --out runs/headless
python3 -B scripts/verify_editor.py --out runs/editor --clip --bench
python3 -B scripts/verify_bridge.py --out runs/bridge --clip --bench
python3 -B scripts/headless_window.py --report runs/swapchain/desktop.json -- \
  python3 -B scripts/swapchain_smoke.py --out runs/swapchain
```

The default verification scripts isolate their child and save `desktop.json`
when a desktop is present. For a standalone native command, prepend
`python3 scripts/headless_window.py --native --report runs/audit.json --`.
The observer counts only Wind Engine clients on the host X11 root and KDE
Wayland task list before, during and after the test. A new client fails the
run. No host display is a valid CI environment and yields an empty source
list. It does not constitute a measurement on a live desktop.

The swapchain wrapper creates a private runtime directory and removes host
display variables. Bubblewrap gives `gamescope --backend headless` and its
children private mounts for X11 sockets and user runtime directories, plus
a separate network namespace for abstract sockets. The GPU device and
machine-wide lock remain shared. Before launching the test the wrapper
checks all three boundaries, the X socket peer and the compositor arguments.
The host observer stays outside. A new matching KWin title fails the test even
for a startup entry. The audit distinguishes a window from a startup entry
without recording the title, PID or another application's name.
The compositor uses Mesa lavapipe when installed. The child restores the
hardware driver selection and uses only the nested X11 display. A child
receipt preserves the actual test exit code. On SIGINT, SIGTERM or SIGHUP
the wrapper stops the private process group, marks the audit with
`interrupted_by` and exits with 128 plus the signal number. Repeat interrupted
tests with fresh output paths. The smoke checks exclusive
ownership, software presentation, resizing and resuming twice. It compares all
pixels against a second native run and uses the private display as a positive
control for the window observer (one mapped client). The GPU,
terrain, PBR and calibration benchmark scripts enter this wrapper automatically.

## One viewport, two destinations

`/tmp/wind-engine-gpu.lock` is a
persistent machine-wide inode on the host. Both tools attempt a nonblocking
exclusive flock before SDL or Vulkan starts. The descriptor stays alive through
renderer and window teardown, including on exceptions. Contention returns
`GPU_BUSY` and exit 5. A symlink, invalid file or permissions failure returns
`LOCK_ERROR`. Never delete or replace the lock while a process might hold it.
Separate container temp mounts must share the same inode to share this lock.

In the editor use Space for playback, C to cycle views, Ctrl+Z for undo,
Ctrl+Shift+Z for redo, and Escape to quit. The controls call the same World
transactions as the CLI. Local actions stay in the editor session. With
`--watch`, replace the scene atomically to publish a new file revision.
A staged load compares the ordered edits that affect each terrain chunk,
preserving clean meshes. A bad revision keeps the last accepted snapshot
and adds a rejection message. `--tick` freezes time for reproducible inspection.
`--frames N --out runs/editor` writes the final view and the actual acquired
swapchain image before ImGui. A watched window writes them on close.

Both programs use the same immutable snapshot, Slang shader entry points,
compute culling, indirect draw, directional shadow and dynamic rendering
attachments. The editor blits the result, adds the ImGui overlay and presents.
The offscreen tool reads the scene attachments without a window or SDL.
The GPU needs Vulkan 1.3, dynamic rendering, synchronization2, maintenance4,
multi-draw indirect, six color attachments and a graphics/compute queue with
timestamps. Only the swapchain path needs presentation support. CPU devices are excluded.

## Scene gallery

The editor opens **Showcase** without a scene argument. Use
`--scene showcase|rapids|valley|underwater|editor`, `--showcase` or `--rapids`.
An explicit file selects the original document mode and cannot be combined
with a gallery name. The older `--valley` route remains available.

- The five top buttons stage a fresh world and controller, drain both
  submission slots and clear scene resources and temporal history. The
  device, window, shader pipelines and loaded material libraries survive.
- Showcase and **Stromschnellen** share the [river fixture](../../tools/capture/river.cpp)
  with `rendercheck rapids`. The editor advances 80 real 250K solver steps
  offscreen before presenting the falls. Both reaches have a lower sill
  downstream. Showcase adds a deeper channel, a six-plank crossing, wind
  grass, scans and unit-07.
- Run `python3 -B scripts/check_river_surface.py runs/tour` on a complete
  two-resolution gallery tour. It follows dark traces between the bright
  shoulders of the falls, reconstructs the downstream surface height from
  depth and checks the pool's reflection bands and submerged terrain.
  These image thresholds supplement visual review. Use `--profile` and
  `--movie` for the matching flight readbacks and the Snell view.
- Fly with WASD, Shift, Q/E and right drag. H toggles the interface. C
  cycles cameras. **Kamera** holds Hi-Z and cluster controls for the two
  meshlet scenes. **Licht** contains the sun slider and effect switches.
  **Play** is available everywhere except **Stromschnellen**. The first
  Esc releases captured look. Stop restores the previous draft and view.
- **Editor-Wiese** saves a local draft in `runs/editor/scene.json` and reopens
  it on selection. Finish and save edits before switching. Other gallery
  scenes and the built-in camera presets are read-only.
- For camera playback, a gallery script can use `{"event":"flight","path_mm":[[6000,0,500,0,0,-800]]}`.
  Each row supplies eye XYZ and target XYZ in millimetres for one live
  render tick. The active lens stays fixed. Use a free camera.

```sh
python3 -B scripts/check_showcase.py --out runs/tour
python3 -B scripts/check_showcase.py --check runs/tour
python3 -B scripts/bench_showcase.py --out runs/showcase-bench
python3 -B scripts/bench_showcase.py --check runs/showcase-bench
```

The [tour](../../examples/showcase/tour.json) uses ordinary widget, key and
pointer events. It checks both display sizes, synchronized attachments,
movement, underwater optics and like-for-like display memory after two warm
cycles. For river captures, `foam.png` contains the surface froth visible
through the crest layer. The tour counts it against the water IDs, requires
zero coverage with foam disabled and checks that it returns on reactivation.
The air hemisphere draws the same live waterfall strips as the main view.
An underside hit keeps water ID 2. Bit 24 in its optics marks transmitted
sheet samples, counted separately as `refracted_falls_pixels`. The tour
checks both pools, disables and restores the waterfall at a fixed camera,
and rejects airborne spray on the submerged views.
The separately linked editor probe draws ImGui without the JSON layout
recorder and counts calls from the executable and static archives. The timed
workload uses the same scene with a walking robot and active river, without
UI or readback during the measured 1,800 frames.

For a native review, `scripts/acceptance_bundle.py --label NAME --showcase-review
--evidence runs/NAME` takes the above outputs in `tour` and `bench`, the atmosphere
and underwater runs in `verify/release/{regression,underwater}`, the valley
reference in `verify/release/meshlets/hero`, and the matching editor and CLI
readbacks in `switch`. Include the exported tree ID in `git-tree`. Verification
replays the measurements, reports failed launches and returns `REVIEW_ONLY`.
Exit zero confirms integrity. These snapshots cannot produce a release handoff.

## Interactive editor

The [editor quick start](../human/overview.md#try-the-editor) uses a private
copy of `examples/editor/scene.json`. In file mode Save writes to the open file. Use `--height`
540, 720 or 1080 for the initial size. The default `--quality native` follows
the drawable in pixels, preserving aspect up to 3840 × 2160. Zero extents
suspend presentation. `fast` uses 75% per axis, capped at 1280 × 720, with
one sample. `4k` fixes the scene at 3840 × 2160 for stills. The editor uses
a linear blit before drawing UI. Software pause keeps its startup-size source.

Two flight slots own command pools, timestamps, acquire semaphores, descriptors
and mutable uploads. The present semaphore follows the acquired image.
Each slot stages wind bends as two floats per root. The remaining grass data
uses 64-root pages compared against that slot’s last upload. Adjacent dirty
pages share a copy region. Transfer writes become visible to compute and
vertex shaders before culling and drawing, including direct grass draws.
Single-queue image barriers order shared render targets. Readback, shader
replacement and resizing retire outstanding work before accessing it.
GPU timings follow completed submissions. The native benchmark includes
the last two fences and checks all 1,800 timestamp sets.

Run `python3 scripts/wind11_resize.py --out runs/resize` for the private
swapchain stress test and `python3 scripts/wind11_quality.py --out runs/quality`
for the robot comparison. With the pinned validation layer on `VK_LAYER_PATH`,
run `build/release/bin/wind_resize_probe` for zero extents, odd dimensions,
the cap, exact native pixels and linear interpolation.

Use `--character ball` (default) or `--character robot`, or select **Kugel**
or **Roboter** while stopped. See [unit-07](robot.md) for movement controls,
the optional `--movement-spec` file and a scripted crossing.

In file mode the interactive window watches the scene and Slang sources. A shader
directory passed to `--watch-shader` reloads all 25 entries from one
generation, including changes to shared includes. Each module must pass
SPIR-V validation and reflection. `--live-asset DIR` loads a static glTF,
buffer and PNG together. See the [editor report](../../reports/wind-4/README.md)
for the asset example and [IPC contract](command-protocol.md#live-editor-commands)
for shared undo. Invalid reloads retain the last valid scene.

Play starts an isolated Jolt run. Stopp restores the draft and camera.
F9 records a short CPU repro. Press P or **GPU pausieren** to release device
resources and the lock. The CPU keeps drawing the last frame and controls.
Undo and redo remain available. If resumption returns `GPU_BUSY`, keep the
still image and retry after the current owner exits.

## Terrain at the four-chunk junction

The [terrain reference](../reference/terrain.md) fixes the overview, rock
and bank cameras. Run the isolated live proof or apply the command to a copy.

```sh
mkdir -p runs/terrain
cp examples/terrain/hill_and_lake.json runs/terrain/scene.json
python3 -B scripts/verify_terrain.py --out runs/terrain-proof
```

```sh
build/release/bin/worldctl apply runs/terrain/scene.json examples/terrain/raise_island.json --if-revision 8
```

The new island spans all four chunks. The two programs select the landscape cameras for initially
nonflat or flooded geometry. An explicit `--views` file fixes the poses for
the whole session. Only the calibration file requests `"metric_grid": true`.

The Slang material samples XY, YZ and ZX in world meters and weights each
projection by the normalized fourth power of the corresponding normal
component. Steep faces reach the rock material at about 40°. Filtering
attenuates fine grain with distance. Centroid interpolation keeps the
connected wet bank inside the brush at MSAA edges. It darkens the material
and lowers roughness.

The terrain uses the outdoor lighting path at 25° solar elevation. Its
2048 × 2048 PCF map covers the landscape. The shared FP16 composite applies
GTAO to indirect light, blends the finite outer apron into the atmospheric
horizon, then applies AgX.
Toggle `--no-triplanar`, `--no-wetness`, `--no-water` and `--no-reflections`
independently to compare the same poses. The XY-only control keeps the rock
material so the projection can be tested independently of its color.

## Lake transmission and reflection

[WIND-9](../../examples/water) uses the connected surface mesh and shore
coordinate from `world_core`. Opaque terrain, placements, moving bodies and
grass draw first. Two linear FP16 snapshots keep direct illumination separate
from sky light. A third snapshot stores the nearest opaque D32 sample.
The multisample resolve covers the projected lake bounds and a 16 px
filter margin. An intersecting near plane or a full probe expands this to
the whole image. The lake pass reloads the original color and depth attachments
and depth-tests the lake against every covered sample. Final depth and object
ID resolve sample zero together. The surface keeps ID 2 even when its bed
is visible. Hardware without both MIN and SAMPLE_ZERO depth resolve uses
the single-sample copy path. `--single-sample` exercises that path in captures.

The fragment shader reconstructs the bed point from the projection and
linear depth in meters. Every displaced bilinear tap must be in bounds,
non-clear and at least 2 mm below the plane even at its upper pixel edge.
A failed footprint uses the unshifted texel. This screen-space approximation
can only reveal geometry in the opaque view. The ray length attenuates
RGB by `exp(-sigma * meters)` with `sigma = (0.93, 0.442, 0.316)` in 1/m.
The sun also traverses the incoming refracted path. Two moving families of
caustic lines modulate the shadowed direct term. A thin contact highlight
fades by 65 mm of depth. The geometric shore and the local depth both limit
the optical effect near contact.

The verifier also estimates extinction from paired linear captures.
In full shadow it compares local bed contrast over three adjacent
pixels at similar depth. Taking a second difference suppresses slowly
varying reflection and scattering. The median inferred RGB coefficients
must agree within 0.035 per meter using the steep view's straight ray
as an approximation to the short refracted path.

The lake samples the same eight-second `nature::WindField` schedule as grass
on a 17 × 17 lattice at 4 m spacing. Simulation time drives the fine slopes
and sun glints. Schlick reflection uses F0 = 0.02037. A half-resolution
overscanned mirror covers above-water solids at a single lake level.
Atmospheric radiance from the Hillaire tables fills missing projected
coverage and the edges. The first authored pond retains its mirror even
when another level is present. Other levels sample the sky.
The reflection bypasses screen-space ground occlusion. GTAO still applies
to transmitted indirect illumination. AgX runs once on the final result.

Use `--no-refraction`, `--no-absorption`, `--no-caustics`, `--no-meniscus`,
`--no-reflections`, `--no-specular`, `--no-wind` or `--no-water` for matched
controls. The optional `--water-probe` adds three planes when a lake is
present. Editor scripts must also request `"planes": true`. Those frames
include `wetness.png` for the exposed bank.

| Plane | Interpretation |
| --- | --- |
| `opaque-id.u32.bin` | Opaque sample-zero ID before water |
| `opaque-depth.f32.bin` | Nearest forward depth in meters, zero for clear |
| `water-optics.u32.bin` | Zero outside water. Low byte 2, Fresnel × 255 in bits 8–15, signed lower-tap X and Y offsets biased by 15 in bits 16–20 and 21–25. Bit 26 marks a rejected footprint, 27 a bilinear sample, 28 a lit caustic and 31 majority planar coverage. |

Use a fresh directory for each command. The first is a short pilot. The
second records native editor frames, compares optical controls and times
three 1,800-frame runs per grass setting after 300 warmup frames.
`--benchmark --return-trip` also runs the 600-tick meadow route without
grass so every sampled XY position must match the grass run. Separate
validation runs exercise synchronization. `water_p95_ms` is the nearest-rank
P95 of reflection plus the extra store, snapshot resolves, barriers and
surface draw per frame. As in WIND-6 the ordinary full-frame attachment
resolve belongs to the scene, wet or dry. `scene_intervals_ms` splits both
passes into four raw timestamp series. The verifier checks each sum against
`passes_ms` and also reports `lake_plus_frame_resolve_p95_ms` for comparison.

```sh
python3 -B scripts/verify_water.py --preflight --out runs/lake-pilot
python3 -B scripts/verify_water.py --out runs/lake-proof
python3 -B scripts/verify_water.py --compare --out runs/lake-pairs
python3 -B scripts/verify_water.py --all --reference runs/cycles --out runs/lake-full
```

`--compare` adds same-pose 1080p comparisons. `comparison/base` uses the
original `c98f8fe` defaults on both sides. `comparison/matched` holds sinking
mass and density fixed using `decbdfc`, whose renderer tree must match
`c98f8fe`. `comparison/calm` repeats the original comparison in still air.
Keep both commits accessible locally. The scripts build archived source
against independent copies of the verified dependencies.

`--all` runs the full builds, CTest, sanitizer, tool, CPU and graphics gates
in sequence, including `--compare`. It requires the pinned outdoor assets.
Omit `--reference` to generate a fresh CPU Cycles reference. The three
legacy presentation gates run in the isolated headless compositor.
The editor suites use native offscreen scripts. Keep the desktop observers
available to the launchers. The water results are under `water/` in a full
run and at the output root otherwise. `film/window.mp4` is the direct
recording, and `window.mp4` is a smaller 1080p copy checked against the
original editor captures and simulation ticks. `gust-film/window.mp4` and
`calm-film/window.mp4` use the same fixed view for five seconds each.
Use `python3 -B scripts/check_water_evidence.py runs/lake-pairs --compare --desktop --bin build/release/bin`
to recheck the timing series, optical planes, frame pairs and binary hashes
without a graphics device.

## Compute grass

Use the [meadow scene](../../examples/grass) for WIND-6. Both programs
accept `--grass` (compute and indirect draw) or `--direct-grass` (CPU
frustum selection and direct instancing). The reference uses the same
root upload and graphics pipeline. `--no-wind`, `--no-transmission` and
`--no-tracks` isolate the three effects. The last switch keeps the Jolt
contacts and omits the pressure input to the meadow. `--no-crossings`
hides authoring markers in the film. The benchmark keeps the markers.

```sh
python3 -B scripts/verify_grass.py --out runs/grass-pilot --preflight
python3 -B scripts/verify_grass.py --out runs/grass-proof --bench
python3 -B scripts/check_grass_evidence.py runs/grass-proof --bin build/release/bin --desktop
```

Each invocation needs a fresh directory. The default runs the live tests,
including the film, without timing the three gameplay pairs. It uses
`wind_editor --headless --script`, native IPC and offscreen `rendercheck`.
On a desktop the parent observer writes `desktop.json`. Build the full
Release preset with testing enabled for the separate heap probe.
The third command reads the proof without graphics access. For a frozen
snapshot use its `evidence` and `bin` directories. Omit `--desktop` on a
host without an active X11 and KWin desktop. The pilot recompiles and
reflects all five grass entry points and checks for the exact SPIR-V bytes
in the editor, capture tool and allocation probe.

The pilot compares every direct and indirect attachment at the same tick.
It also turns the camera to empty sky, looks at distant roots and returns
to the original pose. Sparse IDs identify plants. The main and near lists
share these IDs, so adding leaves cannot inflate the count. The capture
stores the following little-endian arrays alongside the scene planes.

| File | Contents |
| --- | --- |
| `grass.std430.bin` | All [64-byte rows](../../engine/placement_core/README.md#grass-upload-and-cpu-visibility) in ascending root order |
| `grass-cpu.u32.bin`, `grass-draw.u32.bin` | CPU oracle and actual primary draw IDs before depth testing |
| `tillers-cpu.u32.bin`, `tillers-draw.u32.bin` | Corresponding subset for the extra shoots within 20 m |
| `grass-id.u32.bin` | Per-pixel root ID at MSAA sample zero, zero elsewhere. Count unique nonzero values for `sampled` |
| `grass-tips.f32.bin` | For each nonempty indirect primary draw, world tip XYZ and horizontal wind excursion in meters from the shared vertex function |
| `meadow-depth.f32.bin` | Editor only. Row-major contact depth in meters. The capture report records tick, origin, cell size and dimensions |

`wind/close` and `calm/close` isolate tip motion. `film/near` and
`near-calm/wide` give the same comparison at the benchmark camera.
`tracks/{control,first,second,reset}` holds the camera fixed in still air.
The ball has moved away from the center at ticks 240 and 500. The verifier
interpolates field depths back to roots and reconstructs visible heights
from D32 distances. It compares an adjacent undisturbed strip and two
matched `unmarked` captures. `diff/deeper/heatmap.png` shows the RGB change.
`film/window.mp4` contains 313 composited 1080p frames at 30 fps. The
offline checks decode the clip, match eight captures and track the ball
in both directions. A separate CPU replay compares the full 64-byte rows
at ticks 0, 240 and 500 with the editor captures, with a different packing
schedule. It also checks every anchor and normal using a terrain ray.
See `playback.log` and `cpu_replay` in `grass.json`.

`gameplay/0-A.json` and `0-B.json` validate a full 600-tick route with
synchronization validation enabled. Timed runs 1–3 alternate GTAO on and
off. Each process warms up for 300 frames, then measures three complete
600-tick runs. Raw positions and impulses cover both passes. Compute
classification and compaction precede shadow rendering. The grass P95
uses the sum of `grass_cull` and `grass_draw` for each frame. Upload,
shadow casters and attachment resolves are charged to the upload, shadow
and scene intervals respectively. The verifier also tests upload plus
all culling against the 0.6 ms budget and checks the sum of all nine
intervals against the direct GPU timestamp.

## Temporal stability

```sh
cmake --build --preset release --target shimmer_gate
python3 -B scripts/test_wind_eyes.py
```

The GPU target runs `scripts/wind_eyes.py examples/robot/scene.json --grass --validate --shimmer-gate`.
Compare `before` (`--no-taa`) and `after` at the same sun angle and MSAA setting.
Both use the snapped light grid. The original diagnostic without the gate
still uses independent views. For a continuous take use `rendercheck capture`
with `--sequence N` (2–600) and the standard three-view file. The first
two poses define a linear path with equal FOV. A playing world advances
one tick per frame. Each sample stores RGB, shadow visibility and IDs.
The report gives the starting world tick and each sample's motion tick.

The gate checks 16 positions at tick zero with the original 1 mm step and
reversal scale. Both total and grass red counts must fall by at least 75%.
On terrain pairs with at least 12 levels of vertical sun-visibility contrast,
red must fall by 50% and mean reversal by 30%. Masks come from the control
seed. This measures displayed RGB at shadow edges, including any overlapping
texture motion. The initial RGB8 values must agree within one level.
The final robot interior must retain 85% of the mean absolute RGB gradient.
A second fixed-camera take at ticks 379–394 compares newly uncovered
background four ticks after robot coverage. At most 2% of high-contrast
samples may resemble the old robot more than the current control.
Inspect the matched 4× crops and full frames too. A regression exits 3.

Continuous rendering uses a 16-step Halton (2,3) offset and the last
submitted camera basis. When the camera stops, 4× MSAA holds the sample
pattern fixed so static silhouettes retain consistent depth. History
reprojection and rejection stay active. Two RGBA16F histories alternate on the graphics
queue. Alpha stores positive forward depth exclusively. Each history has
a point-sampled R32_UINT class plane. Values 0 through 4 denote stable,
foliage, spray, liquid and moving surfaces. A separate class prevents
distant surfaces from aliasing droplets at or beyond 1,024 m. The 3×3 YCoCg clip, reconstruction
and display-only sharpening precede AgX. Independent shots, cuts, resize,
quality restart, revision changes and playback transitions start clean.
The benchmark's `taa_display_ms` is part of `passes_ms.composite`.
Apply [both post limits](fidelity-and-benchmarks.md) to `post_ms`, the
per-frame sum of GTAO and composite. Verify `post_p95_ms` from that series.

## Output

Each invocation emits one JSON object. See [exit codes](command-protocol.md).
`--out` must be a fresh directory. Without it, rendercheck writes to a new
directory under `runs/`. Files are staged beside the destination. The tool
reopens each PNG with LodePNG, decodes to RGB8, and checks every byte against
the readback-derived pixels. It closes and reopens the serialized report,
checks its full length and bytes, and then renames the entire private directory
into place. This provides atomic visibility for derived captures. They have
no power-loss durability guarantee. World saves and imported meshes retain
their separate file sync and atomic rename. All three views use one tick.
Input replay accepts `--inputs events.json --tick N`.

Each of `view-0`, `view-1` and `view-2` uses its reported width and height,
top row first. Without a quality flag, rendercheck preserves the 960 × 540
calibration preset. Explicit `--quality fast|native|4k` gives 1280 × 720,
1920 × 1080 or 3840 × 2160 respectively. The binary planes have no header or padding.

| File | Meaning |
| --- | --- |
| `rgb.png` | AgX Base followed by the sRGB display transfer, RGB8 |
| `hdr.rgba16f.bin` | Little-endian scene-linear Rec.709 RGB and coverage, four half floats per pixel before display mapping |
| `depth.f32.bin` | Little-endian Float32, linear camera-forward distance in meters, zero for background |
| `depth.png` | Logarithmic false color from 1 to 16 m for calibration. Linear scale from 0.4 to 1.6 times the camera target distance for terrain. |
| `id.u32.bin` | Little-endian UInt32, 0 background, 1 terrain, 2 water, 5 grass, 7 unit-07, stable placement IDs with bit 31 set on moving parts |
| `id.png` | False colors derived from IDs. Use the integer plane for picking. |
| `albedo.png`, `roughness.png` | sRGB base color and linear perceptual roughness |
| `normal.png` | World-space shading normal after mapping, encoded as 0.5 N + 0.5 |
| `contact.png` | Screen-space sun visibility, white for clear or disabled. `contact_pixels` counts non-white pixels |
| `gtao.png`, `shadow.png` | Bilaterally filtered screen-space visibility and sun visibility respectively, white means unoccluded |
| `lighting.png` | Surface irradiance diagnostic before base color and specular, scaled by 1/12 and encoded as sRGB |
| `wetness.png`, `triplanar_rock.png` | Landscape only. Per-fragment masks on visible soil. The report counts values ≥128 and ≥250 respectively. |

When supported, 4× MSAA averages linear radiance and resolves ID, depth and
terrain masks from sample zero together. Otherwise the pass uses one sample. Hardware D32 depth `d`
converts to `near * far / (far - d * (far - near))`. The hero camera is also
reported at the top level. `frame_ms` is host time through fence completion
for that view, including presentation in window mode. `gpu_ms` uses queue
timestamps from compute through graphics. Neither includes PNG encoding.
`hashes` fingerprints the running executable and encoded files. The proof
runner also computes SHA-256 independently.

## Outdoor controls

Use the [setup and capture commands](../../README.md#outdoor-pbr-calibration).
An explicit `--asset-root` selects a directory containing `source/` and
`pack/`, with the same build pins. Both clients accept `--no-gtao`,
`--no-shadows`, `--no-normal-maps`, `--no-specular`, `--no-sky`, `--no-agx`
and `--sun-deg N` for integer elevations 1 through 89. G toggles GTAO in
the editor. Three spheres travel along Y during playback. Motion checks
use their ID masks, changed RGB and physical displacement across three ticks.
Reports count visible pixels with GTAO, shadows, normal maps and HDR highlights.

With `--watch`, changes to the scan manifest, glTF or binary buffer trigger
source verification. The loaded package stays live during an invalid edit.
Use `--watch-shader engine/render_vk/shaders/composite.slang` to replace
`composeMain` live. The first frame loads the specified source, which can
differ from the embedded shader. Slang compiles a private candidate. SPIR-V validation
and reflection must both succeed and the interface signature must match
the active pipeline. Syntax and layout changes are rejected with diagnostics.
Use [directory mode](#interactive-editor) to reload other entries and includes.

For the extended bundle, `scripts/verify_pbr.py` measures movement of the
rock at tick 0 from x = −30 mm to x = −810 mm. It verifies the X11 client,
pre-overlay swapchain, PNG, stable controls, ID centroid and both world
revisions. Separate tests cover malformed assets, rejected shader edits,
live dimming and recovery, each effect switch and the visible sun position.
For the edit and recovery pairs, compare scene pixels outside the toolbar
and revision badge, including the first and last rows of the client. The
half-exposure test requires dimming on every scanline to catch a partial update.

`proof/card.json` measures both sides of the same 18% card. A 5 × 5 minimum
filter excludes antialiased edges from its ID mask. Check world normals, albedo
and sun visibility at 25°, 15° and 10° and after the rock move. At 25° compare
the two views with `reference/cycles.png` and `reference/cycles-rear.png`.
Disabling the sky must leave positive direct radiance on the front and zero
on the rear in the linear buffer. Bundle verification recomputes these checks.

The benchmark changes only ticks across fresh captures. Its 30 live reloads
measure rock placement edits. These tests make no 1080p gameplay claim.

## Verification

Run the [30-second visual preflight](anti-friction-rules.md#30-second-visual-preflight)
on the saved pilot before any long benchmark or review package.

Install NumPy, Pillow, python-xlib and FFmpeg with libx264 for the proof.
Real swapchain tests need gamescope with a headless backend, Xwayland and
bubblewrap with user and network namespace support.
Auditing a KDE Wayland desktop requires PySide6 and the Plasma task manager
QML module. Other Wayland desktops fail closed if the observer is unavailable.
The native binary itself needs no display. Use distinct output directories.
Supply three integer-millimeter eye and target pairs in a regular JSON file
of at most 64 KiB, with integer vertical fields of view from 5° to 140°.
A vertical look direction would be collinear with the camera's Z-up reference.
The loader rejects such poses, duplicate fields, overflow and embedded NULs
before device initialization.

```sh
cmake --build --preset release --target gpu-check
cmake --build --preset release --target terrain-check
python3 -B scripts/verify_terrain.py --out runs/terrain-proof --clip --bench
python3 -B scripts/bench_capture.py --out runs/benchmark --clip
python3 -B scripts/bench_rebuild.py --strace "$(command -v strace)" --out runs/rebuild.json
```

The terrain proof checks every row outside the two editor overlays and the
full acquired image against a fresh capture. Both E2E timers start before launching
`worldctl apply`. The first ends at the changed client pixels and the second
after editor shutdown, fresh process exit and independent decoding of the new
overview. Raw float depth and camera rays must recover the water level.
The proof checks the dry hollow at every nonzero wetness value. It disables
the four landscape effects and six outdoor effects one at a time, checking
the changed pixels and the attachments that must remain identical.
Additional top and axis views cover the junction. Three nearly face-on views
of an approximately 80° cone compare directional albedo changes with the
XY-only control. The optional benchmark measures 30 different atomic shore
edits in a single window and 30 fresh three-view processes, separately from
validation. The overview keeps the moving rotor in frame.

The benchmark includes the GPU check. It requires a real
`VK_EXT_memory_budget` measurement. The driver reports local heap usage and
budget. For each local heap the guard uses the larger of measured usage and
tracked VMA/direct block bytes, including an allowance for presentation
images. Mesh buffers share VMA blocks. The fixed render attachments have
dedicated allocations. The guard checks each block and every frame, caps
all local heaps together at 4 GiB, keeps 1 GiB on the primary heap and stops
on the first failure with exit 4.
Without the extension, ordinary rendering estimates 75% of each local heap
and uses tracked allocations. This fallback cannot measure other processes'
consumption and is ineligible for benchmark evidence.

- Validation runs enable the Khronos layer and `validate_sync=true`. The
  separate `--test-sync-hazard` records overlapping fills with an omitted
  barrier. The layer must report a write-after-write hazard. The invalid
  command buffer is never submitted. A missing layer fails closed.
- The script holds the lock with the nested SDL editor during the second-process
  test. It checks allocation rejection with `--max-vram-mb 1`, stale output
  rejection, stopped and occluded rotor failures, and the pixel response to
  `--no-shadows`. `--verify-motion` compares the moving ID and color planes
  three ticks apart. A reported tip displacement alone cannot pass.
- The feedback timer starts before modifying the marker in a copy of the
  canonical scene. It first stops at changed X11 client pixels. A second
  reading from the same start includes editor capture and shutdown, a fresh
  serial rendercheck launch, and independent PNG decode. The checker compares
  X11 pixels outside the UI, the complete pre-overlay swapchain, depth, IDs,
  marker centroids, stable objects and the revision returned by worldctl.
- The input check sends Space, Ctrl+Z and Ctrl+Shift+Z directly to the
  launched client's X11 queue. It observes the button, revision and stopped
  or resumed rotor, then matches the final state against the same three
  operations in worldctl. A separate corner pose must cull all but one
  terrain chunk and leave only terrain and sky IDs.
- Thirty further marker changes measure warm file reload in a single window.
  The script records all displayed positions and heap samples, checking drift
  over six consecutive five-sample medians. These calibration edits do not
  measure the later shore, path and vegetation editing workload.
- One untimed warmup precedes 30 new processes at distinct simulation ticks
  with validation disabled. Time runs from process launch through exit,
  including three views, debug images, readback, LodePNG decode and JSON.
  Independent file audits follow each measurement. P95 is the 29th sorted
  sample. The rebuild series uses a separate temporary directory, 30 real
  changes to a private smoothing expression and a relinked, executed CPU test
  after each edit. The elapsed rebuild includes Ninja. The test runs outside
  the timer. Optional strace audits CPU access to graphics devices and libraries.

### Local overwash (WIND-16)

After a release build, use fresh directories. Each command runs offscreen
under the GPU lock. The proof and three-view run enable synchronization
validation. Stop on failure, including a busy device or a budget rejection.

```sh
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
"$tool" overwash --headless proof runs/surge
python3 -B scripts/check_overwash.py runs/surge
"$tool" overwash --headless views runs/surge-views
"$tool" overwash --headless movie runs/surge-film
"$tool" overwash --headless benchmark runs/surge-time
python3 -B scripts/check_overwash.py runs/surge runs/surge-time
```

`Frame::overwash` borrows a completed 60 Hz state for one draw. Its tick and
revision must match. A null pointer keeps the planar lake. The local mode
uses sky reflection and replaces the lake draw. The grid spans all cell
centres. Its RGBA16F channels are local bed, resolved depth, last contact
level relative to the same datum and remaining film strength. The solver
keeps sub-3 mm films in the volume. Reinitialize on edits. Stone-only chunks
use material and object ID 6. Placed rocks and terrain share the height test.

The 80 × 80 closed fixture uses 12 cm cells, no wind or foam and a one-second
half-life. It enables `WaterGrid::damp_wave_fronts` for the incoming bore.
This adds a conservative flux of half the local gravity-wave speed times
the reconstructed head jump and face width, only between connected wet
columns. The correction vanishes at rest and at dry sills. Other grids
keep their original flux by default. Under water, only the free surface
gets the glossy air/water lobe. The film on exposed stone retains it.

Single-sample 1080p probes compare projected CPU triangle interiors
to D32, follow the same shoulder pixels through ticks 0, 70, 210 and 390 and
test a shifted obstacle at tick 36. The dry and lowered-contact controls
keep identical geometry. A separate 960 × 540 triple uses 4× MSAA where
available. The movie writes 480 raw RGBA8 frames at 1920 × 1080 and 60 Hz.
The benchmark warms up for 300 frames, then runs three 600-tick waves with
two flights and no capture. Each timing row gives wall, GPU, field upload,
opaque snapshot, surface, CPU preparation, simulation and opaque shading in
ms. Sum upload, snapshot and surface per frame before computing P95.
Material evaluation runs inside opaque shading. The fixed sky LUT is warm.
For acceptance, supply all three independent timing folders to
`check_overwash.py` after the proof folder. It prints each measurement
and exits 3 if any supplied run exceeds a checked budget, including 1 ms
for water and 1.8 ms for opaque shading. A proof alone checks no timing.

### Particle overwash (WIND-24)

Use Bash and a fresh directory per run. The GPU lock, budget guard and separate
validation run apply to all tiers. The reference is the unchanged WIND-16
scene, lighting, camera and initial water volume. The primary dynamic
benchmark uses native TAA (one raster sample, no upscaling). Omit
`--water-aa taa` for the separate 4× MSAA comparison. The proof always
uses one unjittered sample to intersect depth rays through pixel centres.

```sh
set -e
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
build/release/bin/water_allocations --headless
"$tool" overwash --headless proof runs/grid
python3 -B scripts/check_overwash.py runs/grid
for tier in 64k 128k 250k; do
  "$tool" overwash --headless views runs/views-$tier --water-particles "$tier" --water-aa taa
  python3 scripts/preflight_visual.py runs/views-$tier/views --require-id 6 --min-pixels 500
  "$tool" overwash --headless proof runs/$tier --water-particles "$tier"
done
for n in 1 2 3; do
  for tier in 64k 128k 250k; do
    "$tool" overwash --headless benchmark runs/bench-$tier-$n --water-particles "$tier" --water-aa taa
  done
done
for tier in 64k 128k 250k; do
  python3 -B scripts/check_sph.py runs/$tier runs/grid runs/bench-$tier-{1,2,3}
done
"$tool" overwash --headless movie runs/film --water-particles 250k --water-aa taa
```

Set `Frame::water_tier` and supply the immutable tick-zero `overwash` seed
of a closed square patch (10–13 cm input cells, up to 100 per side, at most
256 scan blocks, total volume below 200 m³). Submit consecutive motion
ticks at 60 Hz. A repeated tick draws the same state. Return to tick 0 or
1 for replay. A new world hash, revision, patch or tier needs a fresh start.
The patch is fixed in world space near the camera. No moving window,
gameplay feedback, dynamic obstacle coupling or 3D fluid is provided.

The renderer rasterizes the highest terrain and rock triangles at 3×
linear resolution. The 238² fixture samples the same triangle diagonal
at 4 cm intervals. The signed distance uses a six-cell band around the
solid contour at `water_sill_m` (0.34 m relative to datum by default).
The lower shelf is mobile bed. Use geometry resolved by this map and keep
initial columns outside solid walls. Each substep projects inward contact
onto the tangent. The solver uses two steps for 64k and 128k, three for
250k, fixed column volume, poly6 density, spiky pressure gradient,
a normalized positive viscosity kernel, drag and a local Courant speed cap.
Atomic scatter can reorder equal keys. Compare physical tolerances across
runs. The CPU remains authoritative for gameplay and the clock.

Following [Solenthaler et al.](https://cgl.ethz.ch/Downloads/Publications/Papers/2011/Sol11b/Sol11b.pdf),
the display smooths particle density. It filters free-surface elevations
with support weights and normalizes near banks. Signed clearance extends
the surface behind dry triangles for the depth test. The RGBA32F field
carries bed, clearance and the two WIND-16 film channels. Eight additional
RGBA planes hold exposure at 32 world-aligned elevations spaced 1 cm apart
around each bed sample. These records decay with a one-second half-life.
The rock shader samples history at the fragment's height with a cubic
B-spline footprint. Current immersion uses the water triangle itself.
The 250k check also looks for abrupt film changes on exposed land along
the back wall, shoulder and round bank, plus persistent patches at tick 600.
The hydraulic probe reports nonnegative depths. This display integral can differ from
the sum of particle volumes. `flow.f32` carries velocity XY in m/s, peak
hydrostatic pressure in Pa and kernel depth in m. The device buffer is a
producer for future emitters. No particles leave the patch.

`water_audit` enables timing diagnostics. Only explicit captures copy the
particle planes and fields to the host. The five float2 planes at impact
are position from the first vertex, velocity, ID/depth, bed/peak Courant
number and contact count/peak tangential speed. The six stage timestamps
sum all substeps by hash, scan and sort, density, forces and integration,
contact, and reconstruction including field copy. The former upload column
now holds this complete compute interval. The heap probe wraps calls from
the executable and linked static archives. Driver internals are excluded.

## Wading and current (WIND-17)

Run the offscreen captures in separate, new directories. Allow about 5 GiB
for raw images. The first capture uses sync validation. The film pair uses
a continuous 60 Hz clock, 120 ticks of pan, 240 stationary and 120 of pan.
The extra robot film follows the measured sequence.

```sh
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
$tool wading --headless proof runs/ford
$tool wading --headless movie runs/ford-film
$tool wading --headless --no-taa runs/ford-control
python3 scripts/check_wading.py runs/ford runs/ford-film runs/ford-control
build/release/bin/bridge_physics impulse
build/release/bin/water_allocations --headless --validate
for n in 1 2 3; do
  build/release/bin/water_allocations --headless --coupled > "runs/coupled-$n.txt"
done
```

The two scripted impulses land 0.8 m and 18 ticks apart in a windless
pond. The boot views use the animated robot and the ball enters under
gravity. Compare the same tick with spray disabled, the contact field
removed, and the mirror disabled. The checker uses the projected stem
edge and an undisturbed rock, reprojects four opaque depth taps against
the local field, and extrapolates zero-drag spray from an earlier tick.
Droplets have ID 8. The water ID stays 2 after readback. The internal
reactive bit excludes displaced water from TAA history. The sharpness
ratio measures adjacent RGB differences on shared, reactive water
pixels that change by at least three code values in the reference.
The film pair uses gameplay 4× MSAA. The checker also limits changes along
the stationary upper silhouette over a full 16-frame cycle. Single-sample
stills isolate each refraction tap. Use the no-spray and flat controls at
the same tick to check both outer semicircles in the oblique and overhead
RGB images. The fixture checks the reflected orange band against the
sphere silhouette at both impact ticks. For the reverse mirror and
submerged rays see [Underwater optics](#underwater-optics).

In ordinary Play the first pond runs a 144 × 144 wave grid clipped to
authored water triangles. Jolt reads its horizontal velocity and sends
drag impulses back to wet faces. The local velocity increment is limited
to 0.25 m/s per contact sample. The channel test maintains an imposed
current. Other levels retain planar buoyancy. Use `--no-contact-waves`
to isolate WIND-9 optical controls while keeping physics active.
`--no-wind` alone leaves contact waves intact.

A local particle patch can consume the same swept contacts. Request up
to eight flow samples per frame. Use the retired tick and revision to
discard stale probes. The 250k validation run compares depth along the
same path with and without particle impulses. The 1080p TAA benchmark
uses 300 warmup and 1,800 measured frames. After two header lines the
columns in milliseconds are wall time, direct GPU, water including
compute, simulation, preparation, post, opaque and the three post subintervals (GTAO,
composition, TAA with display transform). Check each run against
the [pass budgets](fidelity-and-benchmarks.md).

## Rapids and cascades (WIND-18)

Use a fresh directory per launch. The proof uses the real Vulkan queue with
synchronization validation. All of these commands are offscreen.

```sh
set -e
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
# Cook the pinned CC0 inputs locally before the first run.
python3 scripts/setup_pbr.py --group all
python3 -B scripts/test_rapids.py
out=runs/rapids
python3 scripts/wind_doctor.py
$tool rapids --headless views "$out/views"
python3 scripts/preflight_visual.py "$out/views/main" --require-id 6 --min-pixels 500
for mode in proof movie --no-taa demo; do
  $tool rapids --headless "$mode" "$out/$mode"
done
for n in 1 2 3; do
  build/release/bin/rendercheck_allocations rapids --headless benchmark "$out/perf-$n"
done
python3 scripts/check_rapids.py "$out" --out "$out" --timings "$out"/perf-{1,2,3}
```

Rapids requires the six WIND-26 rock scans, Ganges river pebbles and
mossy rock in the local asset cache. The river instance list, including
LOD, centre, scale and yaw, is part of the immutable scene revision.
Use a new revision and restart at tick zero after moving a proxy. The
seed uses the convex proxy and the solver uses the contour of the same
transformed triangles. The offscreen edit records readback and decoded
PNG latency separately. It does not measure a window presentation.

Use `pilot` for the three 1080p views without running the full proof.
Use `preview` for the 1920 × 1080 version of the demo. Both demo sizes
write the final 240 ID frames to `mask.u8`. The 720p checker tracks
spray (10) leaving rock (6) that stays clear for five frames. It rejects
a residual above 20 RGB levels on both first frames relative to the
last two stable dark frames. It also checks for 16 consecutive frames
alternating by at least 50 luma levels at a held camera. These are
specific artifact detectors, not a substitute for inspecting the film.

The movie and control contain 480 RGBA8 frames, 1280 × 720 at 60 Hz after
60 warmup ticks. The camera pans for two seconds, holds for four and
returns for two. The sharpness ratio uses adjacent RGB differences on
shared moving reactive water pixels during the entire hold. The shimmer
map includes real motion. Run the independent static silhouette and
Meadow shimmer checks in addition. The demo changes sediment in the
first shot and cuts to the impact pool at four seconds. The checker scans
the entire hold and the second demo shot (when supplied) for single-frame
black reversals in raw RGB. Three or more drops at the same pixel below
12 luma levels between neighbours of at least 150 levels fail the check.
The same scan rejects 20 or more direction changes of at least 50 luma
levels on both sides at any one pixel. Use `demo-sync` to capture the
same cut and spray sequence with synchronization validation enabled.
For benchmark runs, `post_breakdown_ms` holds the GTAO, composition and
TAA/display intervals. Their per-frame sum must equal the charged post
interval in `timings_ms`.

At a held camera with one sample per pixel, subpixel jitter can swap
water and solid IDs. Accumulate that coverage in bounded radiance using
the four axial neighbours and the previous water tag. Moving solid
objects still reject history. Attached sheet strips reserve one segment
for a 1.5-cell overlap with the upstream surface. Detached strips retain
their full flight interval.

Use `Frame::rapids` on a particle patch. Set `foam`, `falls` and
`sediment` (0 to 1) independently. Default values retain the closed
flume. Changing the allocated layers, pump speed or ballistic mode
requires a new seed at tick zero. With foam enabled, sediment can change
every tick without restarting the solver. The example uses a driven
recirculating channel. With both west and east open, eastward discharge
returns through the west face, with a prescribed inlet velocity in m/s.
The pump supplies energy and the banks deflect the stream. A quadratic
ten-cell damping strip relaxes velocity toward that current. The
reconstructed head uses the seeded rest depth and a transverse divergence
memory term. This adapts the absorbing layer to fixed-volume columns.
It does not remove mass or implement a general open-world source network.

* The R16F image has two alternating slices. The 60 Hz backward trace
  rejects dry crossings and applies a 42-tick half-life. The isolated
  tracer prescribes a 1 m/s velocity for transport and turns off new
  sources. The rock and free channel pair instead use reconstructed SPH
  velocity, pressure, slope and solid proximity. The three displacement
  charts reset five ticks apart. Each chart changes its sample origin
  at zero cosine weight. The local flow Jacobian and screen footprint
  limit fine foam and normal detail where the map folds or recedes.
  This does not reset the R16F tracer. During the 720p hold the checker
  subtracts each pixel's mean in the left channel and tests normalized
  temporal covariance at lags 10, 15, 20, 30 and 60 against 0.25.
* When a moving column crosses a bed drop steeper than 1.5 and the lower
  head is below the lip, its ID moves to a reserved sort bin outside the
  neighbour stencils. It retains horizontal momentum. Flight uses gravity
  at 9.81 m/s² until the column reaches the previous reconstructed head or
  bed. The same ID then rejoins the solver. Impact seeds foam and a
  short-lived optical spray parcel. There is no 3D SPH solve. The draw
  groups airborne IDs by their launch cell. Adjacent occupied cells
  share the endpoints of 32-segment strips reconstructed from mean
  launch velocities, heads and occupied flight times. This smooths
  the display only. Separate streams can overlap or diverge. Sub-cell
  trickles still transfer their mass. A half-cell offset between the
  sample and the face is included in the impact error allowance.
  The two indirect draws use the scene depth test, with IDs 9 and 10
  for bands and mist. Mist accumulates in a separate premultiplied layer
  and leaves the underlying D32 depth, normals and indirect light intact. The central
  3 m step test excludes the banks. The wall
  control must obscure both IDs in a shot that otherwise shows both.
* Sediment scales additional extinction by ln(2) per metre and changes
  in-scattering and caustic contrast. The local fraction depends on
  agitation independently of foam. Suspended grains advect in their
  own field and settle gradually. Uniform concentration is available
  for controlled depth tests. In these diagnostic views the water
  albedo channels show visible foam, local source and sediment. The
  roughness byte shows the caustic contrast multiplier. The slab check
  uses opaque and surface depth, with an 8-bit readback tolerance.
* The benchmark measures 1,800 frames after 300 warmup frames at native
  1080p with TAA. Columns are wall time, direct GPU, water including all
  compute and the opaque snapshot, post, CPU preparation, field compute,
  opaque and shadows in ms. Heap counts cover the executable and static
  archives. CPU gameplay simulation is measured separately in Meadow.
  The extra readback after timing must show active bands and foam.

## Diffuse global illumination (WIND-27)

GI defaults to on. Use **Licht → Indirektes Licht** in the editor or pass
`--no-gi` to the editor or capture command. Toggle GTAO independently. The
WIND-2 material controls run with GI off (base, edit, six effect switches
and four sun angles, three views each). `gi_pixels` counts nonzero RGB samples
of the reconstructed incident light, before multiplying by surface color.

After setup of all PBR groups, run the following in a fresh output directory.
Use the validation path from the Vulkan setup. The wrappers observe host
clients and remove the test process's display connections.

```bash
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
capture_gi() {
  local name="$1"
  shift
  python3 scripts/headless_window.py --native --report "runs/$name.desktop.json" -- \
    build/release/bin/rendercheck "$@"
}
for mode in off on; do
  options=()
  if [ "$mode" = off ]; then options+=(--no-gi); fi
  capture_gi "$mode" capture examples/gi/scene.json --views examples/gi/views.json \
    --tick 0 --validate --out "runs/$mode" "${options[@]}"
done
capture_gi pair rapids --headless gi-pair runs/pair
capture_gi wall gi-wall --headless runs/wall
capture_gi film rapids --headless daylight runs/film
python3 scripts/render_reference.py --gi --samples 128 --out runs/ledge-ref
python3 scripts/render_reference.py --rapids runs/pair/main --samples 128 --out runs/river-ref
python3 scripts/check_gi.py --off runs/off --on runs/on --pair runs/pair --wall runs/wall \
  --ledge-ref runs/ledge-ref --river-ref runs/river-ref --out runs/gi.json
```

The two 960×540 pairs are diagnostic stills without temporal jitter. Rapids
freezes tick 150 and reuses the same solver for both captures. Cycles uses
the captured transforms, LODs, triangles and water columns. It reconstructs
a dielectric surface with a foam mixture. It omits billboards and the engine's
wet-film darkening. Compare shadows on the rocks only. The oracle checks
camera, sun, unchanged planes and the reference input hashes. It measures
mean absolute error in AgX display RGB8 on **all** rock pixels with shadow
visibility below 15/255. Require at least 10% reduction per scene and a mean
red-minus-blue shift towards Cycles. On the fixed 960×540 arch view the
180×106 loupe crop may have at most five more isolated bright pixels than
Cycles (mean RGB more than 15 above the 3×3 median). The windowed lighting
spectrum of the underside at (320,220), size 160×40, must stay within 1.5×
the GI-off peak between 0.07 and 0.10 cycles per pixel. This catches
regular patterns without treating the natural gradient as a repeating tile.

The separate partition test compares
linear half-float RGB on the entire receiver under a red/green panel swap.
Both the wide camera and a view facing away from the panel must respond
when open and show exactly zero change when closed.

The trace reads this frame's linear HDR before composition. Screen hits
use reconstructed positions and geometric normals. A static world grid of
128×128×64 cells holds first-surface normals and approximate reflectance.
The compute pass evaluates those surfaces under the current solar shadow map
and sky. Cell sizes are 5 cm for the scan, 12.5 cm for Rapids, 50 cm for
terrain. The finite volume is centered on the scene origin. Moving surfaces
contribute on screen only. Outside the grid the environment estimate remains.
The directional estimate replaces the uniform ground term. Sky visibility
and GTAO overlap, so the smaller visibility controls ambient light once.
Neither multiplies a surface hit. A depth/normal bilateral resolve writes
incident RGB and upper-hemisphere visibility, with negative alpha for
unavailable samples. A future tracing backend can provide this same image.
At 1080p and above, the pass traces eight directions per 6×6 block and
reconstructs from 3×3 samples before temporal integration. Smaller views
use 32 directions per 3×3 block with a 5×5 filter. At both densities,
unresolved silhouettes can fall back to nearby samples of the same ID
and depth when the mixed normal rejects all taps. The existing linear TAA
path rejects disocclusions and resets on GI toggles.
`daylight` records 480 frames of RGBA8 at 1920×1080 after 60 warmup frames,
with a continuous camera sweep and 31–59° sun elevation.


## Directional shadows (WIND-28)

**Licht → Weiche Kaskaden** toggles the three-map PCSS path. **Licht →
Kontaktschatten** independently controls near-field occlusion. A mode change
invalidates TAA history. Capture reports include `shadow_cascades`, `pcss`
and `contact_shadows`. For matched comparisons use the same scene, tick,
camera, resolution and solar elevation.

* `--no-csm --no-contact-shadows` selects the original single-map 16-tap PCF.
* `--no-pcss` keeps the cascades and fixes the filter radius at 2.1 texels.
* `--no-contact-shadows` isolates the map contribution. `--no-shadows`
  disables both. `--no-gi` independently disables indirect illumination.

Three 2048² D32 tiles share a horizontal atlas. By default the far projection retains
the world footprint. The inner radii are capped at 4.5 and 15 m, or 48%
and 80% of the far radius on small scenes. Each projection snaps in its
own light-space texels. Receivers blend visibility from 70% to 90% of
each inner radius, using distance from the main eye even in reflections.
For static, dry terrain viewed from above, all receivers may be beyond
the first split and inside a 3.3 m sphere around the eye's ground point.
The fit requires all four padded frustum corners to fit over the full
mesh height range. As clearance grows beyond 4.5 m, the unused near tile
fades in a 3.5 m projection at the ground point. Only once the original
middle tile contributes nothing can it be reused for a 5 m projection.
The second distance blend still runs from 10.5 to 13.5 m. Off-screen
probes retain the world tile. Both fades reverse as the frustum expands.

The blocker search compares 13 raw depths to the receiver plane. Mean
light-space separation drives a 24-tap comparison disk with a world-anchored
blue-noise rotation and a small TAA phase. Grass and indirect probes use
cheaper blended comparison samples.

The contact pass traces eight camera-space steps toward the sun over
22–85 mm. The depth slab is 6–23 mm, with a receiver-plane rejection and
a distance fade from 8 to 12 m. This screen-space estimate cannot see
hidden or off-screen casters. It modulates direct radiance after GI tracing,
before temporal reconstruction. Water, spray and sky are excluded.
The `gi-pair` capture also saves `receiver/view-0` at the same frozen tick
with only the transparent spray draw disabled. The contact plane must be
byte-identical. The checker uses the underlying post-water IDs and depth
for every hit, including solid surfaces visible through spray. It rejects
any hit on sky or water even if it leaves the displayed RGB unchanged.

```sh
python3 scripts/verify_shadows.py --out runs/shadows
python3 scripts/check_shadows.py runs/shadows
build/release/bin/rendercheck capture runs/shadows/scene.json \
  --views examples/shadows/orbit.json --character robot --quality native \
  --sun-deg 30 --orbit-sun-to 59 --sequence 480 --tick 0 --validate --out runs/orbit
```

The first command requires a fresh directory, cooked nature assets and a
release build. It observes host windows, captures offscreen planes and runs
the editor and river fixtures headlessly. The second command rechecks the
saved outputs offline. The orbit interpolates the first two poses and solar
elevation. Play the 480 frames at 60 FPS.

The flat receiver fixture measures median maximum gradient and half the
pixel count between 10% and 90% visibility across two flanks on 21 rows.
Near gradient must exceed 1.5 times far gradient and far width must exceed
twice near width. Fixed PCF must fail that distinction. At the two overlap
centres (3.6 and 12 m), bound the range of half-strip means below two
8-bit levels, gradient within four levels per pixel and width within three
pixels. A 17-frame TAA sequence samples the centre at 12 m. A second
181-frame sequence moves from 10.2 to 14.7 m across the entire blend.
Reproject two ground strips with the TAA jitter, checking IDs and contrast
throughout. Adjacent frames must differ by less than three levels on
average and 32 at peak, with over 20 cm lateral travel beyond 13.5 m.
Require less than six levels of mean left-right difference on the raised
shadow and zero pixels below 245 in the 24 ground rows directly above
the grounded sphere. A separate 121-frame 36° sweep keeps the robot,
rock and meadow visible through the same blend at normal field of view.
Track the shadow edge on grass beyond the rock. It must travel over 30
pixels with less than two pixels of movement per frame. A 131-frame
overhead rise from 5.2 to 7.8 m bounds the change in perspective-normalized
shadow area to less than 1% per frame as the projections change.
Contact pairs require matching geometry, GTAO and shadow maps,
changes directly below both planted soles and three stone silhouettes, and
an independently reprojected depth hit for every attenuated pixel. These
checks cover the sampled views. Inspect the moving sequence for other halos.

## Atmosphere and optics (WIND-29)

Native captures and the editor default to fog, cloud modulation, bloom
and automatic metering. The Licht menu exposes Volumennebel,
Wolkenschatten, Bloom and Auto-Belichtung. The matching switches are
`--no-fog`, `--no-clouds`, `--no-bloom` and `--no-auto-exposure`.
Disabling fog also bypasses the droplet sun term and cloud modulation.
Use all four switches for fixed lens and atmosphere controls.
`verify_pbr.py` also disables GI and checks the inactive counters against
the original WIND-2 reference. The contact isolation check in
`verify_shadows.py` keeps the volume, fixes exposure and disables bloom.

`--horizon` opts into two distant relief bands (ID 11) and a 4,096 m far
plane in capture and editor. These are rendered reference meshes with
two-dimensional ridged relief and distance-filtered rock shading.
They do not change simulation, terrain queries or streaming. Rapids
activates them for the atmosphere modes and benchmark. Existing
calibration cameras keep their original clipping distance.

The 160 × 90 × 48 RGBA16F volume stores cumulative radiance and
transmittance on logarithmic forward-depth boundaries. It integrates
Hillaire sunlight and sky, height falloff, Henyey–Greenstein scattering
and filtered cascade visibility. Four stratified samples per interval
resolve narrow gaps under overhangs inside 24 m. Extinction ramps up
between 3.9 and 6.8 m. Uncovered sky sees only the local 6.2 m layer
in front of its atmospheric sky integral. The cloud field is stationary
in world space and fades in at 8–24 m from the eye. Its projected
transmission modulates direct sunlight on solids,
grass, probes, the water surface and spray. The refracted bed already
contains this modulation. Sky and emissive light remain independent.
Composition samples the volume at the current pixel's depth before
adding uncovered sky. GI and contact lighting remain on surfaces.
`fog_froxels` is checked against a readback of the central column.

The mist draw depth-tests against sample zero of the resolved water and
scene. It accumulates premultiplied radiance and opacity in the HDR output
before composition. The lighting output temporarily carries the four bytes
of the last contributing parcel's forward depth. Neither buffer aliases
the ID plane. GI and contact shadows sample the original receiver IDs.
After both passes finish, composition uses a storage view of that plane.
Each invocation shades its own receiver, integrates air separately to
the surface and to the spray and publishes ID 10 for covered pixels.
On capture, bits 8–23 retain the underlying soil or rock masks. Bit 24
marks accumulated spray opacity in [0.0007, 0.05). The view reports
`thin_spray_contacts` where this interval overlaps non-white contact
visibility. TAA ignores the diagnostic bits and readback strips them
before publishing the visible ID. The receiver control requires identical
wetness, triplanar rock, lighting and contact planes with and without spray.
The ID plane transitions back to sampled access before TAA. This uses
one representative depth for overlapping translucent parcels. Capture
exports parcel metres for ID 10, including against clear sky. The D32
receiver remains intact for occlusion and TAA rejects spray history.

Optics resources stay resident across editor toggles to keep descriptors
valid and avoid allocations on a live frame. At 1080p the volume and
packed bloom levels reserve 5,529,600 and 1,572,480 bytes respectively,
plus 8 bytes of metering state and 424 bytes for diagnostics before
allocator alignment. Disabled effects skip their dispatches. The first
meter sample branches around the previous-state read on reset.

The linear TAA result feeds four normalized Dual-Kawase levels from
quarter resolution to 1/32. The first reduction uses Karis weighting
with a solar shoulder. Display blends 3.8% of the broad response into
the original HDR signal. A local support bound follows exposure and suppresses isolated
sharp peaks while retaining their contribution to bloom. Constant
fields below the shoulder are preserved. This nonlinear outlier
suppression can attenuate the total energy of a lone bright sample.
The pre-display HDR plane and temporal feedback exclude lens effects.

A centre-weighted 64-bin log-luminance histogram samples a 64 × 64
grid and trims 5% of the weight at each end. The target rolls off at
±1.35 EV. The exposure can fall by at most 1.8 EV/s and rise by
1.2 EV/s. An independent still starts at unity. A sequence advances at
60 Hz, scripted editor time at 30 Hz and interactive time by elapsed
seconds capped at 0.1 per frame. Disabling adaptation resets the gain
to exactly one. Inspect `exposure`, `exposure_samples` and `bloom_levels`
alongside the [timestamp partition](fidelity-and-benchmarks.md).

Run the following from the repository root with the release build and
pinned assets. Use a fresh output directory for each capture. Run one
Vulkan process at a time. The native window observer disconnects the
child from host displays and checks both host client lists.

```bash
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
audit() {
  local name=$1
  shift
  python3 -B scripts/headless_window.py --native --report "runs/$name.desktop.json" -- "$@"
}
for mode in atmosphere-pair atmosphere-test atmosphere; do
  audit "$mode" "$tool" rapids --headless "$mode" "runs/$mode" || exit $?
done
audit direct "$tool" rapids --headless atmosphere-pair runs/direct --no-gi
mkdir -p runs/near
for control in off on no-clouds; do
  flags=()
  if [[ $control == off ]]; then flags+=(--no-fog --no-bloom); fi
  if [[ $control == no-clouds ]]; then flags+=(--no-clouds); fi
  audit "near-$control" "$tool" capture examples/robot/scene.json --views examples/shadows/orbit.json \
    --grass --character robot --quality native --tick 0 --validate --no-auto-exposure \
    "${flags[@]}" --out "runs/near/$control" || exit $?
done
python3 -B scripts/check_atmosphere.py --pair runs/atmosphere-pair --direct runs/direct \
  --test runs/atmosphere-test --near runs/near --out runs/air.json
mkdir -p runs/visor
for pose in still pan; do
  python3 - "$pose" <<'PY'
import copy, json, sys
from pathlib import Path
poses = json.loads(Path("examples/shadows/orbit.json").read_text())
views = poses["views"]
views[1] = copy.deepcopy(views[0])
if sys.argv[1] == "pan":
    for key in ("eye_mm", "target_mm"):
        views[1][key][0] += 31
Path("runs/visor", sys.argv[1]+".json").write_text(json.dumps(poses))
PY
  for setting in on off; do
    flags=()
    if [ "$setting" = off ]; then flags+=(--no-bloom); fi
    audit "visor-$pose-$setting" "$tool" capture examples/robot/scene.json \
      --views "runs/visor/$pose.json" --character robot --quality native \
      --sequence 32 --tick 0 --validate --no-auto-exposure "${flags[@]}" \
      --out "runs/visor/$pose-$setting" || exit $?
  done
done
python3 -B scripts/check_temporal_optics.py --test runs/atmosphere-test --visor runs/visor --film runs/atmosphere --out runs/temporal.json
audit editor build/release/bin/wind_editor examples/robot/scene.json --views examples/shadows/orbit.json \
  --character robot --height 1080 --headless --validate --tick 0 --script tests/editor/optics.json --out runs/editor
cmp runs/editor/fixed/scene.png runs/editor/restored/scene.png
```

* `atmosphere-pair` holds the same reconstructed particles at tick 150.
  It emits three matched views, isolated controls and a repeated view.
  The checker compares geometry and debug planes, near gradients, blue
  depth ordering, spray contribution, cloud variation, halo falloff and
  byte-identical fixed exposure. The upward `beneath` controls require
  foreground parcels over both bare sky and opaque receivers. Check
  that parcel depth stays positive, near and in front of the solids.
  The additional `receiver` view hides only the transparent draw. Contact
  shadows and the lighting plane must match byte for byte, including
  at least 1,000 shadowed rock pixels behind spray. Compare the outer
  pixel of each silhouette against `beneath-control` without droplet
  scatter. Its P99 absolute luma change must be below two RGB8 levels.
  With GI both enabled and disabled, require exactly zero difference
  outside the droplets before bloom in each spray-only control. Each pair uses
  its own frozen particles since parallel splat sums can vary by launch.
  In view 1, `no-volume-shadows` removes only the CSM term inside the
  air. Check for zero HDR leakage below 3 m, a visible difference over
  5–24 m and less variation along projected sunlight than across it.
  Also check the canyon seam and cloud response on water beyond 10 m.
  The three separate near views require at least 95% of the original
  linear contrast and 90% displayed contrast within 5 m on unit-07,
  grass and terrain. Cloud toggles must shift mean HDR by less than 1% at
  that distance.
* `atmosphere-test` records 64 frames per run, first held and then
  moving 1 mm/frame. The on/off comparison holds particles fixed.
  The live run advances particles and metering. In `taa.u8` and
  `live-taa.u8`, bits 0–2 store the current class, 3–5 the point-sampled
  previous class (7 if unavailable) and bit 6 the reuse decision. Require
  at least 95% distant reuse in every frame and zero history acceptance
  on arrival or departure of spray. On the held camera, require continuous
  coverage at overlapping ridges where jitter changes depth by over 500 m.
  Each consecutive RGB8 step there must stay within eight levels.
  The final three 60-frame holds
  measure monotone dark–sky–dark exposure at fixed geometry.
* A firefly is a pixel with (R + 2G + B)/4 above 180 in displayed RGB8,
  exceeding all eight spatial neighbours and both adjacent frames by
  more than eight levels. Require zero on the water, waterfall, spray and
  illuminated visor including its bezel. Require positive detections in
  the paired water control. A paused, static robot resets TAA each frame.
  The moving visor sequence requires 31 reuses in 32 frames.
* `atmosphere` settles metering for 240 frames under the arch before
  writing 480 consecutive native RGBA8 frames at 60 Hz
  in `frames.rgba` plus camera, motion and metering data in `report.json`.
  Check the same firefly limit across every pixel in the 478 interior frames.
  Inspect the encoded film and matched crops in addition to the counters.

## WIND-30 valley visibility

`--valley` selects the authored cliff layout, lake, cameras and 1080p
single-sample path with temporal AA during motion. For a fixed view the
ordinary capture writes unjittered diagnostic planes. `--no-hiz` leaves
the frustum and cone tests on. `--no-meshlets` bypasses all three
visibility tests and emits every selected cluster. The reference keeps
the same LOD, complementary coverage, indexed geometry and indirect draw
format. `--meshlet-debug` colours clusters and highlights pass-two draws
in orange. The editor exposes the same controls under Meshlet-Culling,
Hi-Z and Clusterfarben.

The camera pass dispatches one lane per instance cluster. The projected
proxy diameter is `radius * projectionScaleY * height / viewDepth`.
Full detail blends with the medium level over 310–420 pixels. Medium
blends with the coarse level over 122–178 pixels. Adjacent levels use
one complementary screen-space threshold. The projected size is also
the point where later far-field grouping can be added. There is no
distance cutoff, impostor substitution or voxel terrain in this path.

Pass one tests against the previous frame's depth pyramid using the
previous view. It draws survivors with `vkCmdDrawIndexedIndirectCount`.
A compute pass reads the current D32 attachment and builds a maximum
pyramid for LESS depth, starting with 4×4 tiles and reducing 2×2 to
one value. Odd extents round up. A near-plane crossing cannot be
occluded. The projected sphere's bounding box includes a pixel guard.
Every overlapping tile at the selected level must be nearer than the
closest possible cluster depth. Pass two retests the entire deferred
list against this current pyramid and appends survivors to a separate
indirect range. Rendering resumes with LOAD on the existing attachments.
The retained pyramid omits the late draws, which can only reduce the
next frame's culling efficiency. A sample-zero MSAA resolve never serves
as a conservative depth source.

### Reproduce the visibility checks

Use a fresh output directory. The native wrapper observes host windows
while removing display access from the process. Run each GPU command
serially from the repository root after verifying the nature cache.

```bash
set -e
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
out=runs/valley
mkdir "$out"
native() {
  local name=$1
  shift
  python3 -B scripts/headless_window.py --native --report "$out/$name.desktop.json" -- "$@"
}
native hero "$tool" capture --headless --valley --quality native --tick 0 --validate --out "$out/hero"
python3 -B scripts/preflight_visual.py "$out/hero" --require-id 6 --min-pixels 100000
native debug "$tool" capture --headless --valley --quality native --tick 0 --validate --meshlet-debug --out "$out/debug"
native editor build/release/bin/wind_editor --headless --valley --height 1080 --validate --tick 0 \
  --script examples/valley/editor.json --out "$out/editor"
for label in reveal no-hiz reference lod lod-ref; do
  flags=()
  route=reveal
  n=8
  if [[ $label == lod* ]]; then route=lod; n=48; fi
  if [[ $label == no-hiz ]]; then flags+=(--no-hiz); fi
  if [[ $label == reference || $label == lod-ref ]]; then flags+=(--no-meshlets); fi
  native "$label" "$tool" capture --headless --valley --quality native --views "examples/valley/$route.json" \
    --sequence "$n" --validate "${flags[@]}" --out "$out/$label"
done
native sync "${tool}_allocations" capture --headless --valley --benchmark --validate >"$out/sync.json"
for i in 1 2 3; do
  native "launch-$i" "${tool}_allocations" capture --headless --valley --benchmark >"$out/launch-$i.json"
done
python3 -B scripts/check_meshlets.py "$out" --benchmark
native film "$tool" capture --headless --valley --quality native --sequence 480 --film --validate --out "$out/film"
```

Sequence reports pin object IDs, linear depth and `meshlets.u16` by
SHA-256. Coverage is little-endian. Bits 0–1 hold level plus one, bit 2
marks recovery, bits 3–12 hold the placement index. Zero means no cliff.
The checker compares every depth and public object ID exactly, including
rock in front of rock. At equal D32 depth, intersecting instances may
win in different indirect execution orders. The checker counts those
ties separately and requires unchanged LOD on the same winning instance.

The film uses the third camera as a quadratic control point and writes
1920×1080 RGBA8 in frame order. Encode at 60 Hz. Capture, readback and
encoding times are separate from regular gameplay timestamps.

## Underwater optics

WIND-19 uses the same water triangles and material ID 2 from either side.
The CPU provides the containing lake triangle, including its clipped
depths. After water simulation the first cull invocation evaluates its
actual vertex displacements. In the 250k field it reconstructs the three
vertices and selects the same crest diagonal as rasterization. A dry
column, a position below the bed or an eye outside the grid has no
water level. The signed height, tangent plane at the eye and sediment
travel in a per-flight buffer. Binding 66 writes it, binding 67 reads
it after the compute barrier. The river mirror uses a GPU-written indexed
draw count. No hydraulic readback feeds a later frame.

The incident ray points away from the eye. With outward wave normal N,
let c be the cosine between that ray and N. The water-to-air index
ratio is 1.333. The transmission discriminant is
`k = 1 - 1.333² (1 - c²)`. For positive k the outgoing direction is
`1.333 I + (sqrt(k) - 1.333 c) N`. Unpolarized Fresnel weights the
reflected and transmitted radiance. At the critical angle (48.6066°)
transmission reaches zero. The normal in the visible G-buffer faces
the submerged viewer. In the **underside** water probe, bit 26 marks
this branch, bits 8–15 store Fresnel in UNORM8, bit 27 indicates an air
ray, bit 25 a refracted opaque hit and bit 31 a reverse mirror hit.

For submerged views, binding 68 holds a 384² stereographic view of
above-water casters from the local waterline. The air ray samples this
hemisphere independently of the primary depth buffer. Coverage blends
the shaded bank over the Hillaire sky and solar disc. At grazing angles
the lookup preserves azimuth and limits the sample radius to 0.985
(0.95 for the coarser channel walls) to stay inside the projected rim.
The mirror pass reuses the inactive brush selector to choose the chart.

The half-resolution lake mirror clips to submerged casters, including
cliff meshlets. Its alpha stores virtual-eye distance for a parallax
correction along the local reflected direction. River facets can reflect
well outside the camera frustum. They use a second stereographic chart
of the lower hemisphere. A cubic B-spline derivative of the hydraulic
head smooths the optical normal across triangle seams, fading back to
one-sided slopes at banks and drops. For uphill reflections the next
crest is approximated by a fold about the mean tangent with a finite
angular footprint. Missing mirror coverage falls back to in-scattering.
Each chart has one origin per view, so nearby hits have approximate
parallax. There is no recursive ray tracing. One local tangent plane
describes the near-plane split, even across several wave triangles.

Keep the water leg to a reflected hit and the solar path to the bed
separate. Only the composite integrates the eye segment. Forward depth
times the unnormalized ray length gives metres to a solid or interface.
Clip this interval at the waterline when the interface lies in front of
the near plane. The lake extinction coefficients are (0.93, 0.442, 0.316)
per metre. The river scales these and adds suspended sediment. Apply
`L = L_hit T + L_scatter (1 - T)` with `T = exp(-sigma d)` before bloom,
exposure and display. Air froxels only apply to the air view. Opaque
GI, cascades, PCSS and contact shadows retain their own passes.

The temporal class stores wet near-plane sample, guard and wet eye in
bits 7, 8 and 9. The low seven bits retain the existing TAA diagnostics.
Reject feedback and the extra display filter during the split and on a
change of class. The pond also suppresses projection jitter near its
datum. The four-second test fixes the geometric surface with
`--no-contact-waves` while the optical wind normals continue to animate.

Run the following serially after a release build with the validation
layer and the 4K scan installed. Each native command drops all display
connections while the observer checks the host.

```bash
set -e
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin/rendercheck
mkdir -p runs/audits
native() {
  local name=$1
  shift
  python3 -B scripts/headless_window.py --native --report "runs/audits/$name.json" -- "$@"
}
build/release/bin/worldctl apply examples/robot/scene.json examples/water/submerged.json --out runs/pond.json
for label in flat wave bare sky clear; do
  scene=runs/pond.json
  flags=()
  if [[ $label == bare ]]; then scene=examples/robot/scene.json; fi
  if [[ $label != wave ]]; then flags+=(--no-wind); fi
  if [[ $label == sky || $label == clear ]]; then flags+=(--no-reflections); fi
  if [[ $label == clear ]]; then flags+=(--no-absorption); fi
  native "snell-$label" "$tool" capture "$scene" --headless --views examples/water/snell.json \
    --water-probe --tick 0 --quality native --validate --single-sample --no-auto-exposure \
    "${flags[@]}" --out "runs/snell-$label"
done
python3 -B scripts/check_snell.py runs/snell-{flat,wave,bare,sky,clear}
native river "$tool" rapids --headless dive runs/river
python3 -B scripts/check_river_dive.py runs/river
for label in on off film; do
  flags=(--no-auto-exposure --validate)
  if [[ $label == off ]]; then flags=(--no-auto-exposure --no-taa); fi
  if [[ $label == film ]]; then flags=(--film); fi
  native "dive-$label" "$tool" capture runs/pond.json --headless --dive --sequence 480 \
    --quality native --single-sample --no-contact-waves --grass --inputs examples/editor/play.json \
    --tick 0 "${flags[@]}" --out "runs/dive-$label"
done
python3 -B scripts/check_dive.py runs/dive-{on,off,film}
```

The raw film is 480 RGBA8 frames at 1920×1080 and 60 Hz per run.
`--dive` follows the three poses in `examples/water/dive.json`, with
zero-based frames 60–299 held at half immersion. Adding `--film` shortens
the hold to frames 102–137. Keep the two fixed-exposure runs for the
pixel test. A compressed movie cannot replace the synchronized planes.
