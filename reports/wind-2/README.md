# Outdoor material calibration

The first camera of the [reference scene](../../docs/reference/pbr.md) at
tick 0 looks across two roughness ramps at a scanned boulder. These are
lossless 960 × 540 encodings of the original outputs. The input assets are
[Poly Haven CC0 scans](../../assets/pbr/manifest.json). Reproduce the pair
with the [outdoor setup](../../README.md#outdoor-pbr-calibration).

### Vulkan with AgX

![Vulkan boulder, calibration spheres and gray card](vulkan.webp)

### Cycles with AgX

![Matched CPU path trace at 512 samples per pixel](cycles.webp)

### GTAO visibility

![Screen-space visibility before material occlusion](gtao.webp)

White denotes full visibility. For the contact measurement, select terrain
within ten pixels of the visible rock surface below 8 cm elevation. The mask
uses object IDs, camera rays and linear depth. Enabling GTAO darkened 1,757
of 2,272 selected pixels by at least four levels in one or more channels.
The average drop across all selected channels was 7.10/255. No sky pixel
changed in any of the three views.

On the first view the per-channel mean absolute difference from Cycles was
4.55/255 overall, 6.70 on the rock and 2.26 on the card. The median visible
rock roughness was 0.88. The largest differences are on the smooth spheres.
The real-time environment accounts for sky and ground, omitting reflections
of neighboring objects and their indirect bounce light. The flat, finite
ground also makes texture repetition near the horizon easy to inspect.

The third camera sees the back of the same card. With mixed edge pixels
excluded, the front and rear differ from their matching Cycles views by
1.95 and 7.19 levels per channel on average. All 3,170 interior pixels on
the back receive zero direct light in the linear sky-off capture.

Applying Blender's own AgX display transform to the Vulkan FP16 output gives
a separate check. The 95th percentile absolute errors across RGB components
were 0.64, 0.61 and 0.73 levels out of 255 in camera order. All measurements
are for the calibration views. The local bundle holds the exact raw planes,
toggle controls, editor frames and machine-dependent timings.
