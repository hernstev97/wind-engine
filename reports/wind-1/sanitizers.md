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

On the test machine the NVIDIA ICD is selected with queue family 0. Put this
independent diagnostic in `runs/driver.cpp`. Always hold the GPU lock while
running it. For the instance-only variant omit the marked device block.

```cpp
#include <vulkan/vulkan.h>

int main() {
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pApplicationInfo = &app;
  VkInstance instance{};
  if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS) {
    return 5;
  }
  uint32_t count{};
  VkResult result = vkEnumeratePhysicalDevices(instance, &count, nullptr);
  // Device block begins here.
  VkPhysicalDevice gpu[16]{};
  if (!count || count > 16 || vkEnumeratePhysicalDevices(instance, &count, gpu) != VK_SUCCESS) {
    return 5;
  }
  float priority = 1.0F;
  VkDeviceQueueCreateInfo q{};
  q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  q.queueCount = 1;
  q.pQueuePriorities = &priority;
  VkDeviceCreateInfo dev{};
  dev.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dev.queueCreateInfoCount = 1;
  dev.pQueueCreateInfos = &q;
  VkDevice handle{};
  if (vkCreateDevice(gpu[0], &dev, nullptr, &handle) != VK_SUCCESS) {
    return 5;
  }
  vkDeviceWaitIdle(handle);
  vkDestroyDevice(handle, nullptr);
  // Device block ends here.
  vkDestroyInstance(instance, nullptr);
  return count && result == VK_SUCCESS ? 0 : 5;
}
```

```sh
clang++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -g -fsanitize=thread \
  -fno-sanitize-recover=all runs/driver.cpp -o runs/driver -lvulkan
VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json TSAN_OPTIONS=halt_on_error=1 \
  flock -n -E 5 /tmp/wind-engine-gpu.lock runs/driver
```

For the independent leak check use the instance-only variant, compile with
`-fsanitize=address,undefined` in place of `-fsanitize=thread` and run with
`ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:fast_unwind_on_malloc=0`.
