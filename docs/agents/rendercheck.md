# Editor and capture contract

Run commands at the repository root. See [dependency setup](dependencies.md) and
the [procedural rig](../reference/calibration.md) or the
[outdoor material reference](../reference/pbr.md). The former selects
`rotor`, `beacon` and `marker` prefabs. The latter adds a licensed scan and
calibration objects. Unknown render prefabs are rejected. The integer
command format is in [world data](world-data.md).

## One viewport, two destinations

```sh
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
tool=build/release/bin
"$tool/wind_editor" examples/calibration/scene.json --validate --watch
"$tool/rendercheck" capture examples/calibration/scene.json --views examples/calibration/views.json \
  --tick 0 --validate --verify-motion --out runs/first
```

Close the editor before the second command. `/tmp/wind-engine-gpu.lock` is a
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
timestamps. The editor also needs presentation support. CPU devices are excluded.

## Interactive editor

The [editor quick start](../human/overview.md#try-the-editor) uses a private
copy of `examples/editor/scene.json`. With no arguments the editor opens that
example directly at 1280 × 720. Save writes to the open file. Use `--height`
540, 720 or 1080 for interaction. File captures require 960 × 540.

The interactive window watches the scene and Slang sources. A shader
directory passed to `--watch-shader` reloads all nine entries from one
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
and bank cameras. Start the watched copy in one terminal and apply the edit
in another from the same directory.

```sh
mkdir -p runs/terrain
cp examples/terrain/hill_and_lake.json runs/terrain/scene.json
build/release/bin/wind_editor runs/terrain/scene.json --views examples/terrain/views.json --watch --tick 0 --validate
```

```sh
build/release/bin/worldctl apply runs/terrain/scene.json examples/terrain/raise_island.json --if-revision 8
```

The new island spans all four chunks. Close the window before launching
`rendercheck`. The two programs select the landscape cameras for initially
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
horizon, then applies AgX. Water combines optical depth and a perturbed
normal with Fresnel reflectance for an air/water interface. A half-resolution
FP16 pass mirrors solid geometry above the lake plane and uses the same
materials, sun and shadows. Rays missing that geometry sample the Hillaire
sky. When several water levels are present, the renderer uses sky reflection alone.
Toggle `--no-triplanar`, `--no-wetness`, `--no-water` and `--no-reflections`
independently to compare the same poses. The XY-only control keeps the rock
material so the projection can be tested independently of its color.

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

Every `view-0`, `view-1` and `view-2` contains the following files, each
960 × 540 and top row first. The binary planes have no header or padding.

| File | Meaning |
| --- | --- |
| `rgb.png` | AgX Base followed by the sRGB display transfer, RGB8 |
| `hdr.rgba16f.bin` | Little-endian scene-linear Rec.709 RGB and coverage, four half floats per pixel before display mapping |
| `depth.f32.bin` | Little-endian Float32, linear camera-forward distance in meters, zero for background |
| `depth.png` | Logarithmic false color from 1 to 16 m for calibration. Linear scale from 0.4 to 1.6 times the camera target distance for terrain. |
| `id.u32.bin` | Little-endian UInt32, 0 background, 1 terrain, 2 water, stable placement IDs with bit 31 set on moving parts |
| `id.png` | False colors derived from IDs. Use the integer plane for picking. |
| `albedo.png`, `roughness.png` | sRGB base color and linear perceptual roughness |
| `normal.png` | World-space shading normal after mapping, encoded as 0.5 N + 0.5 |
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

A desktop X11 session or XWayland with a mapped, unobscured 960 × 540 client
is required for the window proof. Install NumPy, Pillow and python-xlib for
the chosen Python. The optional clip needs FFmpeg with libx264. The offscreen
binary itself needs no display. Use distinct output directories for each run.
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
- The script holds the lock with the visible editor during the second-process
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
