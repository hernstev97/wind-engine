# unit-07

The base robot is playable in the [editor](status.md#walking-across-the-bridge).
Its 275 kg Jolt character drives a mechanical rig with a planted stance,
two-link legs, a sprung torso and a swaying antenna. The authored GLB animation
remains available as a pose study. See the [runtime guide](../agents/robot.md)
for the controls, motion parameters and contact checks.

## Asset

Open the [Blender source](../../assets/characters/default-robot/unit-07.blend) or load the
[binary glTF](../../assets/characters/default-robot/unit-07.glb). The
[manifest](../../assets/characters/default-robot/unit-07.manifest.json) lists the hashes, dimensions,
part attachments and pivots. The [build guide](../../tools/blender/README.md) covers regeneration
and CPU-only verification.

![Four studio views of unit-07](../../assets/characters/default-robot/previews/turnaround.webp)

See the [exploded assemblies and jaw sequence](../../assets/characters/default-robot/previews/parts.webp)
and the [six poses from the exported animation](../../assets/characters/default-robot/previews/poses.webp).

## Equipped modes

![Combat, flight and terraforming](../../assets/characters/default-robot/previews/modes.webp)

Each download contains the full character, its equipment and one 96-frame action at 24 fps.
Use the base model for the neutral bind pose and the transition between grip and thrust.
The [mode manifest](../../assets/characters/default-robot/modes/unit-07-modes.manifest.json)
lists the hashes, attachment points, parts and animation bounds.

| Mode | Action |
| --- | --- |
| [Combat](../../assets/characters/default-robot/modes/unit-07-combat.glb) | Blue armor plates approach the robot in 23 groups. A blue flash covers the entire character as the combat shell closes. The eyes narrow, the left shield lights up and the right emitter fires twice. |
| [Flight](../../assets/characters/default-robot/modes/unit-07-flight.glb) | Both grippers stay folded at ±147°. The character dashes forward, angles both thrusters to brake and settles back into a hover. |
| [Terraforming](../../assets/characters/default-robot/modes/unit-07-terraforming.glb) | The character aims the applicator 25° down, dispenses 120 rigid soil pieces, then lifts the tool and inspects the mound. |

![Combat mode from the initial stance to the first pulse](../../assets/characters/default-robot/previews/assembly.webp)

The combat model contains both stages on the same rigid rig. It opens in the
equipped guard pose. Play the action from frame 1 in Blender or time zero in glTF.
On frames 35 and 36 the whole character glows blue. The smaller covers give way to
the final armor at frame 36. The color fades by frame 43, and the shield seats
at frame 46. For the complete effect use a player with `KHR_animation_pointer`,
`KHR_materials_emissive_strength`, alpha blending and stepped material keyframes.
The [build guide](../../tools/blender/README.md#combat) lists the material channels and timing.

These are animated assets. Input handling, damage, shield physics and changes
to the terrain belong to the game. The soil burst is a single action. Replay it from the start
to reload the tool.

## Design Highlights

* **Working height:** `1,000 mm` (`1.0 m`) from ground soles (`Z = 0`) to the top of the orange shoulder booms.
* **100% rigid mechanical parts:** Zero soft skin deformation. Every segment (pelvis, chest, head, leaf antenna, rear yoke mount, orange booms, elbows, rotating palms, dual gripper jaws, hips, knees, ankles) pivots around an exact mechanical center.
* **Expressive without facial muscles:** Personality comes from head tilt, glowing cyan visor eyes, the offset orange head stripe, the pivoting leaf antenna, and body suspension.
* **Multi-mode hands:** The two-finger grippers transition smoothly from `GRIP` to `OPEN` (`52°`) to `THRUST` (`±147°` folded back to expose palm flight nozzles).

## Concept Sheets

### Neutral Turnaround (Front / Side / Back)
![Neutral Turnaround](../../assets/concepts/default-robot/neutral-turnaround.webp)

### Rigid Parts & Gripper-to-Thrust Mechanism
![Rigid Parts](../../assets/concepts/default-robot/rigid-parts.webp)

### Action Concepts (Transport, Terraforming, Combat, Flight)
![Action Poses](../../assets/concepts/default-robot/action-poses.webp)

## Technical Reference for Modeling & Code

Exact millimeter pivot coordinates, parent hierarchy, local rotation axes, and 24-FPS reference motion poses are stored in machine-readable format in [docs/agents/default-robot-spec.json](../agents/default-robot-spec.json).
