#pragma once

#include "test.hpp"

#include <array>
#include <cstddef>
#include <wind/nature/bridge.hpp>
#include <wind/nature/meadow.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::nature::test {

// Same active workload for the allocator proof and the Release benchmark.
struct Workload {
  static constexpr std::size_t cells = 100'000;
  WindField air;
  Meadow grass;
  Bridge deck;

  explicit Workload(double direction = 1.0) {
    const std::array gusts{
        Gust{{-22 * direction, 0, 0.3}, {direction, 0, 0}, {2, 4, 0.5}, 6, -10, 40},
        Gust{{22 * direction, 4, 0.3}, {-direction, 0, 0}, {1, -3, 0}, 4, -10, 40}};
    checked(air.reset({{5, 1}}, gusts));
    checked(grass.reset({400, 250, {-16, -10}}));
  }

  void advance(bool fracture = false) {
    const auto position = [](std::uint64_t tick) {
      return 10.0 - std::abs(static_cast<double>(tick % 600) - 300.0) / 15.0;
    };
    const double from = position(air.tick());
    air.step();
    const double to = position(air.tick());
    const std::array tracks{Track{{from, -2}, {to, -2}, 0.22, 105},
                            Track{{-to, 1}, {-to, 1}, 0.11, 72}};
    checked(grass.step(air, tracks));
    const std::array points{PointLoad{1.5, 200}, PointLoad{1.0 + 0.08 * to, 550}};
    Bridge::Loads loads;
    loads.fill({250, points});
    const std::array overload{PointLoad{1.0, 3000}};
    if (fracture) {
      loads[3].points = overload;
    }
    checked(deck.step(loads));
  }
};

} // namespace wind::nature::test
