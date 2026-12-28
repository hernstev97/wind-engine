# Dependency setup on Linux

Run these commands at the repository root with Python 3.12 or newer. Setup is
the only step that downloads missing archives. It needs no administrator access.
Install NumPy and Pillow for the offline image and acceptance tests in
`contracts.build_tools`. They run in all four CPU presets.

| Build | One-time setup | Offline verification |
| --- | --- | --- |
| CPU | `python3 scripts/setup_deps.py --cpu-only` | `python3 scripts/setup_deps.py --cpu-only --verify-only` |
| Full | `python3 scripts/setup_deps.py` | `python3 scripts/setup_deps.py --verify-only` |

The CPU set is Jolt and nlohmann/json (28 MiB download). It needs no graphics
tools, headers or loader. Full setup reuses those two archives and brings the
total download to about 100.4 MiB. Keep both `.cache/downloads/` and `.cache/deps/`
for offline tests. All paths are relative to the checkout.

## What the full build uses

- SDL3 and Dear ImGui compile from source for the editor. The renderer uses
  pinned Vulkan headers, volk and VMA. LodePNG handles capture files.
- The Slang Linux x86-64 release supplies `.cache/deps/slang/bin/slangc`
  and its private libraries. The shader build invokes this executable by path.
  Install `spirv-val` from SPIRV-Tools and the `spirv-cross` CLI on the host
  for module validation and reflection. Keep both on PATH for live reload.
- Runtime needs a Vulkan 1.3 driver and system loader. Volk opens the system
  loader. The separate Vulkan-Loader source pin records the reference SDK
  revision and its notices. No loader or driver is installed by setup.
- The validation layer uses a pinned Debian amd64 package (glibc 2.38 or newer,
  libstdc++ 14 or newer). Setup uses `ar` from binutils to read the payload,
  copies only the library, manifest and copyright, and makes the manifest's
  library path relative. No package install scripts run. The layer directory
  is `.cache/deps/validation/share/vulkan/explicit_layer.d`. To select it
  explicitly, set `VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"`
  for the run. The renderer must still request the layer and synchronization
  validation. The intentional sync hazard is the runtime check.
- The full build compiles fastgltf with the pinned simdjson and simdutf
  sources, plus MikkTSpace, for the offline `wind_import` tool. A small
  SHA-256 library checks both inputs and derived assets. The importer
  never needs Vulkan or a display at runtime.
- An optional local static
  physics extension supplied through `WIND_EXTERNAL_PHYSICS_DIR` is outside this
  lock. The default build has no dependency on that extension. To opt in,
  add `-DWIND_EXTERNAL_PHYSICS_DIR="$extension"` to the configure command.
  The directory must define a static `ExternalPhysicsCore` target. The
  `contracts.physics_option` test uses a local CMake fixture to verify the
  link command and rejection of missing, unnamed and dynamically linked targets.

## Optional outdoor reference

For the additional [4K CC0 nature group](nature-assets.md), use
`--cpu-only --with-importer` during dependency setup. This adds only fastgltf,
simdjson, simdutf, MikkTSpace and SHA-256 to the minimal CPU set.

`python3 scripts/setup_pbr.py` needs the built importer, NumPy and Pillow.
It uses the [Poly Haven API](https://polyhaven.com/our-api) to fetch about
92 MiB of [CC0 assets](https://polyhaven.com/license) into `.cache/pbr/source`.
The [manifest](../../assets/pbr/manifest.json) pins the origin, size and
SHA-256 of every input. An offline cook uses `--offline` with that source
cache. Existing packs are checked in place. Use `--verify-only` for a
strictly read-only check. Move a stale cache aside before rebuilding it.
Keep the raw files and derived pack outside Git.

The extended acceptance run needs python-xlib, FFmpeg with libx264,
[headless gamescope](rendercheck.md#real-swapchain-and-host-audit) with Xwayland
and bubblewrap with user and network namespaces for display isolation.
Install Mesa lavapipe for the compositor and PySide6 with the Plasma task manager
QML module for auditing a KDE Wayland host. The CPU reference uses Blender (tested with 5.3), bubblewrap
with user namespaces, Mesa software rendering and no graphics devices.
Install PyOpenColorIO for the independent display check. The checker reads
the matching Blender configuration from the system Blender data directory
under `/usr/share/blender/<major.minor>/datafiles/colormanagement/`.
Allow several GiB for readbacks and the thirty fresh launches.

## Integrity checks and updates

[The lock](../../deps.lock.json) identifies each upstream revision, exact
artifact URL, size, archive SHA-256, extracted tree SHA-256 and license files.
Source archives use full commit IDs. The Slang archive digest comes from
[its release](https://github.com/shader-slang/slang/releases/tag/v2026.24.2).
The validation package digest matches the Debian amd64 package index for
[version 1.4.363.0-1](https://snapshot.debian.org/package/vulkan-validationlayers/1.4.363.0-1/).
The validation commit identifies the corresponding upstream SDK release.
The binary pin covers the actual downstream package.

Setup checks each archive before extracting to a private staging directory.
It verifies the complete tree before moving it into place. Tree hashes cover
relative names, entry types, file contents, owner-execute bits and symlink
targets, independent of timestamps and checkout location. The layer tree
hash includes the adapted manifest. CMake runs `--check-ready` offline to
recheck installed trees and the notice index. `--verify-only` additionally
checks every selected archive. `python3 scripts/test_setup_deps.py --cpu-only`
exercises real corruption and symlink failures in a disposable copy.

If an archive or tree differs, inspect and move aside the affected cache
entry, then rerun the explicit setup command. A changed upstream archive
requires review even if the release tag is unchanged. For a version update,
inspect the upstream commit, package digest and license changes. Compute
the new tree digest with `tree_digest` in the setup script on a clean,
independently verified extraction, then update the lock and run
`python3 scripts/setup_deps.py --write-notices` with the full cache.
Repeat the clean setup and tests before committing the new pins.

The checked-in [notice index](../../THIRD_PARTY_NOTICES.md) identifies
the main licenses. For packaging, `python3 scripts/setup_deps.py --package-notices`
verifies archives, trees and index, then copies the index and original license
texts into a **new** `out/third-party/` directory. Patterns ending in `/*`
include all license files in the indicated upstream directory. Keep the
appropriate notices with redistributed components and the generated output
out of version control.
