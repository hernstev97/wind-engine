# WIND-1 reference lock

![Composition study](calibration.svg)

This drawing defines the composition and palette before implementation. It is
a reference, never an input texture or a substitute for a GPU capture.

At tick 0 the hero view frames an ivory three-blade turbine with vermilion
tips, hub at 2.22 m, radius 1.65 m, first blade 15° clockwise from vertical.
A stepped round plinth and two separated survey markers stand on a dark,
triplanar metric ground grid. Light comes from the upper left. Check the
front three-quarter silhouette, opposite-side parallax and overhead depth
ordering against the three fixed poses in
[`views.json`](../../examples/calibration/views.json). The first eye is
(4.8, −9.6, 4.35) m, approximately 11 m from the target. Z is up.

The initial 34° opposite-side study clipped the near marker's foot. The
verification pose widens that lens to 38°, preserving the eye and target.

Use the [calibration scene](../../examples/calibration/scene.json) at 60 ticks/s.
The moving assembly must displace its tips and change **visible ID pixels**.
Stopping freezes motion. Require matching frames across window and offscreen,
non-flat metric depth, distinct IDs, clean sync validation, and all three
960 × 540 views with debug outputs in under 2 s P95 across 30 warm starts.
This fixture checks the foundational pass. The full landscape, atmosphere,
grass and gameplay budgets have separate milestones.
