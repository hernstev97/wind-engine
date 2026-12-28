#include "test.hpp"

#include <array>
#include <chrono>
#include <vector>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>

namespace {
using namespace wind::nature;
using namespace wind::nature::test;

using Samples = std::array<double, 1000>;

double p95(Samples& samples) {
  std::ranges::sort(samples);
  return samples[949];
}

void measure(std::size_t width) {
  LakeWaveField lake, control;
  const double corner = -0.125 * static_cast<double>(width);
  LakeGrid cfg{width, width, {corner, corner}};
  const std::vector<double> depth(width * width, 1);
  checked(lake.reset(cfg, depth));
  checked(control.reset(cfg, depth));
  WindField wind;
  checked(wind.reset({{8, 2}}));
  const auto time = [&](LakeWaveField& field, bool active) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (active) {
      const auto t = field.read().tick;
      const double x = static_cast<double>(t % 120) * 0.05 - 3;
      checked(field.add_body_contact({{x, 0}, {3, 0}, 0.25, 0.05, 40, t % 8 == 0 ? 6. : 0.}));
    }
    checked(field.step(wind));
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  };
  for (int t = 0; t < 180; ++t) {
    time(lake, true);
    wind.step();
  }
  Samples active{}, settled{}, baseline{};
  std::size_t landings = 0;
  for (auto& ms : active) {
    ms = time(lake, true);
    landings += lake.read().landings;
    wind.step();
  }
  const auto v = lake.read();
  const auto moving =
      std::ranges::count_if(v.velocity_m_s, [](double speed) { return std::abs(speed) > 1e-5; });
  require(std::cmp_greater(moving, width * width / 2) && landings > 1000, "inactive lake");
  for (int t = 0; t < 18000; ++t) {
    checked(lake.step(wind));
    wind.step();
  }
  std::cout << "energy_j_after_300s=" << lake.energy_j() << '\n';
  require(lake.energy_j() == 0, "unsettled lake");
  for (std::size_t i = 0; i < settled.size(); ++i) {
    if (i % 2 == 0) {
      baseline[i] = time(control, false);
      settled[i] = time(lake, false);
    } else {
      settled[i] = time(lake, false);
      baseline[i] = time(control, false);
    }
  }
  const double cost = p95(active), rest = p95(settled), base = p95(baseline);
  std::cout << "width=" << width << " samples=" << active.size() << " moving=" << moving
            << " landings=" << landings << " active_p95_ms=" << cost << " settled_p95_ms=" << rest
            << " baseline_p95_ms=" << base << '\n';
  require(cost > 0 && cost <= 2 && rest <= 2 * cost && rest <= 2 * base, "lake tick budget");
}
} // namespace

int main() {
  measure(64);
  measure(128);
}
