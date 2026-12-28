# The 12 Anti-Friction Rules

Derived from empirical agent-workflow audits across real 3D production runs. Every task in Wind Engine obeys these rules:

1. **One visible goal per task.** Before visual work, check the reference time of day and sun angle against the target. Freeze the image, camera angle and gameplay distance.
2. **Max two independent review rounds.** Round 2 checks only blockers from Round 1. Unresolved severe defects stop handoff with commit hash and minimal repro.
3. **Exclusive GPU lock.** One GPU process per machine. Any competing GPU job fails within `2 s` with `GPU_BUSY` (exit `5`).
4. **Right-sized build tier.** Private function edits must never trigger asset recooks or shader rebuilds. Log binary and content hashes on every test run.
5. **Early blind visual check.** Capture a short clip of the critical action. Pass the [30-second visual preflight](#30-second-visual-preflight) before any large GPU run or review package.
6. **Sub-10-second visual feedback (target `< 2 s`).** Stale images never pass; every capture verifies a changed content hash.
7. **Read-back verification on every asset import.** Verify meter scale, Z-up axes, joint hierarchy, material slots, and collision geometry from the imported runtime asset.
8. **Instant deterministic failure repro (`F9`).** Dump inputs, cameras, tick, and peak contact error (`±30 ticks`) so CPU repro runs in `< 5 s`.
9. **Fail fast on first VRAM allocation failure.** Never run a benchmark series after an OOM warning; abort immediately with exit `4`.
10. **Never benchmark an inactive effect.** Count active rendered/animated IDs and physical displacement before trusting FPS numbers; run 3 separate alternating A/B starts without capture overhead.
11. **Clean-directory reproducibility.** A fresh checkout plus asset manifest must build, load, save, and restart with identical heights, colliders, IDs, and world hashes.
12. **Free-sight & live-collision camera checks.** Automated camera paths must run with active gameplay colliders and a `20 cm` camera clearance check so foliage or geometry never hides the subject.

## Windowless agent tests

**Never open a test window on the user’s desktop.** All automated editor runs
use `wind_editor --headless`. Only a test of the actual SDL3 swapchain may use
`scripts/headless_window.py`, which starts `gamescope --backend headless`
with private display sockets inside bubblewrap. If isolation is unavailable,
stop the test. Avoid host desktop capture, focus changes, visible fallback
or a temporary visible launch.
`--visible` on the interactive verification scripts is for explicit human
debugging only. The rule applies to preflights, clips, benchmarks, bundles,
resumed runs and work in progress.

Follow the [headless editor contract](rendercheck.md#windowless-agent-tests).
Preserve the host window audit, input receipts, layout and direct PNG or MP4.
For a native run the historical `e2e_change_to_window_ms` field ends at the
first changed post-ImGui offscreen pixels. Measure the independently decoded
PNG separately. For a swapchain run it ends at the changed private X11 client.

## One-command visual inspection

After the release build, run from the repository root with NumPy and Pillow.
Use a fresh destination or omit `--out` for a timestamped run.

```sh
python3 scripts/wind_eyes.py examples/robot/scene.json --grass --character robot --out runs/eyes
python3 -B scripts/test_wind_eyes.py
python3 -B scripts/test_headless_window.py
```

The first command runs eight sequential offscreen `rendercheck` captures
under the engine GPU lock. Add `--validate` for synchronization validation.
Only one triple of raw buffers is kept at a time. On a desktop, inspect
`desktop.json` for the actual observers, samples and zero new windows.
KWin task rows and X11 clients are attributed by PID, executable
(`wind_editor`, `rendercheck*`) or test process group/direct parent. Captions
and startup entries cannot trigger an abort. A client without a usable PID
cannot be attributed. A run without a host display provides no desktop proof.

- `adversarial_orbit.png` and `adversarial.json` use fixed world coordinates
  for the robot landscape, including a horizontal view 5 mm above lake level.
  Other worlds may miss these targets. Black means all RGB8 channels ≤ 12.
  Alerts flag ≥ 50% black pixels or ≥ 10% black sky when sky covers ≥ 1%.
  The underwater probe counts sky through water using the pre-water ID mask.
  No sky yields JSON null. Findings are diagnostic and do not change exit 0.
- `loupe_sheet.png` enlarges original 144 × 96 crops at 4× with nearest
  neighbours. Lower ID boundaries, depth gaps and the shadow pass locate
  candidate edges. Missing edges are marked. The JSON gives source boxes
  with exclusive right and bottom bounds. These are visual contact hints.
- `xray_sheet.png` uses slide frame 1 for all six channels. Depth is linear
  in metres up to the farthest visible sample. Add `--reference image.png`
  for a separate, aspect-preserving strip.
- `shimmer_map.png` and `shimmer.json` use 16 frames at tick 0 with a 1 mm
  lateral step. For each pixel and RGB channel, a sign reversal contributes
  the smaller of the two consecutive absolute differences. Average the
  channel maximum over 14 triples. Blue is stable and red starts at 8.
  The repeated fraction counts pixels with ≥ 3 reversals of ≥ 4 levels.
  Fine moving textures can also score highly. Inspect flagged regions in context.

## CPU iteration

Use the [module map](module-map.md#add-a-cpu-module) to register new modules
in their own directories. Reconfigure after changing the build graph. CMake
writes `wind_modules.json` in the build directory. Never edit it by hand.
CPU workers must skip the doctor, live acceptance tests and bundle creation
or resumption. Offline verification, comparison and handoff read saved files.

After [CPU setup](dependencies.md), use a small check while editing.

```sh
cmake --preset cpu-only
python3 scripts/tidy.py clang-tidy build/cpu-only --cpu-only --changed origin/main -j 4
python3 scripts/tidy.py clang-tidy build/cpu-only --files engine/world_core/src/terrain.cpp
```

`--changed` compares the working tree with the merge base of HEAD and the
named commit. It includes staged and untracked files and ignores changes
that exist only upstream. A header edit triggers a fresh compiler dependency scan
of the selected scope. The five slowest units are ranked by `wall_ms` (`ms`
remains an alias). Each row also reports `cpu_ms` from that child's user and
system time. A large gap can reflect scheduling or I/O waits. An empty diff
can select zero units. A bad revision,
missing input or failed include scan is an error. On a mixed database,
`--cpu-only` skips full-build targets. With no filters, tidy checks every
project translation unit in that database.

Before review, run `python3 scripts/verify_cpu.py` without any file filter.
It builds `cpu-only`, `debug-asan`, `debug-tsan` and `release` with graphics
off. It runs CTest, the native probe, the active and decay budgets, format,
full CPU tidy and privacy checks. Inspect `runs/verify_cpu.json` for commands,
exit codes, target counts, `presets.*.tool_tests` and `hygiene.tidy.slowest`.
For simulation changes,
also inspect the [offline charts](fidelity-and-benchmarks.md#offline-diagnostics).

## 30-second visual preflight

**Before a 30-run benchmark, a longer GPU series or review packaging, run
the applicable checks on a saved pilot capture.** Allow 30 seconds for the
offline check. Stop on failure, missing data or timeout. Fix the camera,
effect or layout, then check a new pilot. Keep the JSON output with the run.
This step needs Python, NumPy and Pillow. It opens no window or GPU device.

Use the ID from the pilot report, including bit 31 for moving parts. Pick
the minimum visible area and required views before testing. For example,
these commands use the [editor ball](../../examples/editor/scene.json) at
tick 300 and the middle camera hint of a 960 × 540 client.

```sh
design=runs/wind4/editor/design
before="$design/bank.scene-tick300"
after="$design/basin.scene-tick300"
id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["ball_id"])' "$before/report.json")
python3 scripts/preflight_visual.py "$before" --require-id "$id" --min-pixels 500
python3 scripts/preflight_visual.py --before "$before" --after "$after" \
  --require-id "$id" --min-pixels 500 --motion --min-changed 100
python3 scripts/preflight_visual.py "$design/camera-saved.png" \
  --check-panel-clip '{"box":[135,197,228,215],"threshold":110,"min_ink":75,"min_width":62,"margin":6}'
```

- **Visibility.** Check all `view-N` directories by default. Repeat `--view N`
  for a subset. A flat capture also works. The checker reads little-endian
  UInt32 IDs and validates optional Float32 depth against the background
  mask. ID 0 is background. Every selected view on both sides must pass.
- **Changes.** Use matching `camera_pose` values and dimensions in both
  reports. For an edit, keep the tick fixed. For motion, choose the two
  ticks explicitly when capturing. `--require-id` restricts the comparison
  to the union of the two target masks. `--box '[x0,y0,x1,y1]'` narrows
  the region further. The default counts changed RGB pixels, including
  shading edits. `--motion` also requires a different ID or a depth change
  over 0.1 mm at the same pixels. A re-encoded still must fail.
- **Text.** Use an actual UI screenshot. The pre-overlay swapchain image
  omits labels. Repeat `--check-panel-clip` for each label. Pass JSON inline
  or by file. Boxes use top-left coordinates with exclusive right and bottom
  edges. End the box at the panel's inner right edge, excluding its border.
  The checker requires enough ink, a minimum span and a clear right margin.
  Set `"dark":true` for dark text on a light panel. This measures ink geometry
  only. Check spelling and meaning in the visual review.

Exit 0 passes, 2 rejects invalid inputs and 3 reports a missed gate. The
preflight complements the active counters, validation, timing and independent
review below.

## Resume and handoff

Only a graphics worker may run `--label`. Stage all changes first. Start
with a fresh label, then repeat the command with `--resume` after an
interruption. Keep the same scene and optional evidence layout.

```sh
python3 scripts/acceptance_bundle.py --label lake-1 --terrain
# Only after an interrupted run
python3 scripts/acceptance_bundle.py --label lake-1 --terrain --resume
```

The incremental release build runs before cache lookup. The private
`runs/bundles/.lake-1.phases.json` journal records each `phase_key`,
`inputs_sha256`, `binaries_sha256`, `exit_code` and artifact hashes.
Only exit 0 with matching inputs, tools and every output can be reused.
An interrupted phase runs again from its start. The capture or PBR collector
and the 30-edit CPU rebuild are separate phases. New collectors should
declare their own inputs, tools and disjoint output paths in
[`Phases.run`](../../scripts/acceptance_bundle.py). Never execute commands
from the journal.

The final read-only bundle records HEAD, its committed tree, the exported
index tree and completed phases. `files` binds every artifact to its SHA-256.
Use a new label after a fix. Verify the external pin before copying the
Markdown block into a review.

```sh
bundle=runs/bundles/lake-1/bundle.json
python3 scripts/acceptance_bundle.py --verify "$bundle" --sha256 "$REVIEW_SHA256"
python3 scripts/acceptance_bundle.py --handoff "$bundle" --sha256 "$REVIEW_SHA256"
python3 scripts/acceptance_bundle.py --compare "$bundle" runs/bundles/lake-2/bundle.json
```

The handoff distinguishes a staged tree from the base commit and counts
verified negative controls, rebuild tests and recorded CTest cases. For
legacy snapshots without a recorded HEAD it checks `evidence/commit` against
the tree or requires a unique matching local commit. Verification and
comparison of those snapshots still work without Git history.

## End-to-end proof for every visible thread

1. Make one clearly recognizable edit to the feature under review. Hold the camera and tick fixed. Show the old and new scene revisions and check that CLI, editor and capture agree on the new revision. Measure the actual decoded pixel or geometry difference in the affected area. A filename, timestamp or hash alone cannot pass.
2. Isolate each new effect with a matched on/off pair and active counters. Check its local contribution with `scripts/inspect_diff.py` and run a counterexample that must fail, such as a stale or disabled capture. Keep the raw diagnostics.
3. Start one monotonic clock immediately before the edit. Report `e2e_change_to_window_ms` at the first changed client pixels and `e2e_change_to_png_ms` through independent decode and confirmation of the changed PNG. Include any build, reload and launch time in the path. Keep both readings separate from rebuild and capture P95.
4. Freeze the evidence with `scripts/acceptance_bundle.py` before review. Both Neon reviewers (architecture and visual) must verify the **same** `bundle.json` against the **same externally supplied SHA-256** and use its Git tree and files. Stop on mismatch. After a fix, use a fresh label and `--compare`. Give both reviewers the new pin and diff for the blocker recheck.

CPU tests establish simulation behavior only. Visible changes still require
the capture evidence above.
