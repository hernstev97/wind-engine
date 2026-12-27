# Wind Engine

An **agent-first 3D game engine** written in **C++20** and **Vulkan 1.3**, built for high PC performance, clean visual fidelity, and fast iteration by both humans and coding agents.

## Why Wind Engine exists

Traditional general-purpose 3D engines optimize for large studio teams working inside heavy visual editors and opaque binary asset formats. Wind Engine flips the priorities:

* **Text as source of truth:** Worlds, materials, terrain operations, prefabs, and tests live in versioned UTF-8 JSON. Binary caches are strictly derived.
* **Fast, deterministic loops:** Incremental C++20 builds target `< 3 s`. Offscreen Vulkan verification captures target `< 2 s` for three synchronized cameras, depth, and object IDs.
* **Strict CPU/GPU split:** Simulation, terrain generation, and physics build and run without any graphics SDK so automated tests execute in parallel with zero GPU usage.
* **Simple human editor:** One fast viewport with five focused tools (Terrain, Lake, Path, Place, Play/Stop) built on the exact same command log and undo stack as the CLI.
* **Zero human-mocap dependency:** Ships with a rigid-part procedural default robot character (working designation: Unit 07, final name TBD) designed for clean mechanical joints and procedural IK.

## Status

Currently in **Phase 0 (14-Day Vertical Spike)** — proving the core architecture, fidelity pipeline (AgX, physical sky, GTAO, 4K PBR), 100k compute grass with persistent trails, Jolt physics destruction, and the 5-tool editor against hard measurable gates.

See [docs/human/roadmap.md](docs/human/roadmap.md) for the phase plan and exit criteria.

## Run the foundation on Linux

The first milestone includes the world command processor, Jolt simulation,
an SDL3 calibration window and three-view Vulkan captures. Run commands from
the repository root. Start with Clang and its format/tidy tools, CMake 3.25+,
Ninja, sccache, mold, binutils and Python 3.12+.

```sh
python3 scripts/setup_deps.py --cpu-only
cmake --preset cpu-only
cmake --build --preset cpu-only -j 12
ctest --preset cpu-only
build/cpu-only/bin/worldctl validate examples/calibration/scene.json
```

For graphics, add the SDL platform development packages, `spirv-val`, `spirv-cross`, a
Vulkan 1.3 loader and a hardware driver. Explicit setup verifies and caches
the pinned Slang release and Khronos validation layer. Builds run offline.

```sh
python3 scripts/setup_deps.py
cmake --preset release
cmake --build --preset release -j 12
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
python3 scripts/wind_doctor.py
build/release/bin/rendercheck capture examples/calibration/scene.json --tick 0 --validate --verify-motion
build/release/bin/wind_editor examples/calibration/scene.json --watch --validate
```

Close the editor before running another GPU command. See the
[capture guide](docs/agents/rendercheck.md) for the buffer formats, proof
scripts and benchmark procedure. The [world guide](docs/agents/world-data.md)
shows apply, undo, redo, save and replay. See the
[dependency guide](docs/agents/dependencies.md) for host and license details.
The [WIND-1 results](reports/wind-1/README.md) include before and after images,
per-run timings, validation diagnostics and the two independent reviews.

## Outdoor PBR calibration

The [WIND-2 image pair](reports/wind-2/README.md) shows a scanned boulder,
eight material samples and a gray card in Vulkan and CPU Cycles. The camera,
geometry, time and lighting are [locked](docs/reference/pbr.md). After the full
build, install NumPy and Pillow, close the editor and run the following.

```sh
python3 scripts/setup_pbr.py
python3 scripts/setup_pbr.py --verify-only
cmake --preset release
ctest --preset release
build/release/bin/rendercheck capture examples/pbr/scene.json --views examples/pbr/views.json \
  --tick 0 --validate --verify-motion --out runs/outdoor
build/release/bin/wind_editor examples/pbr/scene.json --views examples/pbr/views.json \
  --tick 0 --validate --watch --watch-shader engine/render_vk/shaders/composite.slang
```

Press G to toggle GTAO and C to switch views. Only explicit setup downloads
the [Poly Haven](https://polyhaven.com/) CC0 inputs. The second configure
registers the full scan readback test. The original rig and CPU presets
work without the scan cache.

To reproduce the front and rear Cycles views and the extended review bundle, use the
[reference dependencies](docs/agents/dependencies.md) and a fresh label.
Close the editor first. The proof opens and inspects a real desktop window.

```sh
python3 -B scripts/render_reference.py --out runs/reference --samples 512
python3 -B scripts/acceptance_bundle.py --label outdoor-1 --pbr --reference runs/reference
```

Optional local comparison stills can be supplied with
`--look-references runs/local/selection`. They and the entire bundle stay
under ignored `runs/`. Never publish the local bundle.

## Shape the terrain

The [64 m landscape](examples/terrain/hill_and_lake.json) has a steep ridge
and a lake crossing four chunks. Lift the shared corner into an island and
inspect the resulting revision from the overview, cliff and shore cameras.

```sh
mkdir -p runs/terrain
build/release/bin/worldctl apply examples/terrain/hill_and_lake.json examples/terrain/raise_island.json --out runs/terrain/island.json --if-revision 8
build/release/bin/rendercheck capture runs/terrain/island.json --tick 0 --validate --verify-motion
```

The [terrain proof](docs/agents/rendercheck.md#terrain-at-the-four-chunk-junction)
also exercises live reload, the water level, wet bank and triplanar projections.
See the [WIND-3 captures](reports/wind-3/README.md) for the visible edit.

## Acceptance and review

After the release build, run the doctor with the editor closed. JSON goes to
stdout and progress or failures to stderr. An explicit `VK_LAYER_PATH` wins
over the pinned default. The optional [driver probes](reports/wind-1/sanitizers.md)
compile two standalone programs against the system Vulkan loader. Any failing
probe makes the optional run fail and records both exits.

```sh
python3 scripts/wind_doctor.py
python3 scripts/wind_doctor.py --probe-driver-sanitizers
```

For every visible change, follow the [end-to-end rule](docs/agents/anti-friction-rules.md#end-to-end-proof-for-every-visible-thread).
Show a recognizable edit with a new scene revision, measured pixel or geometry
change and a matching negative test. Record `e2e_change_to_window_ms` and
`e2e_change_to_png_ms` from the same edit separately from rebuild and capture.

Stage or commit all source changes first. Use the [X11 capture prerequisites](docs/agents/rendercheck.md#verification).
Creation builds release, exports the staged Git tree, copies the release
executables and runs the capture and rebuild benchmarks. The default proof
moves the calibration marker. Use `--terrain` to lift an island, capture the
live window and measure shoreline edits instead. Both produce a new
read-only directory. Keep raw packages local under ignored `runs/`.

```sh
python3 scripts/acceptance_bundle.py --label review-1
first=runs/bundles/review-1/bundle.json
python3 scripts/acceptance_bundle.py --verify "$first" --sha256 "$REVIEW_SHA256"
python3 scripts/test_acceptance.py "$first"
# After a fix and a fresh run with --label review-2
python3 scripts/acceptance_bundle.py --compare "$first" runs/bundles/review-2/bundle.json
```

Send both Neon reviewers the same manifest and its printed SHA-256 separately
as `REVIEW_SHA256`. The local checksum detects accidental edits. The external
pin also detects replacement of both files. Verification and comparison need
only Python, NumPy, Pillow and the frozen directories. The regression test
additionally runs the real doctor and damages only a temporary bundle copy.


## Documentation

Wind Engine maintains two dedicated documentation tracks:

### For Humans (`docs/human/`)
* [Overview & Design Philosophy](docs/human/overview.md) — Plain-language explanation of how the engine works
* [Roadmap & Phase Gates](docs/human/roadmap.md) — Phase 0 through Phase 3 milestones and what stays out of scope
* [Default Robot Character](docs/human/default-robot.md) — Visual design, rigid parts, and motion concepts

### For Coding Agents (`docs/agents/` & `AGENTS.md`)
* [AGENTS.md](AGENTS.md) — Entry point and hard rules for all coding agents
* [Architecture Laws](docs/agents/architecture-laws.md) — The 8 non-negotiable engine laws and module boundaries
* [C++20 & Vulkan Coding Standard](docs/agents/coding-standard-cpp20.md) — Compiler flags, sanitizers, header hygiene, and dependency lock rules
* [Command & CLI Protocol](docs/agents/command-protocol.md) — JSON command schema, `worldctl`, `rendercheck`, and exit codes
* [Fidelity & Benchmark Contract](docs/agents/fidelity-and-benchmarks.md) — GPU pass budgets, VRAM guard, Vulkan sync validation, and reference-lock checks
* [Anti-Friction Rules](docs/agents/anti-friction-rules.md) — 12 engineering gates preventing green-test/broken-visual regressions
* [Default Robot Pivot Spec (JSON)](docs/agents/default-robot-spec.json) — Exact millimeter pivot coordinates, parent hierarchy, and local rotation axes

## Target Stack

* **Language:** C++20 (Clang, CMake Presets, Ninja, `sccache`, `mold`)
* **Graphics:** Vulkan 1.3 + VMA + Slang shaders (SPIR-V)
* **Physics:** Jolt Physics (60 Hz, right-handed, meters, Z-up)
* **Window / UI / IO:** SDL3, Dear ImGui (editor only), `fastgltf`, `nlohmann/json`, `LodePNG`

## Privacy & Cleanliness Policy

This repository contains zero personal data, credentials, local user paths, or proprietary third-party asset dumps. All third-party libraries are pinned in `deps.lock.json` with verified licenses.
