# Outdoor material reference

Lock the [three poses](../../examples/pbr/views.json) and [placements](../../examples/pbr/scene.json)
at tick zero. The first shot looks across eight 188 mm spheres and a matte 18% card,
toward the weathered face of a meter-scale boulder. From left to right, the
dielectric and copper sets each step through 0.05, 0.25, 0.50 and 0.85 roughness.
The second camera inspects the contact and the third looks back into the sun.
The flat 64 m square has a 2.17 m ground texture repeat. The sun is 25 degrees
above the horizon in the horizontal direction (-0.8, -0.6).

Compare the first and third views to CPU Cycles path traces of the same inputs in AgX. Inspect
light-to-shadow detail, specular width, horizon falloff, the contact underneath
the scan, and the absence of dark sky fringes. Move only the rock at fixed time,
match client and capture pixels, and reject a broken asset and a broken shader.
The 30-process P95 limit is 2 s including three 960 by 540 views and all debug
planes. Keep measurements, raw PNG and EXR outputs, bundles and private
comparison images under ignored `runs/`. The only public images from this
scene are the three lossless [CC0-based WebPs](../../reports/wind-2/README.md).

## Asset and camera contract

[Powered by Poly Haven](https://polyhaven.com/our-api) —
[Boulder 01](https://polyhaven.com/a/boulder_01) and
[Stony Dirt Path](https://polyhaven.com/a/stony_dirt_path) under
[CC0](https://polyhaven.com/license). The [input manifest](../../assets/pbr/manifest.json)
pins the original glTF, external buffer and six 4096² JPEG maps. The
[derived lock](../../assets/pbr/package.lock.json) pins the manifest, mesh
and every mip chain. A new pin needs a reviewed recook and a rebuild.

The offline fastgltf importer supports this static, unskinned, single-node,
single-material, indexed triangle subset. It validates URI slots and buffer
ranges, then uses the verified in-memory bytes. Positions and normals rotate
from Y up to (x, −z, y), preserving meters and winding. MikkTSpace runs per
corner with V up for the OpenGL normal bake. The texture sample keeps the
original glTF coordinates. At one cusp the averaged tangent vanishes. The
importer recovers that corner from its triangle's signed UV derivative and
reports the count. All three corners must use the same
[tangent handedness](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#meshes-overview).
The build corrects two undefined zero rotations in a
marked generated copy of MikkTSpace. The pinned source remains unchanged.

The independent scan test reopens the cooked mesh and compares all 198,366
corners to the source accessors. The extent is 1.272136 × 1.830334 ×
1.003830 m. The reviewed unit is one static render asset, without skinning,
animation or a new physics collider. The importer publishes by atomic rename
only after successful readback.

Each material packs sRGB base color with linear roughness and an OpenGL
normal with linear occlusion. The base levels also round-trip through lossless
RGBA PNGs. Color mips average in linear light. The renderer verifies the
source manifest, cooked metadata, mesh and 13 levels of each texture.
Ground shading uses three projections of world position and a reoriented
normal gradient on the terrain mesh. The hero uses a 29° vertical field of
view, eye (0.62, −3.43, 0.82) m and target (−0.05, −0.06, 0.32) m.

## Lighting and checks

* A [Hillaire-style sky view](https://doi.org/10.1111/cgf.14050) integrates
  single scattering in a spherical atmosphere into a 384 × 128 FP16 table.
  The view integral has 32 segments, with 16 more per solar path. It uses
  Rayleigh and Cornette–Shanks Mie phase functions and ozone extinction.
  A separate 0.533° solar disk uses the attenuated beam. Nine real spherical
  harmonics integrate 2,048 sky directions with the clamped cosine kernel.
  A uniform lower hemisphere approximates diffuse ground return. This scope
  omits atmospheric multiple scattering and aerial perspective on distant meshes.
* Direct light uses GGX, correlated Smith masking and Schlick Fresnel.
  Roughness is perceptual, squared for the GGX width. Dielectric F0 is 0.04.
  Conductors have zero diffuse. The [white furnace integration](../../scripts/fit_ggx.py)
  reproduces the conductor energy-loss fit with NumPy 2. Smooth dielectric
  and metal lobes integrate 64 visible normals against sky and ground.
  Broad dielectric lobes use the cosine-convolved environment.
* Sun visibility uses a 2048² D32 map, geometric normal offset, bounded
  slope bias and 16 bilinear disk comparisons adjusted to the receiver plane.
  For back faces, flip both the geometric and mapped normals before shading.
  A receiver facing away from the sun has zero direct visibility even when
  the depth bias would otherwise let light through a thin sheet.
  The [GTAO](https://www.activision.com/cdn/research/Practical_Real_Time_Strategies_for_Accurate_Indirect_Occlusion_NEW%20VERSION_COLOR.pdf)
  pass reconstructs metric positions and integrates both horizons of five
  slices, eight distances per side up to 0.48 m. A 3 × 3 bilateral pass
  rejects depth and normal discontinuities. Background and partially covered
  edges keep full visibility. Occlusion affects indirect light. Retain the
  scan's fine material cavities separately from larger geometric occlusion.
* Direct and indirect buffers and composed scene radiance use RGBA16F.
  The analytic [AgX Base](https://github.com/EaryChow/AgX_LUT_Gen/blob/main/AgXBaseRec2020.py)
  maps linear Rec.709 through inset primaries and a sigmoid spanning
  −10 to +6.5 stops relative to 18% gray. It applies hue correction and the
  outset before the final sRGB transfer. The independent check applies
  [Blender's OCIO display transform](https://github.com/blender/blender/blob/main/release/datafiles/colormanagement/config.ocio)
  to the actual linear Vulkan pixels. This isolates display error from
  lighting and geometry differences.

The reference runner constructs the scene independently in Blender from the
original glTF, maps, placements and camera. A double-precision CPU integration
supplies sky and sun energy. Cycles uses a fixed seed, eight bounces, no
denoiser, AgX Base and a private device namespace. The reference keeps an EXR
and a display PNG for each camera, plus hashes of inputs and outputs.
Only the camera changes for the reverse view. The path trace includes
mutual reflections and indirect bounces that the real-time approximation
omits. Compare these separately from the isolated tone-mapping test.
