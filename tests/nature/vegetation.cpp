#include "test.hpp"

#include <array>
#include <limits>
#include <numbers>
#include <wind/nature/meadow.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::nature::test {
namespace {

void gust_and_turn() {
  WindField field;
  WindProfile profile{{7.0, 0.0}, 2.0, 0.1};
  profile.front = {{10, 1}, {0.05, 0}, 0, 0.8, 2 * std::numbers::pi / 3};
  checked(field.reset(profile));
  for (int i = 0; i < 12; ++i) {
    field.step();
  }
  const Vec3 before = checked(field.sample({14, 1, 2}));
  near(before.x, 7.0, 1.0e-12);
  near(before.y, 0.0, 1.0e-12);
  require(checked(field.sample({10, 1, 2})).y > 1, "turn did not travel");
  for (int i = 0; i < 48; ++i) {
    field.step();
  }
  const auto after = checked(field.sample({14, 1, 2}));
  oracle("front direction deg", std::atan2(after.y, after.x) * 180 / std::numbers::pi, 120);
  near(std::hypot(after.x, after.y), 7.0, 1.0e-12);
  profile.front = {{}, {0, 0.5}, -0.5, 1, std::numbers::pi};
  checked(field.reset(profile));
  near(checked(field.sample({1, 0, 2})).y, 7.0, 1.0e-12);
  near(checked(field.sample({1, 1, 2})).x, 7.0, 1.0e-12);

  const std::array gusts{Gust{{1, 1, 2}, {3, 0, 0}, {5, -2, 1}, 2, 0, 4}};
  checked(field.reset({{}, 2.0, 0.1}, gusts));
  require(checked(field.sample({1, 1, 2})).x == 0, "gust began early");
  for (int i = 0; i < 240; ++i) {
    field.step();
    if (i == 29) {
      oracle("gust ramp m/s", checked(field.sample({2.5, 1, 2})).x, 2.5);
    }
    if (i == 59) {
      const auto core = checked(field.sample({4, 1, 2}));
      near(core.x, 5, 1.0e-12);
      near(core.y, -2, 1.0e-12);
      near(core.z, 1, 1.0e-12);
      oracle("gust radial m/s", checked(field.sample({4, 2, 2})).x, 2.8125);
      require(checked(field.sample({1, 1, 2})).x == 0 && checked(field.sample({4, 1, 4})).x == 0,
              "gust escaped its 3D support");
    }
  }
  require(checked(field.sample({13, 1, 2})).x == 0, "gust did not end");
  const std::array bad{Gust{.radius_m = 0}};
  const std::array<Gust, WindField::max_gusts + 1> excess{};
  require(!field.reset({}, bad) && field.reset({}, excess).code == Error::capacity &&
              field.tick() == 240,
          "rejected gust changed time");
}

// Independent RK4 reference for acceleration from spring, damping and drag.
struct SpringReference {
  double x{}, v{};
  [[nodiscard]] SpringReference plus(SpringReference slope, double interval) const {
    return {x + interval * slope.x, v + interval * slope.v};
  }
  void step(double target) {
    constexpr double omega = 2.0 * std::numbers::pi * 3.2;
    constexpr double dt = 1.0 / (60.0 * 128.0);
    const auto slope = [target](SpringReference s) {
      return SpringReference{s.v, omega * omega * (target - s.x) - 2 * 0.81 * omega * s.v};
    };
    for (int i = 0; i < 128; ++i) {
      const auto a = slope(*this);
      const auto b = slope(plus(a, dt / 2));
      const auto c = slope(plus(b, dt / 2));
      const auto d = slope(plus(c, dt));
      x += dt * (a.x + 2 * b.x + 2 * c.x + d.x) / 6;
      v += dt * (a.v + 2 * b.v + 2 * c.v + d.v) / 6;
    }
  }
};

void elastic_response() {
  Meadow blades;
  MeadowConfig config{1, 1};
  config.height_m = 0.5;
  config.drag_area_m2 = 0.002;
  config.stiffness_n_per_m = 0.1;
  checked(blades.reset(config));
  WindField field;
  constexpr double equilibrium = 0.5 * 1.225 * 4.0 * 0.002 / 0.1;
  SpringReference ref;
  double worst = 0;
  for (int tick = 0; tick < 180; ++tick) {
    const double speed = tick < 60 ? 2.0 : tick < 90 ? -1.0 : 0.0;
    checked(field.reset({{speed, 0}, config.height_m, 0.01}));
    checked(blades.step(field));
    ref.step(0.01225 * speed * std::abs(speed));
    const auto view = blades.read();
    near(view.bend_x_m[0], ref.x, 5.0e-8);
    near(view.speed_x_m_s[0], ref.v, 1.0e-6);
    worst = std::max(worst, std::abs(view.bend_x_m[0] - ref.x));
    require(view.bend_y_m[0] == 0 && view.depth_m[0] == 0, "wind caused cross-axis or trail drift");
    if (tick == 59) {
      oracle("wind equilibrium m", view.bend_x_m[0], equilibrium, 1.0e-6);
    }
  }
  std::cout << "spring RK4 max_error_m=" << worst
            << " pct_of_equilibrium=" << 100 * worst / equilibrium << '\n';
  near(blades.read().bend_x_m[0], 0, 1.0e-9);
  for (int tick = 0; tick < 300; ++tick) {
    checked(blades.step(field));
  }
  require(blades.read().bend_x_m[0] == 0 && blades.read().speed_x_m_s[0] == 0,
          "spring failed to settle in calm air");
  checked(field.reset({{5, 1}}));
  for (int tick = 0; tick < 300; ++tick) {
    checked(blades.step(field));
  }
  const auto steady = blades.read();
  require(steady.bend_x_m[0] > 0 && steady.speed_x_m_s[0] == 0 && steady.speed_y_m_s[0] == 0,
          "steady air left residual velocities");
  checked(field.reset({{60, 80}, 0.5, 0.01}));
  for (int tick = 0; tick < 120; ++tick) {
    checked(blades.step(field));
  }
  const auto bent = blades.read();
  near(bent.bend_x_m[0], 0.6 * 0.85 * 0.5, 1.0e-7);
  near(bent.bend_y_m[0], 0.8 * 0.85 * 0.5, 1.0e-7);
}

void footprint_force() {
  // Recover the contact pressure from depth and integrate the entire footprint.
  Meadow grass;
  const MeadowConfig grid{120, 120, {-0.12, -0.12}, 0.002};
  checked(grass.reset(grid));
  const std::array foot{Track{{}, {}, 0.1, 70.0}};
  checked(grass.step({}, foot));
  double total_n = 0;
  for (const double depth : grass.read().depth_m) {
    require(depth >= 0 && depth < grid.height_m, "invalid indentation");
    const double pressure = grid.half_depth_pa * depth / (grid.height_m - depth);
    total_n += pressure * grid.cell_m * grid.cell_m;
  }
  oracle("integrated footprint N", total_n, 70.0 * 9.80665, 1.0e-4);
}

void tracks_and_decay() {
  Meadow field;
  const WindField calm;
  MeadowConfig grid{21, 5, {-1.05, -0.25}, 0.1};
  checked(field.reset(grid));
  constexpr std::size_t center = 52;
  const std::array sole{Track{{}, {}, 0.1, 35.0}};
  checked(field.step(calm, sole));
  const double peak_pa = 2 * 35 * 9.80665 / (0.01 * std::numbers::pi);
  const double expected = 0.3 * peak_pa / (20000 + peak_pa);
  oracle("foot depth m", field.read().depth_m[center], expected, 1.0e-6);
  require(field.read().depth_m[0] == 0 && field.read().lay_x[center] == 0, "contact leaked");
  for (int i = 0; i < 3600; ++i) {
    checked(field.step(calm));
    if (i == 59) {
      require(field.read().depth_m[center] > expected * 0.98, "trail faded in a second");
    }
  }
  oracle("depth after 60 s m", field.read().depth_m[center], expected * 0.5, 1.0e-4);
  const std::array heavy{Track{{}, {}, 0.1, 70.0}};
  checked(field.step(calm, heavy));
  const float heavy_mark = field.read().depth_m[center];
  require(heavy_mark > expected, "mass did not deepen track");
  const std::array impact{Track{{}, {}, 0.1, 70.0, 150.0, 0.14}};
  checked(field.step(calm, impact));
  require(field.read().depth_m[center] > heavy_mark, "impact ignored");
  checked(field.reset(grid));
  const std::array sweep{Track{{-2, 0}, {2, 0}, 0.15, 70.0}};
  checked(field.step(calm, sweep));
  const auto view = field.read();
  for (std::size_t i = 0; i < grid.columns; ++i) {
    const auto mid = 2 * grid.columns + i;
    require(view.depth_m[mid] > view.depth_m[mid + grid.columns] &&
                view.depth_m[mid + grid.columns] > 0 && view.depth_m[i] == 0 &&
                view.lay_x[mid] == 1 && view.lay_y[mid] == 0,
            "hole or spill in clipped sweep");
  }
  const std::array reverse{Track{{2, 0}, {-2, 0}, 0.15, 70.0}};
  checked(field.step(calm, reverse));
  require(field.read().lay_x[center] == -1, "reverse pass did not change direction");
  const auto prior = field.read().depth_m[center];
  const std::array invalid{sweep[0], Track{.mass_kg = -1}};
  require(!field.step(calm, invalid) && field.read().tick == 2 &&
              field.read().depth_m[center] == prior && field.read().lay_x[center] == -1,
          "invalid track partially updated meadow");
  const std::array<Track, Meadow::max_tracks + 1> excess{};
  require(field.step(calm, excess).code == Error::capacity && !field.reset({.cell_m = -1}) &&
              field.read().depth_m[center] == prior,
          "invalid reset or capacity lost the field");
}

void repeated_contacts() {
  Meadow blades;
  const WindField calm;
  MeadowConfig grid{
      .columns = 1, .rows = 1, .origin_m = {-.05, -.05}, .cell_m = .1, .accumulate_tracks = true};
  checked(blades.reset(grid));
  const std::array foot{Track{{}, {}, .1, 35}};
  checked(blades.step(calm, foot));
  const double first = blades.read().depth_m.front();
  require(first > .1 && first < .2, "Missing initial pressure");
  for (int tick = 0; tick < 60; ++tick) {
    checked(blades.step(calm, foot));
  }
  near(blades.read().depth_m.front(), first, 1e-6);
  checked(blades.step(calm));
  checked(blades.step(calm, foot));
  const double baseline = first * std::exp2(-2 * step_s / grid.recovery_half_life_s);
  oracle("return depression m", blades.read().depth_m.front(),
         baseline + (1 - baseline / grid.height_m) * first, 1e-6);
  WindField wind;
  checked(wind.reset({{12, 0}, grid.height_m}));
  SpringReference ref;
  for (int tick = 0; tick < 90; ++tick) {
    wind.step();
    checked(blades.step(wind, foot));
    // The standing section changes while the earlier load slowly recovers.
    ref.step(.85 * (grid.height_m - blades.read().depth_m.front()));
    near(blades.read().bend_x_m.front(), ref.x, 5e-8);
  }
  oracle("wind over return track m", blades.read().bend_x_m.front(), ref.x, 1e-6);
  checked(blades.reset(grid));
  require(blades.read().depth_m.front() == 0, "Reset retained track history");
  grid.accumulate_tracks = false;
  checked(blades.reset(grid));
  checked(blades.step(calm, foot));
  checked(blades.step(calm));
  checked(blades.step(calm, foot));
  near(blades.read().depth_m.front(), first, 1e-6);
}

void travelling_wave() {
  WindField field;
  Meadow blades;
  checked(blades.reset({41, 1, {-0.05, -0.05}, 0.1}));
  // Both passages are wholly inside the plateau, after the gust's initial ramp.
  const std::array waves{Gust{{-3, 0, 0.3}, {2, 0, 0}, {0, 2, 0}, 0.75, -1, 6}};
  checked(field.reset({{}, 0.3, 0.01}, waves));
  std::array<int, 2> peaks{};
  std::array<float, 2> maxima{};
  std::array<float, 180> upwind{};
  for (int i = 1; i <= 180; ++i) {
    field.step();
    checked(blades.step(field));
    const auto view = blades.read();
    upwind[static_cast<std::size_t>(i - 1)] = view.bend_y_m[10];
    if (i > 60) {
      near(view.bend_y_m[30], upwind[static_cast<std::size_t>(i - 61)], 1.0e-7);
    }
    for (std::size_t j = 0; j < peaks.size(); ++j) {
      const auto cell = 10 + 20 * j;
      if (view.bend_y_m[cell] > maxima[j]) {
        maxima[j] = view.bend_y_m[cell];
        peaks[j] = i;
      }
    }
    if (i == 60) {
      require(view.bend_y_m[10] > 0.01F && view.bend_y_m[30] == 0.0F, "wave lacked local motion");
    }
  }
  require(maxima[0] > 0.05F && maxima[1] > 0.05F && peaks[0] > 60, "missing delayed response");
  oracle("wave delay over 2 m s", static_cast<double>(peaks[1] - peaks[0]) / 60.0, 1.0);
}

void shelter_attenuation() {
  Meadow blades;
  MeadowConfig config{2, 1, {0.0, 0.0}, 0.25};
  config.height_m = 0.5;
  config.drag_area_m2 = 0.002;
  config.stiffness_n_per_m = 0.1;
  checked(blades.reset(config));

  // Invalid shelter rejections must leave existing shelter untouched.
  const std::array<float, 2> bad_neg{-0.1F, 1.0F};
  const std::array<float, 2> bad_hi{1.0F, 1.2F};
  const std::array<float, 2> bad_nan{std::numeric_limits<float>::quiet_NaN(), 1.0F};
  const std::array<float, 1> bad_size{0.5F};
  require(!blades.set_shelter(bad_neg) && !blades.set_shelter(bad_hi) &&
              !blades.set_shelter(bad_nan) && !blades.set_shelter(bad_size),
          "invalid shelter accepted");

  // Cell 0 is exposed Luv (1.0), Cell 1 is Lee (0.5). In the linear drag regime
  // equilibrium bend scales quadratically with local wind speed: x_lee / x_luv == s^2 == 0.25.
  const std::array<float, 2> shelter{1.0F, 0.5F};
  checked(blades.set_shelter(shelter));
  require(blades.shelter().size() == 2 && blades.shelter()[0] == 1.0F &&
              blades.shelter()[1] == 0.5F,
          "shelter plane not stored");

  WindField steady;
  checked(steady.reset({{3.0, 0.0}, config.height_m, 0.01}));
  for (int tick = 0; tick < 180; ++tick) {
    checked(blades.step(steady));
  }
  const auto view = blades.read();
  const double luv = view.bend_x_m[0];
  const double lee = view.bend_x_m[1];
  require(luv > 0.05 && lee > 0.0, "missing steady bend under shelter");
  oracle("lee quadratic drag ratio", lee / luv, 0.25, 1.0e-5);

  // Verify shift_origin preserves the active shelter plane without resetting to 1.0.
  checked(blades.shift_origin(1, 0));
  require(blades.shelter().size() == 2 && blades.shelter()[0] == 0.5F &&
              blades.shelter()[1] == 1.0F,
          "shift_origin lost shelter plane");

  // Long calm decay gate (600 ticks): residuals must snap cleanly to exact 0.0f
  // with zero NaN/Inf or subnormal float traps.
  const WindField calm;
  for (int tick = 0; tick < 600; ++tick) {
    checked(blades.step(calm));
  }
  const auto settled = blades.read();
  for (std::size_t i = 0; i < 2; ++i) {
    require(std::isfinite(settled.bend_x_m[i]) && settled.bend_x_m[i] == 0.0F &&
                settled.speed_x_m_s[i] == 0.0F && settled.bend_y_m[i] == 0.0F &&
                settled.speed_y_m_s[i] == 0.0F,
            "sheltered meadow left residual or subnormal after calm decay");
  }
}

} // namespace

void wind() {
  WindField field;
  checked(field.reset({{8, -6}, 8.0, 1.0}));
  // log(1+2)/log(1+8) = 1/2 without reusing the implementation.
  const auto low = checked(field.sample({-8, 2, 2}));
  oracle("log wind at 2 m m/s", std::hypot(low.x, low.y), 5.0);
  near(checked(field.sample({1, 1, 0})).x, 0, 0);
  near(checked(field.sample({2, 3, 8})).y, -6, 1e-12);
  checked(field.reset({{8, -6}, 8.0, 0.01}));
  require(checked(field.sample({-8, 2, 2})).x > low.x, "roughness ignored");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  require(!field.sample({0, 0, -1}) && !field.sample({nan, 0, 1}) && !field.reset({{}, 2, 0}) &&
              !field.reset({{0, nan}}),
          "invalid wind accepted");
  gust_and_turn();
}

void meadow() {
  const WindField field;
  Meadow blades;
  require(blades.read().grid.columns == 0 && !blades.step(field) && !blades.reset({0, 1}) &&
              !blades.reset({std::numeric_limits<std::size_t>::max(), 2}) &&
              !blades.reset({.stiffness_n_per_m = 0}),
          "invalid meadow accepted");
  elastic_response();
  footprint_force();
  tracks_and_decay();
  repeated_contacts();
  travelling_wave();
  shelter_attenuation();
}

} // namespace wind::nature::test
