# Building unit-07

The [pivot spec](../../docs/agents/default-robot-spec.json) and the profiles in
[unit07_parts.py](unit07_parts.py) are the editable sources. All geometry, the
two-piece `07` inlay and three tileable 256 × 256 finish maps are generated
locally. There are no external meshes, fonts in the model, or image downloads.

## Rebuild and verify

Run from the repository root. The tested Linux setup uses system Blender 5.3.0
with the bundled glTF exporter 5.3.43, bubblewrap, Python 3.14 and NumPy 2.5.5.
The wrapper starts a factory background session with an isolated device tree,
no display or network and CPU Cycles. Set `THREADS` to change the default of 10.
The command stops if GPU device nodes are visible. It needs unprivileged user
namespaces and a system installation under `/usr`.

```sh
tools/blender/cpu.sh build_unit07.py --out runs/rebuilt
python3 -B tools/blender/verify_unit07.py runs/rebuilt/unit-07.glb
tools/blender/cpu.sh check_unit07_scene.py --out runs/rebuilt
cmp assets/characters/default-robot/unit-07.glb runs/rebuilt/unit-07.glb
python3 -B tools/blender/test_unit07.py -v
```

Omit `--out runs/rebuilt` to replace the files in
[assets/characters/default-robot](../../assets/characters/default-robot).
The generator stages the Blender scene, GLB and manifest in a temporary directory
and checks them before replacing any existing delivery. The renderer and
verifier default to the checked-in GLB. Keep its matching `.blend` and
`.manifest.json` next to it. Blender can serialize different internal IDs on
each save. The manifest hashes the exact source file for that build. Reopening
it and exporting again must produce the same GLB bytes in the tested environment.

The independent Khronos glTF check requires Node.js and the validator package.
The following commands install it only under the ignored `runs/` directory.

```sh
npm install --prefix runs/wind8/validation --ignore-scripts --no-audit --no-fund --save-exact gltf-validator@2.0.0-dev.3.10
python3 -B tools/blender/verify_unit07.py --khronos runs/wind8/validation/node_modules/gltf-validator
```

The GLB uses indexed triangles and embedded PNGs. It uses two optional
extensions, `KHR_materials_emissive_strength` and `KHR_animation_pointer`.
The latter animates the emissive RGB factor and emissive strength of the
shared nozzle lens. Multiply the two values for the linear emission.
The validator reports two informational notices about partial pointer
support. The asset checks also decode both channels directly and compare
the result to the reimported Blender material at 24 fps.
Mesh compression is disabled. Blender
packages without the optional MeshOptimizer bridge can print a diagnostic
during exporter initialization.

## Use the rig

The 14 authored pivots expand to 23 nodes with the nine right-side mirrors.
Each part is a rigid mesh leaf. All bind scales are one. Mirroring is baked
into the vertex data with corrected winding. Pose the named parent nodes
directly. The `rotation_axes` extras describe their local axes in Blender.
The glTF stores meters with +Y up. Map `(x, y, z)` to `(x, -z, y)` for the
engine, then multiply by 1,000 for comparison to the spec.

| Frame at 24 fps | Pose | Root lift | Left outer / inner jaw |
| ---: | --- | ---: | ---: |
| 1 | Neutral / GRIP | 0 mm | 0° / 0° |
| 20 | Reach | 0 mm | 0° / 0° |
| 36 | OPEN | 0 mm | −52° / +52° |
| 56 | THRUST | 0 mm | −147° / +147° |
| 74 | Hover | 220 mm | −147° / +147° |
| 96 | Reset | 0 mm | 0° / 0° |

The right hand reverses both signs. The jaws turn around local Y in Blender.
The shaft extends 6 mm into a hollow bearing. Its forward offset keeps
the hooks clear of the cuff. The
fixed hinges and full-length hooks give the folded tips a wider stance than
the stylized flight drawing. Both nozzles are dark in GRIP and OPEN. They
ignite after frame 44, reach full cyan emission at frame 56, hold through
frame 74 and switch off by frame 84. A reader without animation pointer
support still gets the rigid motion. Its lenses stay dark unless the engine
drives the `Ion core` material itself.

For a blink, scale `eye.L` and `eye.R` independently around their centered
origins on local Z in Blender, or local Y in glTF. The only animated
transforms are rigid rotations and root translation.

## What the tests cover

* [verify_unit07.py](verify_unit07.py) decodes the GLB directly, checks the
  binary layout, topology, winding, normals, texture bindings, handedness,
  dimensions, soles, pivot hierarchy, concentric jaw axles and caps, tracks,
  lens ignition, part list and manifest hashes.
  It rejects skinning, morphs, static scaling, invalid axes and floor penetration.
  Socket clearance is measured from the bore triangles to the rotating shaft's
  bounding cylinder. The floor check covers interpolated transforms between keys.
* The jaw test projects the actual vertices of every moving piece and every
  other rigid group onto candidate separating axes. A positive gap along one
  unit axis bounds every triangle in the two meshes. For the neutral wrist
  sweep, samples are one degree apart. Subtracting each moving mesh's maximum
  half-degree travel covers intermediate angles. The second test uses the
  transforms from all 96 exported frames. For each jaw and its own cuff a third
  check works in elbow space, bounding the deviation from a straight chord
  during glTF rotation interpolation across all 95 intervals. The reported gaps
  are conservative lower bounds and depend on the projection axes.
* [check_unit07_scene.py](check_unit07_scene.py) reopens and re-exports the
  packed source, imports the GLB and compares triangle intersections across
  different pivot groups with the bind pose. Axle and socket assemblies have
  intentional contacts. The test rejects newly intersecting pairs and checks
  every mesh has a contact in the assembly. It then calls
  [unit07_intervals.py](unit07_intervals.py) to check continuous surface
  separation over all 95 intervals for every cross-joint pair that was
  separate at bind. The interval bounds include a 25% margin on chord
  deviation. Any unresolved pair is subdivided down to individual triangles
  and shorter time intervals. A remaining uncertainty fails the test.
  These checks cover the supplied clip. They do not measure changes in
  existing socket overlaps or validate arbitrary future IK poses.

## CPU studio and motion proof

Pillow 13 with WebP support and DejaVu Sans Bold are used for sheet layout.
The optional movie requires FFmpeg with libx264.

```sh
tools/blender/cpu.sh render_unit07.py --views turnaround parts hands poses --out runs/unit-07 --density 1440 --samples 48
python3 -B tools/blender/sheets_unit07.py
THREADS=12 tools/blender/cpu.sh render_unit07.py --views clip --samples 10 --out runs/unit-07/motion
python3 -B tools/blender/clip_unit07.py
```

Each job reimports the binary asset. Orthographic cameras, area lights,
Khronos PBR Neutral, CPU denoising and CPU bloom are set in
[render_unit07.py](render_unit07.py). The exploded view separates groups by
translation. The close camera follows the palm without changing relative jaw
transforms. For the base model, the hover illustration adds light plumes in the studio.
The base GLB and its motion readback omit those plumes. The separate flight variant includes them.

The layout scripts check the GLB digest, engine, device, file list and each
capture digest before assembly. Pixel checks on the raw renders require
two visible glowing eyes and a cyan nozzle only in the THRUST hand view.
The three base sheets are WebP. The raw
captures, aligned reference comparison, gripper strip and two-loop 720p MP4
stay under `runs/unit-07/`. These are asset checks. Wind Engine integration,
Vulkan `rendercheck` and real-time frame budgets require separate runtime tests.

## Combat, flight and terraforming

[build_unit07_modes.py](build_unit07_modes.py) builds three complete, independent GLBs.
It checks them against the checked-in base manifest before replacing any outputs.
Combat and terraforming reserve space for equipment by reducing bevel subdivisions
and radial segments on selected body parts. The original 210 part names, parent nodes
and all joint offsets stay the same. Flight uses the full base geometry.

Run the following to make an isolated copy with all three editable Blender scenes.
The checked-in variants use the same generator without `--sources` or `--out`.
The [mode manifest](../../assets/characters/default-robot/modes/unit-07-modes.manifest.json)
covers the playable exports. The optional source copies remain local.

```sh
tools/blender/cpu.sh build_unit07_modes.py --out runs/rebuilt/modes --sources
python3 -B tools/blender/verify_unit07_modes.py --out runs/rebuilt/modes --khronos runs/wind8/validation/node_modules/gltf-validator
tools/blender/cpu.sh check_unit07_modes.py --out runs/rebuilt/modes --sources runs/rebuilt/modes
python3 -B tools/blender/test_unit07_modes.py -v
```

All clips run from frame 1 to 96 at 24 fps. For source frame `frame` sample
glTF at `(frame - 1) / 24` seconds. The 96 keys span 0 to 95/24 seconds,
including the material channels. Holding the final image for one frame
gives four seconds of video. Blender imports the first key at frame 0.
Root and the joints are already posed on load. Bind dimensions are defined by the
neutral asset. A variant's bounds include its equipment and any moving effects.

| Asset | Character-space attachments | Action markers |
| --- | --- | --- |
| Combat | `Emitter` on `Palm.R`, curved `Barrier` on `Palm.L`, 23 rigid `Armor.*` assemblies | Summon at 5, armor latches at 23–36, shell switch at 36, tools seat at 39 and 46, guard at 51, recoil at 56 and 70, check flank at 87 |
| Flight | Six translucent shells on each palm, tagged `effect=exhaust` | Brake at 25, countersteer at 64. Root at 220, 246, 220, 202 and 220 mm on frames 1, 24, 48, 72 and 96 |
| Terraforming | `Applicator` on `Palm.L`, front grip held by `Palm.R`, `Rotor` and `Supply` on `Applicator` | Brace at 25, ten pieces per frame from 27 to 38, lift after 46, inspect and nod |

### Combat

[Assembly sequence](../../assets/characters/default-robot/previews/assembly.webp) ·
[Mounts, offsets and timing](unit07_deployment.py) · [Animation](unit07_acting.py)

The [combat GLB](../../assets/characters/default-robot/modes/unit-07-combat.glb)
contains the entire change on a single rigid rig. The editable source and the
static glTF pose open at frame 51. Start playback at frame 1 in the source or
time zero in glTF to watch the assembly. The base GLB remains independent.

| Source frame | Action |
| --- | --- |
| 1–16 | The head leads the turn. The first plates appear at 5. The eyes blink at 9. |
| 17–22 | The 23 armor groups hang off the body. The starting offsets are 116–171 mm from the moving mounts. |
| 23–34 | The right boot lands first. The knees, thighs, chest and wings follow with a short rebound. Each side has its own timing. The optic moves out of suspension at 29. |
| 35–36 | [Blue emission](unit07_shift.py) covers the body, including the visor, antenna and joints. The eyes close at 35. The combat shell and the sloped eyes take over at 36. |
| 37–46 | The optic seats at 39. The body returns to its normal finishes by 43, with dark liners under the armor. The shield projector seats at 46. |
| 51–96 | The character aims, absorbs two pulses at 56 and 70, checks the flank and returns to guard. The leg solver keeps both soles planted. |

Ten transport covers give way to 56 combat meshes. Each cover and its replacement
ride the same `Armor.*` mount. The rest of the armor stays in place. The GLB
tags the two sets of nodes with `extras.shell` values `Transit` and `Combat`.
The emitter and barrier housings stay with the hands. `Emitter/Optic` and
`Barrier/Projector` follow separate 114 and 122 mm paths.

Enable alpha blending, `KHR_animation_pointer` and `KHR_materials_emissive_strength`.
Evaluate `baseColorFactor`, `emissiveFactor` and `emissiveStrength` together with
the rigid node tracks. Respect `STEP` interpolation on the two shells' RGBA
samplers. At `35/24` seconds the new shell becomes visible and the old one
disappears on the same tick, even at playback rates above 24 fps. Other samplers
use `LINEAR` with spherical interpolation for rotations. Use both faces of the
translucent shield and draw the luminous lattice over its clear base.

If material animation is unavailable, use the static guard pose. Playing only the
node tracks can leave equipment visible before it materializes and omit the flashes
and blinks.

### Flight and terraforming

Both flight grippers stay folded. The root moves 188 mm forward, then 73 mm
behind its starting point. The nozzles swivel to brake the dash. At each key,
the resultant of the two thrust directions follows acceleration minus gravity.
The plume layers use constant emission. Only the blink needs material animation.

Both palms keep the same relative grip as the character aims and lifts the tool.
For independent animation, keep the right palm aligned with the front handle.
Each grip center is at `(0, -71, -129.5)` mm in the palm's local Blender axes.
The bore points down 25° from frames 25 to 46. The hopper level drops 20 mm
along local Z over frames 27–39. Each pulse feeds six coarse and four fine
pieces through the barrel. The 120 rigid nodes tagged `effect=soil` follow
sampled trajectories at 9.81 m/s². They land on the floor or stack using
conservative bounding spheres. Small gaps between irregular surfaces are
expected. `Discharge` follows the aim until the shot and then holds steady
while the tool lifts. Detach the deposit before moving the entire character
in a game. The translucent dust is an effect with no solid contact surface.

The exports contain no input bindings, projectile simulation, terrain edits
or gameplay collision bodies. A game can replace the tagged effects with
its own emitters.

[verify_unit07_modes.py](verify_unit07_modes.py) reads the GLBs directly. It
checks the rig, material tracks, deployment schedule, projected guard proportions,
soles, grip clearances, thrust balance and spacing between soil pieces.
[check_unit07_modes.py](check_unit07_modes.py) compares Blender's imported
transforms and material values against the independent decode. It also checks
the shell switch between keys, the attachment of each visible shell to a shared
anchor, the 25 seat clearances and triangle intersections at every frame. The continuous test also checks the
swept paths of the armor and soil against other rigid parts, allowing only
the original cross-joint contacts. The optional `--sources` check reopens
all three scenes and compares their re-exported GLB bytes.

### Mode previews

The first four commands rebuild the two checked-in previews. The remaining
commands make angle studies and a silent 12-second video in `runs/unit-07/modes/`.
All views use the imported GLBs. Each close view has a lens fitted to that
pose. The assembly and motion studies keep one perspective camera per mode.
Two studio spotlights follow the flight nozzles for cyan spill on the floor.
The orthographic views omit these lights. The floor, studio lights and
cameras stay out of the GLBs. Pass `--resume` to reuse completed, hash-checked
frames with matching input GLB, cameras, scripts, Blender version and quality.

```sh
tools/blender/cpu.sh render_unit07_modes.py --view hero --samples 80 --density 1170
python3 -B tools/blender/sheets_unit07_modes.py
tools/blender/cpu.sh render_unit07_modes.py --view assembly --samples 56 --density 790
python3 -B tools/blender/sheets_unit07_modes.py --view assembly
tools/blender/cpu.sh render_unit07_modes.py --view angles --samples 24 --density 444
python3 -B tools/blender/sheets_unit07_modes.py --view angles
tools/blender/cpu.sh render_unit07_modes.py --view clip --samples 24 --density 590
python3 -B tools/blender/sheets_unit07_modes.py --view clip
```
