# WIND-8 · unit-07 in the scene

The stopped editor defaults to **Kugel**. Choose **Roboter** before **Play**
or pass `--character robot`. Selection belongs to the preview and leaves
the command history and scene file unchanged. The robot uses the existing
`jolt-ball` placement as a spawn marker. Without one it looks for support
at the world origin. A scene without a walkable spawn reports an error.
While the robot is selected, the placement panel labels the shared spawn
marker **Start setzen** or **Start versetzen**. **Kugel** switches back to
ball controls even when that panel is open.

| Input during robot Play | Effect |
| --- | --- |
| W, A, S, D | Walk relative to the camera. Diagonals have the same maximum speed as forward movement. |
| Shift | Sprint while moving. |
| Space | Jump on press. Release before jumping again. |
| Right drag, wheel | Orbit and zoom. At rest an orbit from the front draws the robot's gaze. |
| Stopp | Return to the draft, camera, bridge and meadow from before Play. |
| F9 | Write the input history, joint state and a contact trace spanning up to 30 ticks on either side. Future ticks use released controls. |

The editor uses the same input path for SDL and native scripts. A script
can hold `{"event":"key_down","key":"w"}`, advance with `wait` and
release with `key_up`. Focus loss and GPU pause clear held keys.
Use `--fixed-camera` for a tripod view. The following camera sweeps a
201 mm sphere from the torso through the live colliders, ignoring the
robot itself. Each scripted layout frame records the camera and free
fraction. The crossing check requires an unobstructed path in every frame.

## Reproduce the crossing

From the repository root, complete [setup](dependencies.md) and build the
release preset with tests enabled. Choose fresh paths under `runs/`.
The verifier runs through the [native host observer](rendercheck.md#windowless-agent-tests)
when launched from a desktop. It passes no display connection to its children.

```sh
python3 -B scripts/verify_robot.py --out runs/robot
python3 -B scripts/check_robot_evidence.py runs/robot
```

The release target `robot-check` builds the required executables and runs
the full verifier in a new directory. Use `--preflight` on the Python command
for the short import, visibility, motion and layout checks
or `--visual` to skip the timed series. Only a full run with desktop
observations qualifies for a robot bundle. The following command records
just the crossing at two simulation ticks per video frame.

```sh
python3 -B scripts/headless_window.py --native --report runs/crossing-desktop.json -- \
  build/release/bin/wind_editor examples/robot/scene.json --headless \
  --character robot --grass --views examples/robot/film.json \
  --script examples/robot/events.json --height 1080 \
  --out runs/crossing --video runs/crossing/window.mp4
```

For an independent CPU replay of the captured controls, run
`build/release/bin/robot_tests . runs/crossing/gaze/report.json`.
The oracle uses the original terrain triangles, path splines, abutments
and the tessellated, beveled plank profile. It transforms all 18 points
of each sole, takes the smallest signed separation per foot and checks
loaded contacts against ±5 mm. Swinging feet may rise but cannot penetrate
the ground by more than 5 mm. The negative controls move only the collision
mesh by +50 and −50 mm. The input tape covers up to 36,000 ticks at 60 Hz.
For an F9 dump, pass its path as the second argument to the same test.
The test then restores the embedded runtime world, checks its revision and
compares the positions and rotations of all joints with the displayed pose.

The last orbit changes the camera azimuth with the robot stationary.
The check rotates the visor axis by the actual head quaternion and measures
its bearing relative to the camera before and after the orbit.

## Mechanics and asset contract

- The [specification](default-robot-spec.json) gives 14 positions in
  millimeters. Reflect the nine left joints across X to obtain 23 world
  pivots. The importer pins the manifest, verifies both inputs and reads
  210 rigid mesh nodes, 43,469 vertices, 44,482 indexed triangles and
  14 material slots. The glTF basis maps to engine meters as
  `(x, -z, y)`. The neutral bind pose is one meter high.
- The base GLB provides vertex normals, base color and metallic/roughness
  factors, three embedded maps and emissive cyan eyes. A linear texture
  packs the monochrome enamel and two roughness channels with nine mip
  levels. The source has no normal map. Runtime lighting adds a faint
  cyan visor backlight and amber inspection lights on the booms. The
  joint palette drives PCF shadows, the lake reflection and the main
  G-buffer. The robot has stable object ID 7. Use `--no-robot-lights`,
  `--no-robot-maps` and the rendercheck-only `--hide-robot` for controls.
- The 275 kg Jolt virtual character carries a kinematic collision capsule.
  Its vertical support impulse includes weight and landing momentum.
  Planted feet split the load by gait phase. Each loaded board receives
  the corresponding impulse at the contact point. The legs solve two
  rigid links and follow the deflected deck. Springs drive pelvis, torso,
  neck and antenna. Both jaws travel with the palm. The GLB pose study
  and equipment variants stay separate from the procedural controller.
- Only a loaded terrain foot presses the meadow. Each foot submits its
  own short 35 mm sweep with a 235 mm radius to the existing track field.
  The 256 × 256 grid covers 64 m at 250 mm per cell. The verification
  projects grass samples back into world space using linear depth, compares
  a strip behind the robot with a parallel control strip and repeats the
  same input tape with tracks disabled. The decoded H.264 frame must
  resemble the tracked strip more closely than the unmarked strip, with
  the HUD excluded. Stopp discards the preview field.

### Optional motion parameters

Pass `--movement-spec examples/robot/movement-spec.json` to either client.
Schema 1 accepts partial overrides. Omitted values keep their defaults.
Duplicate keys, unknown fields, invalid ranges and inconsistent gaits
fail before graphics initialization.

| Parameter | Default | Range |
| --- | ---: | ---: |
| `walk_m_s` | 1.04 | 0.4–1.6 |
| `sprint_m_s` | 2.25 | 1.2–3.2 |
| `acceleration_m_s2` | 4.8 | 1–16 |
| `walk_steps_hz` | 3.1 | 1.5–4.5 |
| `sprint_steps_hz` | 4.9 | 3–7 |
| `walk_lean_deg` | 6 | 0–14 |
| `sprint_lean_deg` | 18 | 4–26 |
| `antenna_hz` | 3.7 | 1–8 |

Sprint must be faster and lean farther forward. Speed divided by step
frequency gives a longer step in sprint, up to 0.54 m. The CPU report also
measures the distance between successive strikes of the same foot.

## Inspect the evidence

| Under the proof directory | What to check |
| --- | --- |
| `import.json`, `contacts.json`, `replay.json`, `repro.json` | Imported hierarchy, independent surface samples, step loads and F9 trace |
| `portrait/`, `look-left/`, `look-right/`, `gait/` | Full-resolution scene and HUD pairs, opposite gaze and counter-swing |
| `coat/`, `lake/`, `direct/` and their controls | Synchronized PBR buffers, robot shadow and isolated reflection |
| `film/after/`, `unmarked/after/`, `diff/trail/` | Matched RGB, depth, root buffers, heatmap and montage |
| `film/layout.json`, `film/events.jsonl`, `window.mp4` | Frame geometry, input receipts and 1080p30 review copy. `film/window.mp4` retains the direct recording. |
| `cycles/`, `feedback/`, `warm/`, `cold/` | Ten resets, independent CLI and editor edit, first changed HUD frame, decoded PNG and 30-sample timings |
| `gameplay/` | Separate sync-validated 600-tick traversals, then three alternating GTAO on/off pairs with 300 warmup and 1,800 measured frames per start |
| `desktop.json`, `commands.json`, `negative/` | X11 and KWin observations, binary pins, commands, exit codes and expected failures |

The timing route uses `--inputs examples/bridge/play.json` for the play
command and `--robot-route examples/robot/route.json` for the 600 controller
ticks. Its three laps have independent prebuilt simulations. Readbacks occur
outside the measured series. The allocation probe counts the steady ticks
and records a nonzero setup count. See the [budgets](fidelity-and-benchmarks.md).

Freeze with `python3 -B scripts/acceptance_bundle.py --label NAME --robot`.
An additional `--evidence DIR` under `runs/` must include the matching
`git-tree`. Give each reviewer the same manifest and external SHA-256.
Use `--handoff runs/bundles/NAME/bundle.json --sha256 PIN` to recompute the
measurements from the sealed files.
