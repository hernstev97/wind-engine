#include "test.hpp"

#include <array>
#include <chrono>
#include <numeric>
#include <vector>
#include <wind/nature/shallow_water.hpp>

namespace {
using namespace wind::nature;
using namespace wind::nature::test;

double measure(ShallowWater& water) {
  using Clock = std::chrono::steady_clock;
  const auto start = Clock::now();
  checked(water.step());
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

template <std::size_t N> double p95(std::array<double, N>& samples) {
  std::ranges::sort(samples);
  return samples[(95 * N + 99) / 100 - 1];
}

bool active(std::size_t width) {
  WaterGrid cfg{width, width};
  cfg.open_east = true;
  std::vector<double> bed(width * width), depth(width * width, 0.25);
  for (std::size_t i = 0; i < bed.size(); ++i) {
    const auto row = i / width;
    bed[i] = 0.012 * static_cast<double>(width - i % width) + 0.003 * static_cast<double>(row);
  }
  ShallowWater water;
  checked(water.reset(cfg, bed, depth));
  for (int i = 0; i < 120; ++i) {
    checked(water.step());
  }
  std::array<double, 1000> samples{};
  for (double& sample : samples) {
    sample = measure(water);
  }
  const auto view = water.read();
  const auto moving = std::ranges::count_if(view.vx_m_s, [](double speed) { return speed > 0.01; });
  require(std::cmp_greater(moving, bed.size() * 3 / 4) && view.stats.escaped_m3 > 0,
          "inactive water");
  const double cost = p95(samples);
  std::cout << "width=" << width << " moving=" << moving << " samples=" << samples.size()
            << " mean_ms=" << std::accumulate(samples.begin(), samples.end(), 0.) / samples.size()
            << " p95_ms=" << cost << " budget_ms=3\n";
  return cost <= 3;
}

bool decay() {
  constexpr WaterGrid cfg{8, 8};
  std::array<double, 64> bed{}, depth{};
  depth.fill(0.5);
  ShallowWater water, control;
  checked(control.reset(cfg, bed, depth));
  depth[0] += 0.4;
  depth[1] -= 0.4;
  checked(water.reset(cfg, bed, depth));
  std::array<double, 300> active_ms{}, baseline_ms{}, settled_ms{};
  for (int i = 0; i < 100000; ++i) {
    const double ms = measure(water);
    if (std::cmp_less(i, active_ms.size())) {
      active_ms[static_cast<std::size_t>(i)] = ms;
    }
    const auto v = water.read();
    for (auto channel : {v.depth_m, v.vx_m_s, v.vy_m_s, v.turbulence, v.west_m3_s, v.east_m3_s,
                         v.south_m3_s, v.north_m3_s}) {
      for (double value : channel) {
        require(std::isfinite(value) && std::fpclassify(value) != FP_SUBNORMAL, "decay fault");
      }
    }
  }
  const auto v = water.read();
  for (auto channel :
       {v.vx_m_s, v.vy_m_s, v.turbulence, v.west_m3_s, v.east_m3_s, v.south_m3_s, v.north_m3_s}) {
    for (double value : channel) {
      near(value, 0, 0);
    }
  }
  for (double h : v.depth_m) {
    near(h, 0.5, 1e-7);
  }
  for (std::size_t i = 0; i < baseline_ms.size(); ++i) {
    if (i % 2 == 0) {
      baseline_ms[i] = measure(control);
      settled_ms[i] = measure(water);
    } else {
      settled_ms[i] = measure(water);
      baseline_ms[i] = measure(control);
    }
  }
  const double initial = p95(active_ms);
  const double settled = p95(settled_ms);
  const double baseline = p95(baseline_ms);
  std::cout << "wet_decay_ticks=100000 active_p95_ms=" << initial << " baseline_p95_ms=" << baseline
            << " settled_p95_ms=" << settled << " subnormals=0 residuals=0\n";
  return settled <= 2 * baseline && settled <= 2 * initial;
}
} // namespace

int main() {
  const bool small = active(64);
  const bool large = active(128);
  const bool calm = decay();
  return small && large && calm ? 0 : 4;
}
