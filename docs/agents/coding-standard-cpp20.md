# C++20, Vulkan 1.3 & Agent Coding Standard

## Toolchain & Build Targets

* **Language:** C++20 (`CXX_EXTENSIONS OFF`) for core, tools, editor, and renderer; **Slang** for shaders (SPIR-V target; DXIL later).
* **Linux Dev Stack:** Clang, CMake Presets, Ninja, `sccache`, `mold`. No LTO and no Unity builds in local dev presets.
* **Mandatory warning flags on project targets:**
  `-Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow -Wnon-virtual-dtor`
* **Deterministic flags for [all CPU targets](module-map.md#add-a-cpu-module), including tests, benchmarks and `worldctl`:**
  `-fno-fast-math -ffp-contract=off -fno-associative-math`
* **Third-party code** lives in isolated CMake targets; never suppress warnings globally.

## Agent-Safe C++20 Rules

* **Memory ownership:** No raw `new`/`delete`, no owning raw pointers. Use values, RAII, `std::unique_ptr`, `std::span`, and generational handles (tests must reject stale handles).
* **State & errors:** No mutable global world state. Return `[[nodiscard]]` result/status types with error code and context. Never throw exceptions across module boundaries.
* **Header hygiene:** Every public header must compile standalone, expose only value types and interfaces, and NEVER include Vulkan, SDL3, Dear ImGui, Jolt, or JSON parser headers. Max two internal include hops from public headers.
* **CI gates per change:** `clang-format --dry-run --Werror`, `clang-tidy`, `ctest`, Debug build with **ASan + UBSan**, dedicated **TSan** build for job handoff/snapshot/load/release paths. Any finding blocks merge.
* **Incremental build speed target:** P95 `< 3.0 s` across 30 distinct private terrain-function edits to linked CPU test binary (warm build tree, Ninja overhead included).

## Dependency Pinning (`deps.lock.json`)

Zero implicit network downloads during build. Every third-party dependency is pinned with exact revision, archive/commit hash, and license file in `deps.lock.json`. Packaging verifies contents and generates `THIRD_PARTY_NOTICES`.

| Phase | Library | Role | License |
| --- | --- | --- | --- |
| P0 | SDL3 | Window, input, later audio | Zlib |
| P0 | Dear ImGui | Editor UI only (never in `game_app`) | MIT |
| P0 | Vulkan-Headers / Loader | Vulkan 1.3 API | Apache-2.0 / MIT |
| P0 | VMA | GPU memory allocation | MIT |
| P0 | Jolt Physics | Rigid bodies, contacts, joints | MIT |
| P0 | nlohmann/json | JSON commands & reports | MIT |
| P0 | LodePNG | PNG encode/decode | Zlib |
| P0 | fastgltf + simdjson | Offline glTF 2.0 import | MIT / Apache-2.0 |
| P0 (tools) | Slang + Vulkan Validation Layers | Shaders (SPIR-V) & CI sync validation | Apache-2.0 |
| P1 | meshoptimizer | Offline index/LOD optimization | MIT |
| P2 (opt.) | NVIDIA NGX (DLSS-RR) | Optional Linux/Vulkan RT denoiser | Proprietary NVIDIA SDK License (mandatory non-RT fallback) |
