# Default Robot Character (Working Designation: Unit 07)

*Final character name TBD.*

Wind Engine ships with its own built-in default character — similar in role to Unreal's mannequin, but designed specifically for **rigid mechanical animation and procedural IK** with zero human motion-capture dependencies.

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
