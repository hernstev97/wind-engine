# WIND-1 acceptance record

This run covers the procedural [calibration scene](../../examples/calibration/scene.json)
on Linux x86-64, NVIDIA GeForce RTX 4070 Ti, driver 620.73.04, Vulkan 1.3,
4× MSAA. The [reference](../../docs/reference/calibration.md) fixes the
framing and palette. The full landscape, grass, atmosphere, gameplay performance
and shore/path/density editing gates belong to subsequent milestones.

## Visible revision change

| Before | After |
| --- | --- |
| ![Mint marker on the right](before.png) | ![Mint marker behind and left of the tower](after.png) |
| `fnv1a64:a210e44f47d93f62` | `fnv1a64:2e0a398705ede5d9` |
| Mint band at (687.41, 411.72) px | Mint band at (376.97, 319.07) px |

The edit moved `east` from [2280, 350, 0] to [−2550, 1900, 0] mm at tick 0.
The RGB centroid moved **323.97 px**. The unchanged ID
`1079210556` moved **324.46 px** with no overlap.
The other marker, tower and rotor masks were unchanged. Both the mapped X11
client and the decoded offscreen PNG showed the same marker centroids.
The whole acquired image before ImGui, linear depth and UInt32 IDs matched
the new offscreen view byte for byte. The CLI and both GPU tools returned
the same new revision. See [measurements and file hashes](feedback.json).

| Observation | Result | Scope |
| --- | ---: | --- |
| `e2e_change_to_window_ms` | 70.419 ms | One JSON edit through visibly changed X11 pixels |
| `e2e_change_to_png_ms` | 673.783 ms | Same start through editor readback, encoding, shutdown, new validated rendercheck process and independent PNG decode |
| [Private C++ rebuild](rebuild.json) | 618.979 ms P95 | 30 linked, executed edits, < 3,000 ms |
| [Three-view capture](capture.json) | 356.408 ms P95 | 30 warm-cache process starts, < 2,000 ms |
| [Warm marker reload](reloads.json) | 72.094 ms P95 | 30 visible positions, ≤ 250 ms |
| GPU timestamps | 0.338 ms P95 | 90 scene views at 960 × 540 |
| Local heap peaks | 105,119,744 B offscreen, 117,964,800 B window | ≤ 4 GiB |
| Lowest capture headroom | 8,185,643,008 B | ≥ 1 GiB |
| Reload drift | 0 B | Spread of six five-sample medians, ≤ 64 MiB |

Nearest-rank P95 selects sample 29 of 30 sorted durations. The timed rebuild
includes Ninja, private `smooth_weight` compilation and relinking the CPU test.
Every edit produced a different source and executable hash. Each test ran
outside the timer. The capture series excluded one 307.11 ms warmup,
then measured process start through exit, including 21 PNG writes and
LodePNG decodes, six binary planes and a JSON report. All 30 ticks were
distinct. Each run also checked visible motion three ticks ahead. Validation
ran separately on the same binary. The window clip had 45 distinct displayed frames
across 48 samples. The script starts GPU processes serially apart from the
deliberate contention probe, which exits before SDL or Vulkan startup.

## Checks and fault injection

- [Builds, test cases and binary hashes](build.json) cover **8/8** CTests
  on each of release, CPU-only, ASan+UBSan and TSan. The latter two include the
  actual Jolt library. An extra 20 runs each of the threaded simulation and
  world transaction tests passed under TSan. Format checked 37 source files
  and clang-tidy checked 21 translation units. No Wind diagnostics. Three
  upstream SDL warnings remain visible in graphics builds.
- Two independent 180-tick Jolt runs made first contact on tick 44 and
  settled at 0.498 m with 2 mm peak penetration. The off-mesh sphere reached
  −41.3902 m. The allocator check covers steady-state updates after warmup.
  [Optional physics integration](physics-option.json) used a temporary static
  CMake fixture alongside Jolt. It verifies the link contract only. No
  external physics checkout was accessed.
- The [CPU build](rebuild.json) had only Jolt and JSON in its dependency
  cache. `nm -uC` on static archives and `ldd` on the three consumers found
  no graphics dependencies. Tracing 1,510 file operations across
  CPU tests showed zero graphics device or loader accesses. All public
  headers compiled standalone. [Five transitive leaks](header-negative.json)
  injected through a disposable copy of the world header failed as required.
- [Clean build](clean.json) started with a source-tree export and only the
  locked archives. After offline extraction, build, save, undo and restart,
  five release binaries and 27 capture files matched byte for byte.
- [Commands and return codes](checks.json) and [raw JSON and stderr](validation.json)
  show zero normal validation errors, sync errors or warnings with
  `VK_LAYER_KHRONOS_validation` and `validate_sync=true`. The unsubmitted
  overlapping `vkCmdFillBuffer` operations produced one
  `SYNC-HAZARD-WRITE-AFTER-WRITE`, exit 3. A missing layer returned 5.
- The visible editor held the global lock. A competing rendercheck returned
  `GPU_BUSY`, exit 5, in 1.642 ms. A separate [system call trace](lock.json)
  caught `LOCK_EX | LOCK_NB` failing with `EAGAIN` for both executables.
- `VK_EXT_memory_budget` was active. A 1 MiB cap rejected an allocation
  with `VRAM_CAP`, exit 4. An [8 MiB cap](partial-cap.json) rejected the
  next allocation after both programs had already allocated local memory.
  There was no true device OOM. The estimate used on systems without the
  extension is excluded from benchmarks.
- Two broken revisions retained the previous valid frame. Five malformed
  camera files and reusing a capture directory returned 2. A disabled,
  CLI-stopped or occluded rotor failed the motion check with exit 3. The
  editor processed Stop, Undo and Redo with an existing `editor-1` ID and
  ended on the CLI revision. The corner pose gave indirect draw counts
  of [1, 8, 8]. Toggling shadows changed [22569, 12222, 18153] RGB pixels,
  with the same depth, IDs, albedo and normals.
- Additional [GPU sanitizer diagnostics](sanitizers.md) reproduce two driver
  interactions in a tiny Vulkan-only program. The ASan+UBSan capture passed
  with leak detection active and documented loader/profile settings. GPU
  TSan still fails at device creation on this driver. CPU CTests have no
  suppressions or driver overrides.

## Independent reviews and retests

Both Antigravity Neon reviews used high reasoning effort, read-only evidence
and no GPU access. Both returned **PASS WITH NOTES** with no blockers.
The full reports retain their original file and line references. Their
pre-fix measurements refer to the reviewed snapshots. The tables above use
the post-review measurements.

- [Architecture review A](neon-a.md) led to a CMake contract test, scoped
  Vulkan deallocation callbacks, deferred swapchain recreation on suboptimal
  presentation, pooled buffer blocks, centered terrain bounds, a primary
  heap reserve, memory type checks, collision-free editor operation IDs
  and immediate application of playback state. Direct clang-tidy now uses
  the same header selection as the build. The Jolt pool retains its single
  owner contract. The fixed render targets keep dedicated allocations.
  Raw runs stay ignored. This directory contains selected public evidence.
- [Visual review B](neon-b.md) led to waiting for the UI before recording,
  immediate sizing of the revision badge, a static rotor-mask comparison,
  a real stop-command test and timing the editor process. The [comparison](comparison.json)
  checks all 64 before, after and editor attachments against the reviewed
  capture. They match byte for byte. Only the revision badge changed in
  the X11 screenshots. The editor build now embeds the pinned SDL revision.
  Slight stair-stepping remains on a blade edge in the lighting debug pass.
- During development, sync validation caught a missing first-use blit
  dependency. A terrain edit also exposed rounding at an exact vertex.
  Both have regressions covered by the window check and terrain tests.
  The camera reader now rejects oversized unsigned integers and data
  following a NUL before device creation.

## Reproduce

See the [dependency](../../docs/agents/dependencies.md) and
[capture](../../docs/agents/rendercheck.md) prerequisites. Successful
commands below returned 0. Use a fresh output directory for each capture.
This run used a repository-local strace executable. A system strace works
with the same command. Omit the seed for a fresh set of compiler inputs.

```sh
python3 scripts/setup_deps.py
python3 scripts/setup_deps.py --verify-only
python3 scripts/setup_deps.py --package-notices
for preset in release cpu-only debug-asan debug-tsan
do
  cmake --preset "$preset"
  cmake --build --preset "$preset" --clean-first -j 12
  ctest --preset "$preset" -j 3 -V
done
cmake --build --preset release --target format-check tidy
ctest --preset debug-tsan -j 2 --repeat until-fail:20 -R '^(sim\.fixed_step|world\.transactions)$'
python3 -B scripts/bench_rebuild.py --strace "$(command -v strace)" --seed 731274 --out runs/rebuild.json
python3 -B scripts/bench_capture.py --out runs/acceptance --clip
```

The measured rebuild invocation used
`python3 -B scripts/bench_rebuild.py --strace .cache/tools/bin/strace --out reports/wind-1/rebuild.json`.
The GPU script writes every raw camera, debug plane, window screenshot,
clip and process log below its output directory. Only the two original
RGB examples are checked in.
