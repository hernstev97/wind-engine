# Wind Engine — Agent Instructions

This file is the authoritative entry point for all coding agents working in this repository. Read it before modifying code or assets.

## Core Identity

Wind Engine is an **agent-first C++20 / Vulkan 1.3 3D game engine**. Every architectural rule below exists to keep iteration loops fast, diffs readable, tests truthful, and frame times tight.

## Hard Rules (Always Active)

1. **Read the relevant spec in `docs/agents/` before coding.**
   * Architecture & module boundaries: `docs/agents/architecture-laws.md`
   * Compiler flags, sanitizers & header hygiene: `docs/agents/coding-standard-cpp20.md`
   * Command schema & CLI contract: `docs/agents/command-protocol.md`
   * Budgets, sync validation & visual gates: `docs/agents/fidelity-and-benchmarks.md`
   * Process & verification rules: `docs/agents/anti-friction-rules.md`
   * Default robot geometry & pivots: `docs/agents/default-robot-spec.json`

2. **Never commit personal data or local machine paths.**
   * Zero real names, usernames, emails, absolute user-directory paths, tokens, or private logs in code, docs, comments, tests, or commit messages.
   * Never commit unlicensed third-party assets or unverified binaries. Every external asset must have a manifest entry with license and SHA-256 hash.

3. **Respect the strict CPU / GPU split.**
   * `world_core`, `sim_core`, `worldctl`, and unit tests MUST build and run without any graphics SDK or GPU device access.
   * Only one process per machine may hold the GPU lock at a time. A second GPU process must fail fast (`GPU_BUSY`, exit code `5`).

4. **Protect the `TerrainChunkMesh` boundary (3D Terraforming readiness).**
   * Neither `sim_core` (Jolt), nor `render_vk`, nor vegetation scatter may ever read a raw 2.5D `height(x, z)` array directly outside `world_core`.
   * `world_core` exposes explicit `TerrainChunkMesh` geometry (triangles + normals + material IDs) and local surface/ray queries.
   * Terrain shading uses triplanar mapping from day one so Phase 2 can swap in a 3D voxel/SDF chunk backend without rewriting rendering, physics, commands, or undo.

5. **Never trust a green unit test as visual proof.**
   * Visual changes require `rendercheck` output (synchronized views, depth, object IDs, debug passes, non-zero active effect counters) and an independent review before handoff.
   * Every performance run must run with Vulkan sync validation verified separately, active VRAM guard (`<= 4 GiB` in Phase 0, `>= 1 GiB` free headroom, fail fast on first OOM with exit code `4`), and verified active object motion.
   * Run `python3 scripts/wind_doctor.py` after the release build. Every visible thread must demonstrate a recognizable edit, a new revision, measured pixel or geometry change and a matching negative test. Record `e2e_change_to_window_ms` and `e2e_change_to_png_ms` separately.
   * Freeze one `scripts/acceptance_bundle.py` snapshot. Give both Neon reviewers the same `bundle.json` and external SHA-256 pin. Follow the [end-to-end rule](docs/agents/anti-friction-rules.md#end-to-end-proof-for-every-visible-thread).

6. **One visible goal per task. Respect phase boundaries.**
   * Never pull Phase 2/3 features (open-world streaming, full RT-GI, DLSS-RR, active 3D voxel meshing, console SDKs, quest tools, human mocap) into Phase 0/1 tasks.
   * If three targeted fix attempts fail on the same defect, stop, save a minimal deterministic repro, and report the root cause instead of patching blindly.

7. **Git discipline.**
   * Work on focused feature branches; never force-push or push directly to `main`.
   * Keep diffs small, clean, and formatted (`clang-format`, `clang-tidy`, ASan+UBSan green).

## Coordinate & Unit Standard

* **Coordinate system:** Right-handed, **Z-up**, XY ground plane, front `-Y`, character left `+X`.
* **Units:** Meters (`m`), seconds (`s`), kilograms (`kg`), millimeters (`mm`) for integer-quantized JSON world commands.
* **Simulation ticks:** Jolt physics at `60 Hz`; optional material/chemistry fields at `15 Hz` (1 step per 4 physics ticks).

## Expected Verification Output

Every handoff must report:
* Exact commands executed and exit codes (CPU tests, sanitizers, `rendercheck` if GPU-touching)
* Measured build time / frame metrics vs. contract limits
* Any open issues or unverified assumptions stated plainly
