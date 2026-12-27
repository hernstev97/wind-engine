# Sanitizer scope and standalone driver reproducer

The [build log](build.json) records the CPU test suite under both instrumented
presets. The builds include graphics. CTest is CPU-only in every preset, as
specified by the [module rules](../../docs/agents/architecture-laws.md).
It exercises fixed-step collision and independent simulations, snapshot
handoff, concurrent writers, load and release, CLI restarts, invalid inputs
and the static build contracts. There are no sanitizer suppressions.

## Additional Vulkan diagnostics on the test host

The NVIDIA 620.73.04 driver and Clang 23.1.5 runtimes have two interactions
outside the CTest matrix. Both reproduce in a program with no Wind, SDL,
ImGui, Jolt, VMA, volk or shader code. The optional experiments below are
separate from release timings and the validation negative tests.

- The extra default ASan/UBSan offscreen process produced the validated
  capture, then LeakSanitizer reported 3,284 bytes in 27 allocations on
  shutdown, exit 1. Instance creation and enumeration alone reproduced the
  same count. Keeping driver libraries mapped for stack resolution exposed
  1,098 bytes in NVIDIA's `libnvidia-glcore`, `libnvidia-glsi` and
  `libGLX_nvidia` paths. Disabling only NVIDIA application profiles left
  2,186 bytes in the D-Bus path. With both per-process settings below, the
  real validated ASan/UBSan capture completed with exit 0, leak detection
  enabled and no diagnostic. The [loader option](https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderInterfaceArchitecture.md)
  keeps dynamic modules resident during instance teardown, allowing full
  sanitizer traces. The profile option affects driver-specific application
  settings. Neither option is set by the build, CTest or release benchmarks.
- A supplementary TSan execution of the **GPU** path failed with exit 66
  inside driver initialization. The standalone instance-only probe exited 0.
  Adding `vkCreateDevice` reproduced the same TSan allocator read at address
  `0x1048` on a driver worker. GDB showed `__interceptor_calloc` called from
  `libnvidia-glcore.so.620.73.04` on that thread. The main thread was inside
  the driver. Disabling threaded optimizations, trying single-threaded driver
  mode and using shared Clang TSan all failed in the standalone device probe.
  This host has no GPU TSan sign-off. The required CPU TSan tests run without
  those driver settings.

```sh
export VK_LAYER_PATH="$PWD/.cache/deps/validation/share/vulkan/explicit_layer.d"
VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1 __GL_APPLICATION_PROFILE=0 \
  ASAN_OPTIONS=halt_on_error=1:detect_leaks=1:fast_unwind_on_malloc=0 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  build/debug-asan/bin/rendercheck capture examples/calibration/scene.json \
  --tick 0 --validate --verify-motion --out runs/sanitizer/asan-final
```

## Minimal reproduction

The [standalone source](../../scripts/driver_probe.cpp) now builds both
variants. After the release build, run the following from the repository root.

```sh
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json \
  python3 scripts/wind_doctor.py --probe-driver-sanitizers
```

As in the original experiment, select the intended ICD with device zero
and queue family zero. The loader probe uses ASan/UBSan with leak detection
and the device probe uses TSan with `PROBE_DEVICE` defined. The doctor takes
the machine lock for these isolated runs. Inspect each exit and diagnostic
separately. A nonzero probe exit fails the optional check even on this driver.
