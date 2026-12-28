#include "../../tools/rendercheck/basin.hpp"
#include "../placement/heap_counter.hpp"

#include <iostream>
#include <wind/render/renderer.hpp>

int main(int argc, char** argv) {
  if (argc != 2 || std::string_view(argv[1]) != "--headless") {
    return 2;
  }
#if __has_feature(address_sanitizer)
  if (__sanitizer_install_malloc_and_free_hooks([](const volatile void*, std::size_t) { ++calls; },
                                                [](const volatile void*) {}) <= 0) {
    return 1;
  }
#endif
  wind::platform::GpuLock lock;
  wind::capture::Basin basin(0);
  const auto state = basin.water.read();
  wind::render::Metrics metrics;
  wind::render::Renderer renderer;
  if (const auto status = renderer.start(lock, {}, metrics); !status) {
    return status.exit_code;
  }
  for (auto tier : {wind::render::WaterTier::k64, wind::render::WaterTier::k128,
                    wind::render::WaterTier::k250}) {
    wind::render::Frame frame{basin.scene, {{2.25F, 4.05F, 2.52F}, {0, 0, .18F}, 32}};
    frame.overwash = &state;
    frame.water_tier = tier;
    frame.effects.taa = false;
    std::size_t start = 0;
    for (std::uint64_t tick = 0; tick < 124; ++tick) {
      frame.motion_tick = tick;
      if (tick == 4) {
        start = calls.load();
      }
      if (const auto status = renderer.draw(frame); !status) {
        return status.exit_code;
      }
    }
    const auto allocations = calls.load() - start;
    std::cout << static_cast<unsigned>(tier) << " particles, 120 frames, heap calls " << allocations
              << '\n';
    if (allocations) {
      return 3;
    }
  }
  return renderer.shutdown().exit_code;
}
