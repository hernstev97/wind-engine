// CPU diagnostics. All data comes through the public simulation API.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <numbers>
#include <string_view>
#include <wind/nature/bridge.hpp>
#include <wind/nature/meadow.hpp>
#include <wind/nature/wind_field.hpp>

namespace {
using namespace wind::nature;

void check(Status status) {
  if (!status) {
    std::fprintf(stderr, "%.*s\n", static_cast<int>(status.message.size()), status.message.data());
    std::exit(3);
  }
}

Vec3 sample(const WindField& air, double x, double y) {
  const auto flow = air.sample({x, y, 0.3});
  check(flow.status);
  return flow.value;
}

void field() {
  WindField air;
  Meadow grass;
  const std::array gusts{Gust{{1, 1.8, 0.3}, {0.8, 0.15, 0}, {2.1, 1.2, 0}, 2.5, -1, 6},
                         Gust{{9, 3.8, 0.3}, {-0.6, -0.1, 0}, {-1.5, -1.7, 0}, 1.9, -1, 6}};
  check(air.reset({{2.0, 0.5}, 0.3}, gusts));
  const MeadowConfig grid{96, 48, {}, 0.1};
  check(grass.reset(grid));
  std::array<Track, 10> steps{};
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const auto n = static_cast<double>(i);
    const Vec2 p{0.9 + 0.85 * n, 0.8 + 0.34 * n + (i % 2 == 0 ? 0.13 : -0.13)};
    steps[i] = {p, p, 0.18, 78};
  }
  for (int tick = 0; tick < 120; ++tick) {
    air.step();
    check(grass.step(air, std::span(steps).first(tick == 0 ? steps.size() : 0)));
  }
  const auto state = grass.read();
  std::puts("x_m,y_m,wind_m_s,bend_m,depth_m");
  for (std::size_t i = 0; i < state.depth_m.size(); ++i) {
    const double x = (static_cast<double>(i % grid.columns) + 0.5) * grid.cell_m;
    const auto row = i / grid.columns;
    const double y = (static_cast<double>(row) + 0.5) * grid.cell_m;
    const auto flow = sample(air, x, y);
    std::printf("%.2f,%.2f,%.9g,%.9g,%.9g\n", x, y, std::hypot(flow.x, flow.y),
                std::hypot(state.bend_x_m[i], state.bend_y_m[i]), state.depth_m[i]);
  }
}

void front() {
  WindField air;
  check(air.reset({{4, 0}, 0.3, 0.03, {{}, {0.4, 0}, 0.4, 0.8, std::numbers::pi / 2}}));
  std::puts("\ntime_s,distance_m,turn_deg");
  for (int tick = 0; tick <= 360; ++tick) {
    if (tick % 6 == 0) {
      for (int i = 0; i <= 80; ++i) {
        const double x = i / 8.0;
        const auto v = sample(air, x, 0);
        std::printf("%.1f,%.3f,%.9g\n", tick * step_s, x,
                    std::atan2(v.y, v.x) * 180 / std::numbers::pi);
      }
    }
    air.step();
  }
}

void bridge() {
  Bridge deck;
  constexpr double strength = 18.0e6;
  check(deck.reset({}, strength));
  constexpr std::array<PointLoad, Bridge::plank_count> points{
      {{0.2, 500}, {0.6, 800}, {1.35, 1200}, {0.9, 1700}, {1.65, 2050}, {1.0, 2200}}};
  Bridge::Loads loads{};
  for (std::size_t i = 0; i < loads.size(); ++i) {
    loads[i].points = std::span(points).subspan(i, 1);
  }
  check(deck.step(loads));
  std::puts("\nplank,position_m,force_n,sag_mm,stress_mpa,strength_mpa,broken");
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto& plank = deck.planks()[i];
    auto response = plank.response;
    for (const auto& event : deck.events()) {
      if (event.plank == i) {
        response = event.at_failure;
      }
    }
    std::printf("%zu,%.2f,%.0f,%.9g,%.9g,%.9g,%d\n", i + 1, points[i].position_m, points[i].force_n,
                response.midspan_deflection_m * 1000, response.peak_stress_pa / 1e6, strength / 1e6,
                static_cast<int>(plank.broken));
  }
}

void check_finite(const MeadowView& view) {
  for (auto channel : {view.bend_x_m, view.bend_y_m, view.speed_x_m_s, view.speed_y_m_s,
                       view.depth_m, view.lay_x, view.lay_y}) {
    for (float value : channel) {
      if (!std::isfinite(value)) {
        std::fputs("Non-finite meadow channel\n", stderr);
        std::exit(3);
      }
    }
  }
}

// Linux monotonic wall time, without pulling the calendar and formatting stack
// into the standalone chart build.
double monotonic_ms() {
  timespec now{};
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
    std::perror("clock_gettime");
    std::exit(5);
  }
  return static_cast<double>(now.tv_sec) * 1000 + static_cast<double>(now.tv_nsec) / 1e6;
}

void decay() {
  WindField wind;
  Meadow reference;
  Meadow excited;
  constexpr MeadowConfig grid{128, 96};
  check(reference.reset(grid));
  check(excited.reset(grid));
  check(wind.reset({{5, 1}}));
  for (int i = 0; i < 60; ++i) {
    wind.step();
    check(excited.step(wind));
    check_finite(excited.read());
  }
  const auto active =
      std::ranges::count_if(excited.read().bend_x_m, [](float x) { return x > 0.01F; });
  check(wind.reset({}));
  constexpr int quiet = 3600;
  for (int i = 0; i < quiet; ++i) {
    wind.step();
    check(excited.step(wind));
    check_finite(excited.read());
  }
  // Alternate a never-excited control with the same grid after one minute of calm.
  // Time the simulation only. Check every exposed channel outside the timed interval.
  std::size_t residuals = 0;
  std::size_t subnormals = 0;
  const auto measure = [&](Meadow& meadow) {
    const double start = monotonic_ms();
    check(meadow.step(wind));
    const double elapsed = monotonic_ms() - start;
    const auto view = meadow.read();
    check_finite(view);
    for (auto channel : {view.bend_x_m, view.bend_y_m, view.speed_x_m_s, view.speed_y_m_s}) {
      for (float value : channel) {
        residuals += value != 0.0F ? 1U : 0U;
        subnormals += std::fpclassify(value) == FP_SUBNORMAL ? 1U : 0U;
      }
    }
    return elapsed;
  };
  constexpr std::size_t samples = 300;
  std::array<double, samples> baseline{};
  std::array<double, samples> settled{};
  for (std::size_t i = 0; i < samples; ++i) {
    wind.step();
    if (i % 2 == 0) {
      baseline[i] = measure(reference);
      settled[i] = measure(excited);
    } else {
      settled[i] = measure(excited);
      baseline[i] = measure(reference);
    }
  }
  std::ranges::sort(baseline);
  std::ranges::sort(settled);
  constexpr std::size_t p95 = (samples * 95 + 99) / 100 - 1;
  std::printf(R"({"active_cells":%td,"cells":%zu,"quiet_ticks":%d,"samples":%zu,)"
              R"("baseline_p95_ms":%.9g,"settled_p95_ms":%.9g,"residuals":%zu,"subnormals":%zu})"
              "\n",
              active, grid.columns * grid.rows, quiet, samples, baseline[p95], settled[p95],
              residuals, subnormals);
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--decay") {
    decay();
  } else if (argc == 1) {
    field();
    front();
    bridge();
  } else {
    return 2;
  }
}
