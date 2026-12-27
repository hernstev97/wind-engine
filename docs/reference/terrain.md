# WIND-3 reference lock

![Overview composition study](terrain.svg)

The diagram fixes the composition and relative palette before implementation.
It is an original sketch, excluded from all build inputs. Use [the three
poses](../../examples/terrain/views.json) at tick 0. For the integrated
daylight comparison use the [outdoor calibration](pbr.md) sun at 25°
elevation, with horizontal direction (−0.8, −0.6). This supersedes the
original sketch light (−0.74, −0.55, 1). The first view looks across the four-way junction
from about 25 m away. Frame a high broken rock face on the left, a teal
pool over the origin with a continuous dark margin, a dry hollow to its west, and an operating
survey rotor on the right. The second view examines rock grain from about
5 m. The third looks across the near bank from about 6.5 m.

Lift the submerged junction into a visible island with one stroke. Keep the
views, lighting, playback time and rotor fixed across this comparison.
Require changing RGB, metric depth and water coverage, with matching
displayed and decoded pixels. Check the exposed corner and both axes for
cracks or changes in shading. Disable wetness, rock projection and water
separately to check their contributions. Verify motion at a separate
three-tick offset. The three 960 × 540 captures including debug planes must
finish in under 2 s P95 across 30 new warm-cache processes.
