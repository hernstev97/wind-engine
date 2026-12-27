# WIND-3 landscape captures

All frames use the [locked cameras](../../examples/terrain/views.json) and
the outdoor calibration sun at 25° elevation and tick 0. The [scene](../../examples/terrain/hill_and_lake.json)
places the water at −660 mm. A [single 7,950 mm stroke](../../examples/terrain/raise_island.json)
raises the shared corner of all four chunks.

| Before, revision 8 | After, revision 9 |
| --- | --- |
| ![Visible editor before the edit](window-before.png) | ![Visible editor after the edit](window-after.png) |
| `fnv1a64:6d680bdefc48d6db` | `fnv1a64:7dc6ab0a4e3addea` |

These are unmodified X11 client captures. They have no role in scene
generation. The triplanar material and planar lake reflection share the FP16
daylight pipeline with the [outdoor calibration](../wind-2/README.md).
The hollow to the left of the lake remains dry. The local bundle
includes the close rock and shoreline frames in `proof/before/view-1/rgb.png`
and `proof/before/view-2/rgb.png`, alongside their debug and raw data.

## Reproduce the measurements

Build [release](../../README.md#run-the-foundation-on-linux) and close any
running editor. In a desktop session with the [capture prerequisites](../../docs/agents/rendercheck.md#verification),
run the following commands at the repository root using a fresh label.

```sh
python3 scripts/wind_doctor.py
python3 scripts/acceptance_bundle.py --terrain --label hill-lake-1
```

The command prints the manifest path and an external SHA-256 pin. Follow
[the review procedure](../../README.md#acceptance-and-review) to verify it.
Optional `--strace /path/to/strace` adds a CPU file-access audit. To include
additional test logs, save the output of `git write-tree` as `git-tree` in
their directory before testing, then pass `--evidence runs/my-test-logs`.
The directory must be outside `runs/bundles` and belong to that staged tree.

| Local evidence relative to the bundle | Measurement |
| --- | --- |
| `proof/feedback.json` | One guarded CLI edit to changed client pixels and to a newly decoded PNG. The second duration includes closing the window and releasing the GPU lock. |
| `proof/before`, `proof/after`, `proof/editor` | Original RGB, linear depth, IDs, material passes and per-view counters. |
| `proof/joins-before`, `proof/joins-after` | Fixed overhead and axial views of the intersection. |
| `proof/effects.json` | Water, wetness, reflection, projection, GTAO, PCF, sky, AgX, detail normal and specular controls. The cone compares three directions with XY-only sampling. |
| `proof/window.mp4`, `proof/clip.json` | Separate real-time playback with the same edit and sample times. |
| `proof/capture.json`, `proof/reloads.json`, `rebuild.json` | Thirty fresh captures, thirty displayed shore edits and thirty linked private C++ edits. P95 uses the 29th sorted duration. |

The capture benchmark measures three 960 × 540 views on a warm cache.
The later 1080p gameplay, vegetation and path editing gates remain separate.
