# Calibration window and capture contract

Run commands at the repository root. See [dependency setup](dependencies.md) and
the [composition reference](../reference/calibration.md). This pass covers a
procedural calibration rig with known dimensions, two markers and terrain.
The scene file selects `rotor`, `beacon` and `marker` prefabs. Unknown render
prefabs are rejected. The integer command format is in [world data](world-data.md).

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
multi-draw indirect, five color attachments and a graphics/compute queue with
timestamps. The editor also needs presentation support. CPU devices are excluded.

## Output

Each invocation emits one JSON object. See [exit codes](command-protocol.md).
`--out` must be a fresh directory. Without it, rendercheck writes to a new
directory under `runs/`. Files are staged beside the destination. The tool
reopens each PNG with LodePNG, decodes to RGB8, and checks every byte against
the readback-derived pixels before publishing the directory. All three views
use one tick. Input replay accepts `--inputs events.json --tick N`.

Every `view-0`, `view-1` and `view-2` contains the following files, each
960 × 540 and top row first. The binary planes have no header or padding.

| File | Meaning |
| --- | --- |
| `rgb.png` | RGB8 with the calibration shader's sRGB transfer function |
| `depth.f32.bin` | Little-endian Float32, linear camera-forward distance in meters, zero for background |
| `depth.png` | Fixed false-color scale from 4 to 18 m, clamped outside that interval |
| `id.u32.bin` | Little-endian UInt32, 0 background, 1 terrain, stable placement IDs with bit 31 set on rotating parts |
| `id.png` | False colors derived from IDs. Use the integer plane for picking. |
| `albedo.png`, `roughness.png`, `normal.png`, `lighting.png` | Material, scalar roughness, world normal mapped to [0,1] and illumination debug views |

When supported, 4× MSAA averages color and resolves ID and depth from sample
zero together. Otherwise the pass uses one sample. Hardware D32 depth `d`
converts to `near * far / (far - d * (far - near))`. The hero camera is also
reported at the top level. `frame_ms` is host time through fence completion
for that view, including presentation in window mode. `gpu_ms` uses queue
timestamps from compute through graphics. Neither includes PNG encoding.
`hashes` fingerprints the running executable and encoded files. The proof
runner also computes SHA-256 independently.

## Verification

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
python3 -B scripts/bench_capture.py --out runs/benchmark --clip
python3 -B scripts/bench_rebuild.py --strace "$(command -v strace)" --out runs/rebuild.json
```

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
