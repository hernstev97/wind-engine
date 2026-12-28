#include "test.hpp"
#include "workload.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>

#if __has_feature(address_sanitizer)
#include <atomic>
#include <sanitizer/allocator_interface.h>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/shallow_water.hpp>
#endif

namespace wind::nature::test {
namespace {

using Bytes = std::vector<std::byte>;

// Compare actual scalar representations, including signed zero. Never compare struct padding.
template <typename T> void append(Bytes& bytes, std::span<const T> data) {
  const auto raw = std::as_bytes(data);
  bytes.insert(bytes.end(), raw.begin(), raw.end());
}

template <typename T> void scalar(Bytes& bytes, const T& value) {
  append(bytes, std::span<const T>(&value, 1));
}

void record_response(Bytes& bytes, const BeamResponse& response) {
  scalar(bytes, response.left_n);
  scalar(bytes, response.right_n);
  scalar(bytes, response.peak_moment_nm);
  scalar(bytes, response.peak_position_m);
  scalar(bytes, response.peak_stress_pa);
  scalar(bytes, response.midspan_deflection_m);
}

Bytes run(double gust_speed) {
  WindField air;
  Meadow grass;
  Bridge deck;
  constexpr std::size_t ticks = 180;
  const std::array gusts{Gust{{-2, 0, 0.3}, {1, 0, 0}, {gust_speed, -2, 1}, 1.2, 0, 3}};
  checked(air.reset({{3, 1}}, gusts));
  checked(grass.reset({19, 9, {-0.76, -0.36}}));
  Bytes bytes;
  bytes.reserve(ticks * 6000);
  std::size_t fractures = 0;
  for (std::size_t t = 0; t < ticks; ++t) {
    air.step();
    const auto flow = checked(air.sample({0, 0, 0.3}));
    scalar(bytes, air.tick());
    scalar(bytes, flow.x);
    scalar(bytes, flow.y);
    scalar(bytes, flow.z);
    const double x = static_cast<double>(t) / 60.0 - 1.5;
    const std::array track{Track{{x, -0.1}, {x + step_s, -0.1}, 0.14, 75.0}};
    checked(grass.step(air, track));
    const auto view = grass.read();
    scalar(bytes, view.tick);
    for (const auto values : {view.bend_x_m, view.bend_y_m, view.speed_x_m_s, view.speed_y_m_s,
                              view.depth_m, view.lay_x, view.lay_y}) {
      append(bytes, values);
    }
    const std::array points{PointLoad{1.0 + 0.25 * x, t == 90 ? 2500.0 : 600.0}};
    Bridge::Loads loads{};
    loads[2] = {500, points};
    checked(deck.step(loads));
    scalar(bytes, deck.tick());
    for (const auto& plank : deck.planks()) {
      record_response(bytes, plank.response);
      scalar(bytes, plank.broken);
    }
    scalar(bytes, deck.events().size());
    for (const auto& event : deck.events()) {
      ++fractures;
      scalar(bytes, event.tick);
      scalar(bytes, event.plank);
      record_response(bytes, event.at_failure);
    }
  }
  require(fractures == 1 && deck.planks()[2].broken, "replay omitted fracture");
  return bytes;
}

#if __has_feature(address_sanitizer)
std::atomic_size_t heap_calls{};
#endif

} // namespace

void replay() {
  Bytes other;
  std::jthread worker([&] { other = run(3.0); });
  const auto reference = run(3.0);
  worker.join();
  require(reference == other, "independent runs diverged");
  require(reference != run(3.5), "replay failed to distinguish changed forcing");
  std::cout << "2 independent runs x 180 ticks, " << reference.size()
            << " bytes each, bit identical. Changed gust distinguished.\n";
}

#if __has_feature(address_sanitizer)
void allocations() {
  const int hooks = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { heap_calls.fetch_add(1, std::memory_order_relaxed); },
      [](const volatile void*) {});
  require(hooks > 0, "could not install ASan allocation hook");
  const auto baseline = heap_calls.load();
  Workload scene;
  const auto before = heap_calls.load();
  require(before > baseline, "ASan missed meadow initialization");
  std::size_t events = 0;
  for (int tick = 0; tick < 120; ++tick) {
    scene.advance(tick == 60);
    events += scene.deck.events().size();
    const auto view = scene.grass.read();
    require(view.depth_m.size() == Workload::cells && view.bend_x_m.front() > 0 &&
                checked(scene.air.sample({0, 0, 1})).x > 0,
            "inactive allocation test");
  }
  const auto after = heap_calls.load();
  require(events == 1 && scene.deck.planks()[3].broken, "missing fracture in heap probe");
  require(after == before, "heap allocation during nature step or read");
  std::cout << "ASan hook positive control=" << before - baseline << " allocations, 120 ticks x "
            << Workload::cells << " cells incl. fracture, step allocations=" << after - before
            << '\n';

  ShallowWater water;
  WaterGrid grid{12, 12};
  grid.cell_m = 0.1;
  std::array<double, 144> bed{}, depth{};
  for (std::size_t i = 0; i < bed.size(); ++i) {
    bed[i] = (i / 12 + i % 12) % 2 == 0 ? 3 : 0;
    depth[i] = 0.5;
  }
  const auto start = heap_calls.load();
  checked(water.reset(grid, bed, depth, std::array{Spring{{0.05, 0.05}, 0.04, 0.01}}));
  const auto setup = heap_calls.load();
  require(setup > start, "ASan missed water initialization");
  for (int tick = 0; tick < 120; ++tick) {
    checked(water.step());
    if (tick == 0) {
      require(water.read().stats.substeps > 1 && water.read().waterfalls.size() == 264,
              "allocation test must fill every internal face");
    }
  }
  const auto end = heap_calls.load();
  require(end == setup, "heap allocation in water step");
  std::cout << "water setup allocations=" << setup - start << " step allocations=" << end - setup
            << '\n';

  LakeWaveField lake;
  LakeGrid patch{12, 12, {-3, -3}, 0.5};
  patch.splash_capacity = 37;
  const auto init = heap_calls.load();
  checked(lake.reset(patch, depth));
  const auto ready = heap_calls.load();
  std::size_t landings = 0;
  for (int tick = 0; tick < 180; ++tick) {
    if (tick % 60 == 0) {
      require(checked(lake.add_body_contact({{0, 0}, {}, 0.3, 0.06, 80, 6})) == 32,
              "spray inactive");
    }
    checked(lake.step(scene.air));
    landings += lake.read().landings;
  }
  const auto done = heap_calls.load();
  require(ready > init && done == ready && landings > 0, "lake allocation or missing wet return");
  std::cout << "lake setup allocations=" << ready - init << " step allocations=" << done - ready
            << " landings=" << landings << '\n';
}
#endif

} // namespace wind::nature::test
