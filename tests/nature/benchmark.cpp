#include "workload.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <numeric>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
  using namespace wind::nature::test;
  using Clock = std::chrono::steady_clock;
  require(argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--reverse"),
          "Expected no arguments or --reverse");
  Workload scene(argc == 1 ? 1.0 : -1.0);
  constexpr std::size_t warmup = 180;
  constexpr std::size_t samples = 1000;
  constexpr double budget_ms = 3.0;
  std::array<double, samples> timing{};
  std::vector<float> prior(scene.cells);
  for (std::size_t i = 0; i < warmup; ++i) {
    scene.advance();
  }
  const double initial_sag = scene.deck.planks().front().response.midspan_deflection_m;
  for (std::size_t i = 0; i < samples; ++i) {
    if (i == samples - 1) {
      std::ranges::copy(scene.grass.read().bend_y_m, prior.begin());
    }
    const auto start = Clock::now();
    scene.advance();
    const auto stop = Clock::now();
    timing[i] = std::chrono::duration<double, std::milli>(stop - start).count();
  }
  const auto state = scene.grass.read();
  std::size_t active = 0;
  std::size_t marked = 0;
  std::size_t moving = 0;
  require(state.tick == warmup + samples && state.bend_x_m.size() == scene.cells,
          "incomplete field");
  for (std::size_t i = 0; i < scene.cells; ++i) {
    if (state.depth_m[i] > 0.001F) {
      ++marked;
    } else if (std::hypot(state.bend_x_m[i], state.bend_y_m[i]) >= 0.01F) {
      ++active;
    }
    if (std::abs(state.bend_y_m[i] - prior[i]) > 1e-5F) {
      ++moving;
    }
  }
  require(active >= 90000 && marked >= 100 && moving >= 1000, "inactive wind, waves or tracks");
  for (const auto& plank : scene.deck.planks()) {
    require(!plank.broken && plank.response.midspan_deflection_m > 0 &&
                plank.response.midspan_deflection_m != initial_sag,
            "inactive bridge");
  }
  std::ranges::sort(timing);
  const auto percentile = [&](std::size_t percent) {
    return timing[(samples * percent + 99) / 100 - 1];
  };
  const double p95 = percentile(95);
  std::cout << "cells=" << scene.cells << " untouched_bent_1cm=" << active << " moving=" << moving
            << " marked=" << marked << " planks=" << scene.deck.plank_count << " warmup=" << warmup
            << " samples=" << samples
            << " mean_ms=" << std::accumulate(timing.begin(), timing.end(), 0.0) / samples
            << " p50_ms=" << percentile(50) << " p95_ms=" << p95 << " p99_ms=" << percentile(99)
            << " max_ms=" << timing.back() << " budget_p95_ms=" << budget_ms << '\n';
  return p95 <= budget_ms ? 0 : 4;
}
