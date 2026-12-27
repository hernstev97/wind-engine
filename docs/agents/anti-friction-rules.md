# The 12 Anti-Friction Rules

Derived from empirical agent-workflow audits across real 3D production runs. Every task in Wind Engine obeys these rules:

1. **One visible goal per task.** Before visual work, check the reference time of day and sun angle against the target. Freeze the image, camera angle and gameplay distance.
2. **Max two independent review rounds.** Round 2 checks only blockers from Round 1. Unresolved severe defects stop handoff with commit hash and minimal repro.
3. **Exclusive GPU lock.** One GPU process per machine. Any competing GPU job fails within `2 s` with `GPU_BUSY` (exit `5`).
4. **Right-sized build tier.** Private function edits must never trigger asset recooks or shader rebuilds. Log binary and content hashes on every test run.
5. **Early blind visual check.** Capture a short clip of the critical action early — before running full benchmark matrices or packaging.
6. **Sub-10-second visual feedback (target `< 2 s`).** Stale images never pass; every capture verifies a changed content hash.
7. **Read-back verification on every asset import.** Verify meter scale, Z-up axes, joint hierarchy, material slots, and collision geometry from the imported runtime asset.
8. **Instant deterministic failure repro (`F9`).** Dump inputs, cameras, tick, and peak contact error (`±30 ticks`) so CPU repro runs in `< 5 s`.
9. **Fail fast on first VRAM allocation failure.** Never run a benchmark series after an OOM warning; abort immediately with exit `4`.
10. **Never benchmark an inactive effect.** Count active rendered/animated IDs and physical displacement before trusting FPS numbers; run 3 separate alternating A/B starts without capture overhead.
11. **Clean-directory reproducibility.** A fresh checkout plus asset manifest must build, load, save, and restart with identical heights, colliders, IDs, and world hashes.
12. **Free-sight & live-collision camera checks.** Automated camera paths must run with active gameplay colliders and a `20 cm` camera clearance check so foliage or geometry never hides the subject.

## End-to-end proof for every visible thread

1. Make one clearly recognizable edit to the feature under review. Hold the camera and tick fixed. Show the old and new scene revisions and check that CLI, editor and capture agree on the new revision. Measure the actual decoded pixel or geometry difference in the affected area. A filename, timestamp or hash alone cannot pass.
2. Isolate each new effect with a matched on/off pair and active counters. Check its local contribution with `scripts/inspect_diff.py` and run a counterexample that must fail, such as a stale or disabled capture. Keep the raw diagnostics.
3. Start one monotonic clock immediately before the edit. Report `e2e_change_to_window_ms` at the first changed client pixels and `e2e_change_to_png_ms` through independent decode and confirmation of the changed PNG. Include any build, reload and launch time in the path. Keep both readings separate from rebuild and capture P95.
4. Freeze the evidence with `scripts/acceptance_bundle.py` before review. Both Neon reviewers (architecture and visual) must verify the **same** `bundle.json` against the **same externally supplied SHA-256** and use its Git tree and files. Stop on mismatch. After a fix, use a fresh label and `--compare`. Give both reviewers the new pin and diff for the blocker recheck.

For CPU changes, run `scripts/verify_cpu.py` and inspect simulation changes with
`scripts/wind_sim_probe.py` before requesting review. These [offline diagnostics](fidelity-and-benchmarks.md#offline-diagnostics)
establish CPU behaviour only. Visible changes still require the capture evidence above.
