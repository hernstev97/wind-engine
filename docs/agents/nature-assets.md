# Scanned rocks and bank materials

All visual look-development and water acceptance scenes must use the 4K CC0
library for rocks, cliff faces, banks and beds. Coarse heightfield blocks,
proxy hulls and test primitives are restricted to numerical fixtures or
explicit debug overlays. Record the asset ID, LOD and placement transform in
the scene evidence. Keep terrain consumers on the TerrainChunkMesh interface.

## Build and inspect without a graphics SDK

Use the repository toolchain, NumPy, Pillow and DejaVu Sans. Allow about
3 GiB for both groups and their inputs. Use an isolated build directory.

```sh
python3 scripts/setup_deps.py --cpu-only --with-importer
cmake --preset release -B build/assets -DWIND_GRAPHICS=OFF -DWIND_IMPORTER=ON
cmake --build build/assets --target wind_import rock_tests meshlet_tests -j 4
python3 scripts/setup_pbr.py --bin build/assets/bin --group all
python3 scripts/setup_pbr.py --group all --verify-only
python3 scripts/nature_sheet.py runs/nature.png
python3 scripts/verify_cpu.py
```

The default group stays `core` (WIND-2). Its two entries remain in the
manifest's `assets` array. The setup command migrates the original pinned
metadata after checking the matching inputs and outputs. The core mesh and
map bytes stay identical. Use `--group nature` for the six rocks including
`boulder_01` and the three new surfaces in a separate cache. Only the sheet
also needs the core pack for the original ground swatch. Use `--offline`
to cook from verified local sources and `--verify-only` for read-only
validation. Move a damaged or outdated package aside before recooking.

[Poly Haven](https://polyhaven.com/license) releases the assets under CC0.
The [manifest](../../assets/pbr/manifest.json) pins the asset pages, file
URLs, byte lengths and SHA-256 digests. The API catalog gives model type 2
or texture type 1 and dimensions in mm. File records select the 4K glTF
and its dependencies or the four 4K material maps. A shared mesh buffer
may have an 8K URL. The image dimensions are checked separately. The
[Verdant Trail](https://blog.polyhaven.com/verdant-trail/) and
[Namaqualand](https://blog.polyhaven.com/namaqualand/) field reports
document the rock scans. The API has no per-file capture-method field.
[Texture acquisition](https://docs.polyhaven.com/en/faq) can include light
scanning as well as photogrammetry.

| Poly Haven model | LOD0 | LOD1 | LOD2 |
| --- | ---: | ---: | ---: |
| rock_07 | 14844 | 7422 | 3710 |
| rock_09 | 12416 | 6208 | 3104 |
| namaqualand_boulder_03 | 64826 | 32412 | 16206 |
| namaqualand_boulder_04 | 59066 | 29532 | 14766 |
| namaqualand_boulder_06 | 109114 | 54556 | 27278 |
| boulder_01 | 66122 | 33060 | 17376 |

Use `ganges_river_pebbles` for the bed, `mossy_rock` for the wet wall and
`forest_floor` for the bank. These are dry source parameters. Apply wetness
in the scene. The core ground remains `stony_dirt_path`.

## Import and runtime contract

```sh
mkdir -p runs
build/assets/bin/wind_import .cache/pbr/nature-source runs/rock --lods rock_07
```

The CLI publishes a new directory atomically. Each LOD uses the same
48-byte triangle-corner layout as the core scan (little-endian float32,
XYZ in metres, normal XYZ, glTF UV, MikkTSpace XYZW with V-up baking).
Conversion is right-handed `(x,-z,y)`. The importer collapses edges to
existing endpoints in ascending squared point-to-plane error order. It
locks UV and normal seams and extrema, checks adjacency and rejects
orientation flips. It regenerates tangents at each level. The 50% and
25% targets yield to these constraints. The tests compare original corners,
edge pairing, signs, TBN, bounds and three 512-pixel silhouette projections
(minimum intersection over union 0.98). A few original smooth normals point
across a cusp. Any new back-facing triangle fails the test.

The [derived lock](../../assets/pbr/nature.lock.json) covers all 45 outputs.
Each directory in `.cache/pbr/imported` contains `pbr-color.rgba` (sRGB
albedo, linear roughness) and `pbr-normal.rgba` (linear OpenGL normal, AO).
Both store 13 consecutive RGBA8 levels from 4096² to 1². Normalize the
decoded normal after filtering. Each surface also has a 4096² linear
`disp.r8` with relative relief. The asset supplies no absolute depth scale.

Link `wind_assets` and include `scan.hpp`. Load once outside the tick.

```cpp
wind::assets::Rock rock;
auto status = wind::assets::load_rock(".cache/pbr/imported", "rock_07", rock);
if (status) {
  auto corners = rock.lod(1);
  auto distance_m = rock.proxy.distance(local_point);
}
```

The loader verifies the build-pinned lock, all three meshes and `proxy.bin`
before replacing the previous rock. Views borrow the rock until replacement.
Read access and distance queries allocate nothing. The 1608-byte proxy holds
a local AABB, sphere and 98 unit support planes fitted to LOD0. Use the
bounds for broad phase. Transform the water sample into local space and
take the maximum signed plane distance (negative inside). Multiply by
uniform instance scale for metres in world space. This is a conservative
convex approximation. It fills concavities and underestimates exterior
distance at edges and corners. A plane normal at the maximum gives a
contact direction. No renderer, water solver or terrain format changes here.

With the imported cache present, `verify_cpu.py` builds the importer and
runs real scan checks in all four presets. Without it, the minimal CPU
build keeps its existing dependency set. The sheet uses software depth
testing, interpolated tangent frames and the cooked channels with a fixed
camera per row. It is an asset inspection, independent of in-engine lighting.

## Cluster geometry (WIND-30)

Use the imported rock directory as input. Each export needs a fresh output
directory. The example uses an existing `runs/` parent.

```sh
build/assets/bin/wind_import .cache/pbr/imported runs/rock-clusters --meshlets rock_07
ctest --test-dir build/assets -R '^assets\.meshlet' --output-on-failure
```

Configure again after the first nature cook to register the real scan test.
The exporter verifies the existing nature lock, all three levels and the
proxy. It reads back the new files before publishing the directory and
reports their counts and SHA-256 digests. The files are for inspection.
Renderer setup uses the same `build_clusters(rock.lod(level), mesh)` from
`meshlet.hpp` directly on the verified scan. The source and derived asset
pins remain unchanged.

Each `lodN.meshlets` file begins with ASCII `WM01` and three little-endian
UInt32 counts for vertices, indices and clusters. The following arrays use
48-byte corners, absolute UInt32 vertex indices and 40-byte cluster records.
Each record contains eight Float32 values (sphere XYZ and radius in local
metres, cone axis XYZ and cutoff), then two UInt32 values (first index and
index count). Each range covers at most 64 distinct vertices and 124
triangles. Equal positions with different UV, normal or tangent bytes
remain separate. Triangles keep their winding. The builder splits at
the median along the widest centroid or scaled face-normal axis. Original
triangle offsets break ties.

The cone uses geometric face normals. A cutoff of 1 disables rejection,
including directions spanning a hemisphere. Otherwise the cutoff bounds
the sine of the largest angle to the axis. For a perspective view use
`ray = center - eye` and reject only if
`dot(ray, axis) > cutoff * length(ray) + radius`. The radius covers the
offset to any point of a triangle. Transform both bounds by the same
rotation and positive uniform scale used for drawing, keeping the axis
unit length. A separate `build_rigid_clusters` entry point retains indexed
vertex IDs and isolates joint-local bounds. The CPU `robot_import` probe
checks the original unit-07 mesh and its joint assignments. Character
animation and character detail selection are unchanged.

The scan test exports every level twice, compares the full files, restores
the input triangle multiset byte for byte and independently checks the
spheres, cone angles and perspective rejection against six eye positions.
This tests the geometric bounds. Pixel coverage and LOD transitions require
the separate [render checks](rendercheck.md).

### Resident materials in the valley

The valley uses the six scan textures and three terrain sets from the
verified nature import. Each set has two independent 4096² images with full
mip chains. Binding 45 indexes sRGB albedo with linear roughness in alpha.
Binding 46 indexes linear tangent-space normals with AO in alpha. Both
arrays have 32 slots. All descriptors are populated, including safe views
for unused slots. A draw indexes a material record, then uses
`NonUniformResourceIndex` for both texture lookups. The renderer requires
Vulkan 1.2 descriptor indexing and sampled-image nonuniform indexing on
its Vulkan 1.3 device. No per-cluster descriptor allocation or rebinding
is needed.

Each scan has four material records. Bare stone retains its authored UVs.
Moss, scree and humus combine those UVs with a world-space triplanar
deposit from mossy rock, river pebbles or forest floor. Slope, surface
occlusion and wetness modulate the result. That gives 24 PBR materials
from nine distinct CC0 map sets. The original source files and their lock
remain unchanged.

`examples/valley/cliffs.json` places the centre of each scan proxy in
integer millimetres. Positive scale in thousandths and yaw about +Z
transform both geometry and bounds. All instances share the six immutable
three-level mesh libraries. The CLI export is useful for inspection.
The Vulkan upload builds the same clusters directly from the verified
corner streams and retains their buffers across unrelated scene edits.
Camera-independent LOD2 geometry supplies shadow casters, reflections
and the static GI surface grid. Terrain edits reuse the cliff contribution
while the arrangement and grid pitch match.
