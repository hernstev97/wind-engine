# Replay and save data

Link `replay_core` for the CPU side of a 60 Hz session. The host owns the
simulation, input mapping, playback controls and file selection. All public
operations that can fail return a [typed status](include/wind/replay/status.hpp).
An instance has one owner. Transfer complete values to another thread.

## Save a revision

Call [SavePackage::capture](include/wind/replay/save_package.hpp) with a loaded
world, a 64-bit seed and the bodies sampled at that world's completed tick.
The copy pins a single world revision, including the full command log, undo
cursor, reserved IDs, generator, base fingerprint and command times.
Use nonzero stable body IDs. Save the sphere radius and the public simulation
sample. Trail cells store depth in meters. Each detached plank references one
existing body and its original break tick. A reference records an existing
piece, so the host must not emit a second spawn when reading it.

`save_file` uses the world's same-directory temporary file, file sync, close
and atomic rename. The parent directory must exist. Serialize competing
writers to the same destination. `load_file` checks the entire candidate before
replacing the package. `restore_world` submits the native scene to the normal
transaction processor. Use a staged world for a larger session swap. The
current simulation API exposes samples only. Reproduce internal Jolt state,
including contact caches, by replaying from the original setup. Saved velocity
and activity are available for comparison and future restoration.

### Wire format

Both packages and tapes use one compact, sorted UTF-8 JSON object and one
final LF. The size limit is 8 MiB. Duplicate keys, extra fields, numeric
coercions and unknown versions are rejected. The lowercase hex fields
`fnv1a64` (16 digits) and `sha256` (64 digits) cover the canonical object
after removing both checksum fields and the final LF. They detect corruption.
They do not authenticate the writer.

- [Save v1](../../tests/replay/v1.json) contains `schema_version`, `seed`,
  `world` and `bodies` plus the two checksums. The loader verifies v1 before
  migration, preserves all commands and samples, derives the clock and
  fingerprint from the scene and initializes the absent delta sets as empty.
- Save v2 adds `sim_tick`, `world_hash`, `trails` and `fractures`. The loader
  checks clock and fingerprint against a freshly loaded scene. Generator 2
  and seeded generator 1 include the native world's 32-bit `seed` and
  `revision` as a pair. This seed is independent of the session's 64-bit seed.
  Unseeded generator 1 keeps the original scene encoding. Writers order
  bodies by ID, trails by cell and fractures by tick then plank. Finite float
  components are unsigned IEEE 754 binary32 words in decimal, preserving
  signed zero. Position and velocity arrays follow XYZ order. The limits are
  128 bodies, 100,000 sparse trail cells and one fracture per referenced body.
- Tape v1 contains `schema_version`, `start_seed`, `start_tick`,
  `start_world_hash`, `start_scene_sha256` and up to 65,536 ordered `events`
  plus both checksums. The scene digest covers the exact native
  `World::serialize` bytes so a different redo branch or set of reserved IDs
  cannot silently change playback with the same visible world fingerprint.
  Each event stores `sim_tick`, a 32-bit `input_bits` mask and the original
  UTF-8 `command_payload` string. An empty string represents input alone.

## Replay a session

1. Call [ReplayTape::begin](include/wind/replay/replay_tape.hpp) with the
   starting world and seed. Record events with absolute destination ticks
   after the start. Ties keep their recording order. An input mask starts at
   zero and holds until the next sample. Record a final sample for a quiet tail.
2. Load the tape and call `prepare` with the same initial world and seed.
   Preparation validates JSON commands in order through `World::replay` on
   a private branch. It retains immutable snapshots at command ticks and the
   final tick. A rejected transaction leaves the previous playback usable.
3. Before each physics step, read `Playback::next()`. Apply the input and
   any new revision to the host's runtime objects, then step and sample.
   The frame borrows storage from playback. A null revision means the previous
   world geometry still applies. Read the absolute tick from the frame.
   `completed_world()` becomes available once all events have been consumed.
   Allocating work such as command parsing and persistence stays outside the loop.
4. Advance [CameraRigSync](include/wind/replay/camera_sync.hpp) once per sampled
   tick. Repeated reads do not step the filter. The first sample anchors it.
   The player and side observer close one quarter of their target gap per
   tick. The overview covers the 64 m action volume at 16:9. All poses share
   `floor(sim_tick * 1,000,000,000 / 60)` nanoseconds. Use `manifest` to
   retain the clock, axis and names or `capture_views` for the strict three-view
   capture input. Both exports quantize meters to integer millimeters.

## CPU checks

Run from the root with the pinned CPU dependencies. These commands do not
start a graphics client.

```sh
set -e
python3 scripts/setup_deps.py --cpu-only
for p in cpu-only debug-asan debug-tsan release
do
  cmake --preset "$p" -DWIND_GRAPHICS=OFF
  cmake --build --preset "$p" -j 4
  ctest --preset "$p" -V -j 3
done
cmake --build --preset cpu-only --target format-check
cmake --build --preset cpu-only --target tidy
python3 scripts/check_headers.py clang++
```

To keep a recording and the two independent runs, pass a fresh directory
to the [process test](../../tests/replay/contracts.py).

```sh
python3 tests/replay/contracts.py build/release/bin/replay_tests processes runs/replay-proof
python3 tests/replay/contracts.py build/release/bin/replay_tests loaded_release runs/replay-loaded
```

Compare `first/trace.jsonl` with `second/trace.jsonl`. Each line contains
position and velocity words, activity, hatch and ground contacts and the
three cameras. The two additional runs change a single event each. One
withholds the release and the other moves the platform along X.
The end checksums cover the resulting save, independently of the input bytes.

The ASan hook checks every cursor read and counts the complete loop, with
only the first two Jolt updates warming the broad phase. In `processes` the
hatch opens at tick 24 and the sphere rolls down a sculpted terrain chunk.
The entire loop after warmup must allocate zero times. In `loaded_release`
the sphere rests on the hatch until tick 268. Removing that support invokes
Jolt's neighbor query in `Simulation::remove`. Its dynamic hit list makes
one allocation. The test measures this call separately, includes it in the
total, and rejects any other steady-state allocation.
