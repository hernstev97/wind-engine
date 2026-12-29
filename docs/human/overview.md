# Wind Engine

Wind Engine is a C++20 engine for building and testing small 3D worlds on Linux.
At `0ad1066`, you can shape a hillside in the editor, roll a ball down it,
dig a basin across its path and replay the experiment. You can also edit
the world from a terminal with no graphics driver.

## Rocks and water scenes

All visual look-development and water test scenes must use the
[4K CC0 nature library](../agents/nature-assets.md). Choose a scanned rock
and a real riverbed or bank material. Coarse heightfield blocks only belong
in physics tests or debug views. The CPU contact sheet shows all six rocks
at three detail levels and the four ground and wall materials.

## Try the editor

After the [graphics build](../../README.md#run-the-foundation-on-linux),
install the [scanned materials](../agents/nature-assets.md) and close any other
Wind graphics client. Run `build/release/bin/wind_editor` to open **Showcase**.
The top row switches between the falls, the rapids, the rock valley, the
diving pool and the editable meadow. Hold the right mouse button to look
around, move with WASD, descend with Q and climb with E. Hold Shift to speed
up. Try camera 3 at the falls or pool for a view up through the surface.
Press H to hide or restore the interface. In **Play**, click the scene to
capture the mouse and press Esc to release it. **Stopp** returns to the
previous view. **Stromschnellen** is a free-flight scene.

For a separate project, open a scene file directly. **Save writes to the
open file.** Start with a new copy so you can keep the original for comparison.

```sh
mkdir -p runs
work=$(mktemp -d runs/editor-XXXXXXXX)
cp examples/editor/scene.json "$work/scene.json"
build/release/bin/wind_editor "$work/scene.json" --height 720 --ipc "$work/editor.sock"
```

The editor renders at the window’s pixel size up to 4K. Add `--quality fast`
to reduce GPU work while editing, or `--quality native` for the default.
When you pan across the meadow, the renderer combines successive frames
to steady the blades and shadow edges. Add `--no-taa` to compare the same
walk without temporal smoothing. A single capture starts with a clean image.

For a 3840 × 2160 still without opening a window, run the following command
and open `runs/robot-4k/view-0/rgb.png`.

```sh
build/release/bin/rendercheck capture examples/robot/scene.json --character robot --grass \
  --quality 4k --views examples/robot/views.json --out runs/robot-4k
```

1. Select **Gelände → Heben** and drag a short ridge just downhill of the
   ball. Release the mouse to commit the whole stroke.
2. Press **Play** and watch the Jolt ball for five seconds. **Stopp**
   returns you to the draft and its camera.
3. Use **See → Mulde** to dig a basin across the first route. Play again,
   stop, then press **Ctrl+Z** to recover the first route. **Ctrl+Y**
   restores the basin. **See → Pegel** changes only its water level.

[Editor v1 (WIND-4)](../../reports/wind-4/README.md) shares undo history
with commands sent over the optional local socket. It reloads scenes,
shaders and supported static assets live. **GPU pausieren** releases the GPU
in one click and leaves the controls available over a still image.
The [1080p ball benchmark](status.md#editor-v1) averaged 457 FPS with GTAO.

## Try a lake edit

From the repository root, follow the [Linux setup](../../README.md#run-the-foundation-on-linux)
through the CPU build. These commands leave the example world intact.

```sh
mkdir -p runs/lake
tool=build/cpu-only/bin/worldctl
"$tool" apply examples/world/empty.json --command examples/world/lake.json --out runs/lake/scene.json
"$tool" inspect runs/lake/scene.json --id lake-01
```

The [command](../../examples/world/lake.json) describes a basin with a radius
of 7,000 mm and a water level 400 mm below the original ground. The first
command saves a new world. The second reads back the edit by its permanent ID.
Both report a `world_hash` so you can check which state you are inspecting.
The [world guide](../agents/world-data.md) continues with undo, redo and replay.

## What happens to an edit

1. **The world records it.** A complete stroke or placement is one transaction.
   Invalid input leaves the last accepted world intact. The saved history keeps
   undo and redo available after a reload.
2. **The terrain changes locally.** The 64 m square is split into four chunks.
   The world rebuilds affected meshes and publishes a read-only snapshot.
   A path or prop can find its footing by intersecting the actual triangles.
3. **The simulation runs on the CPU.** Jolt steps at 60 ticks per second.
   Separate models calculate wind, tracks that recover over time and the load
   that breaks a bridge plank. You can test them without a graphics driver.
4. **The renderer reads a snapshot.** The window and the capture tool use the
   same Vulkan scene passes. The [outdoor comparison](../../reports/wind-2/README.md)
   shows how a scanned rock, material samples and their shadows compare with
   a separate Blender Cycles rendering.

## Try the robot

The [base model of unit-07](default-robot.md) can [cross the bridge](status.md#walking-across-the-bridge).
Walk through the meadow, look back at the footprints, then watch the planks
bend over the refracting lake. The [roadmap](roadmap.md) lists the remaining
phase goals.

## Watch a wave cross a rock

Run the [offscreen water example](../agents/rendercheck.md#local-overwash-wind-16)
and compare the `view-0/rgb.png` pictures in `before`, `crest`, `exposed`
and `late`. A wave crosses the low shelf on the right. Once the water
recedes, the shelf is still dark and glossy. The tip stays dry. The
magnified `loupe_sheet.png` shows the same patch as it dries. Darker grey
in the roughness channel means a smoother reflection. This example uses a
closed basin. Lakes in the editor still use their original level and mirror.

## Watch a wave cross a rock

Run this after the graphics build to save three views without opening a window.

```sh
build/release/bin/rendercheck overwash --headless views runs/rock-wave --water-particles 250k --water-aa taa
```

Open `runs/rock-wave/views/view-0/rgb.png`. The wave divides around the
stone, crosses its low shoulder and leaves a dark film that fades as it
dries. Choose `64k`, `128k` or `250k` to change the number of moving
water particles. The experiment covers a fixed area around the rock.
The [full check](../agents/rendercheck.md#particle-overwash-wind-24)
also records flow arrows, close-ups and the dry summit test.

## Walk through the pond

During Play, watch the reflection of a tree as the robot steps into
shallow water. A fast footfall throws drops above the surface. The
ripples travel past the trunk while the distant bank stays still.
A loose plank follows the current and leaves a wake.

For a [windowless comparison](../agents/rendercheck.md#wading-and-current-wind-17),
run `build/release/bin/rendercheck wading --headless proof runs/ford`.
Compare `flat/view-0/rgb.png` and `rings/view-0/rgb.png` under that
directory. The robot appears in `boots-65/view-0/rgb.png`.

## Watch a stream split around rocks

Run `build/release/bin/rendercheck rapids --headless views runs/rapids`.
Open `runs/rapids/main/view-1/rgb.png` for the wake behind the rocks and
`view-2/rgb.png` for the waterfall. The stream follows the shape of the
bed. Foam moves downstream and fades. Suspended sediment changes how
clearly you can see the gravel below it. The [full comparison](../agents/rendercheck.md#rapids-and-cascades-wind-18)
includes an eight-second film and controls for each effect.
