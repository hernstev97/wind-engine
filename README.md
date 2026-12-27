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

For graphics, add the SDL platform development packages, `spirv-val`, a
Vulkan 1.3 loader and a hardware driver. Explicit setup verifies and caches
the pinned Slang release and Khronos validation layer. Builds run offline.

```sh
python3 scripts/setup_deps.py
cmake --preset release
cmake --build --preset release -j 12
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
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
