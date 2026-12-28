#include "test.hpp"

#include <array>
#include <bit>
#include <limits>
#include <numeric>
#include <vector>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::nature::test {
namespace {
constexpr BodyContact impact{{0, 0}, {}, 0.3, 0.06, 80, 6};
constexpr WindField calm{};

void ring() {
  LakeGrid grid{161, 161, {-4.025, -4.025}, 0.05};
  grid.splash_capacity = 0;
  grid.damping_per_s = 0.6;
  LakeWaveField lake;
  checked(lake.reset(grid, std::vector<double>(grid.columns * grid.rows, 0.25)));
  checked(lake.add_body_contact(impact));
  const double initial = lake.energy_j();
  require(initial > 0, "missing kinetic energy");
  double energy = initial;
  constexpr std::size_t center = 80 * 161 + 80;
  std::array<double, 2> peak{};
  std::array<int, 2> arrival{};
  for (int tick = 1; tick <= 180; ++tick) {
    checked(lake.step(calm));
    const auto h = lake.read().height_m;
    const auto next = lake.energy_j();
    require(next >= 0 && next <= energy + 1e-12, "damping added energy");
    energy = next;
    near(std::accumulate(h.begin(), h.end(), 0.), 0, 1e-9);
    for (std::size_t j = 0; j < 2; ++j) {
      const auto offset = 20 + 40 * j;
      const double signal = h[center + offset];
      near(signal, h[center - offset], 1e-12);
      near(signal, h[center + 161 * offset], 1e-12);
      near(signal, h[center - 161 * offset], 1e-12);
      if (signal > peak[j]) {
        peak[j] = signal;
        arrival[j] = tick;
      }
    }
  }
  std::cout << "ring J=" << initial << " -> " << energy << " peaks_m=" << peak[0] << "," << peak[1]
            << " ticks=" << arrival[0] << "," << arrival[1] << '\n';
  require(energy < initial * 0.2 && peak[1] > 1e-5 && peak[0] > peak[1], "missing outward ring");
  oracle("ring m/s", 2. / (step_s * (arrival[1] - arrival[0])), std::sqrt(9.80665 * 0.25), 0.05);
}

void shore() {
  // A sealed vertical shore must reproduce an even mirror source.
  LakeGrid grid{80, 31, {-4, -1.55}, 0.1};
  grid.splash_capacity = 0;
  std::vector<double> depth(grid.columns * grid.rows, 0.5);
  LakeWaveField shore, mirror;
  checked(mirror.reset(grid, depth));
  for (std::size_t i = 40; i < depth.size(); i += 80) {
    depth[i] = 0;
  }
  checked(shore.reset(grid, depth));
  auto c = impact;
  c.position_m.x = -1.05;
  checked(shore.add_body_contact(c));
  checked(mirror.add_body_contact(c));
  c.position_m.x = 1.05;
  checked(mirror.add_body_contact(c));
  c.position_m.x = 0.05;
  require(checked(shore.add_body_contact(c)) == 0, "dry impact");
  double reflected = 0;
  for (int t = 0; t < 70; ++t) {
    checked(shore.step(calm));
    checked(mirror.step(calm));
    const auto v = shore.read();
    for (std::size_t i = 0; i < depth.size(); ++i) {
      if (i % 80 >= 40) {
        require(v.height_m[i] == 0 && v.velocity_m_s[i] == 0 && v.foam[i] == 0, "shore leak");
      } else {
        near(v.height_m[i], mirror.read().height_m[i], 1e-11);
      }
    }
    if (t > 43) {
      reflected = std::max(reflected, v.height_m[15 * 80 + 29]);
    }
  }
  std::cout << "reflected_m=" << reflected << '\n';
  require(reflected > 1e-4, "no return wave");
}

void wake() {
  LakeGrid grid{141, 101, {-10.05, -5.05}, 0.1};
  grid.damping_per_s = 0.5;
  LakeWaveField lake;
  checked(lake.reset(grid, std::vector<double>(grid.columns * grid.rows, 0.25)));
  constexpr double speed = 3;
  for (int t = -160; t <= 0; ++t) {
    checked(lake.add_body_contact({{speed * t * step_s, 0}, {speed, 0}, 0.25, 0.05, 40, 0}));
    checked(lake.step(calm));
  }
  const auto v = lake.read();
  constexpr std::size_t center = 50 * 141 + 100;
  const double sound = std::sqrt(9.80665 * 0.25);
  const double slope = sound / std::sqrt(speed * speed - sound * sound);
  std::array<double, 3> arms{};
  for (std::size_t j = 0; j < 3; ++j) {
    const auto axis = center - 10 * (j + 1);
    double crest = 0;
    for (std::size_t y = 0; y < 40; ++y) {
      const double h = v.height_m[axis + 141 * y];
      near(h, v.height_m[axis - 141 * y], 1e-12);
      if (h > crest) {
        crest = h;
        arms[j] = static_cast<double>(y) * grid.cell_m;
      }
    }
    std::cout << "wake offset_m=" << arms[j] << " crest_m=" << crest << " foam=" << v.foam[axis]
              << '\n';
    require(crest > 1e-5 && v.foam[axis] > 0.001 && v.foam[axis + grid.columns * 5] == 0,
            "missing wake/foam");
  }
  oracle("wake slope", (arms[2] - arms[0]) / 2, slope, 0.15);
  require(arms[0] > 0 && arms[1] > arms[0] && arms[2] > arms[1] && v.foam[center + 10] == 0,
          "wake geometry");
}

void flight() {
  LakeGrid grid{61, 61, {-7.625, -7.625}, 0.25, 12.5};
  std::vector<double> depth(grid.columns * grid.rows, 0.5);
  LakeWaveField ballistic, still, windy, control;
  WindField wind;
  checked(wind.reset({{10, 0}}));
  checked(still.reset(grid, depth));
  checked(windy.reset(grid, depth));
  grid.secondary_waves = false;
  checked(control.reset(grid, depth));
  grid.air_drag_per_s = 0;
  checked(ballistic.reset(grid, depth));
  auto weak = impact;
  weak.entry_m_s = 0.1;
  require(checked(ballistic.add_body_contact(weak)) == 0, "weak spray");
  checked(ballistic.reset(grid, depth));
  const auto count = checked(ballistic.add_body_contact(impact));
  require(count > 1 && checked(still.add_body_contact(impact)) == count &&
              checked(windy.add_body_contact(impact)) == count &&
              checked(control.add_body_contact(impact)) == count,
          "missing spray");
  const auto launch = ballistic.read().droplets.front();
  const double up = launch.velocity_m_s.z;
  require(up > 0 && std::hypot(launch.velocity_m_s.x, launch.velocity_m_s.y) > 0,
          "launch direction");
  std::size_t landed = 0;
  bool descending = false;
  double drift = 0;
  for (int tick = 1; tick <= 90; ++tick) {
    checked(ballistic.step(calm));
    checked(still.step(calm));
    checked(windy.step(wind));
    checked(control.step(calm));
    wind.step();
    landed += still.read().landings;
    auto d = ballistic.read().droplets.front();
    descending |= d.remaining_s > 0 && d.velocity_m_s.z < 0;
    if (tick == 12) {
      const double t = step_s * tick;
      require(d.remaining_s > 0, "premature landing");
      oracle("gravity drop m", grid.level_m + up * t - d.position_m.z, 0.5 * 9.80665 * t * t,
             1e-10);
      const auto a = still.read().droplets.front();
      const auto b = windy.read().droplets.front();
      const double k = still.read().grid.air_drag_per_s;
      oracle("drag z m/s", a.velocity_m_s.z, (up + 9.80665 / k) * std::exp(-k * t) - 9.80665 / k,
             1e-10);
      for (std::size_t i = 0; i < count; ++i) {
        const auto left = still.read().droplets[i];
        const auto right = windy.read().droplets[i];
        require(left.remaining_s > 0 && right.remaining_s > 0, "missing airborne sample");
        near(left.position_m.y, right.position_m.y, 1e-12);
        drift += right.position_m.x - left.position_m.x;
      }
      drift /= static_cast<double>(count);
      require(drift > 0.02 && b.velocity_m_s.x > a.velocity_m_s.x, "no wind drift");
    }
  }
  std::cout << "spray=" << count << " landed=" << landed << " up_m_s=" << up
            << " mean_drift_m=" << drift << '\n';
  require(
      descending && landed == count &&
          std::ranges::all_of(still.read().droplets, [](Droplet d) { return d.remaining_s == 0; }),
      "flight cycle");
  const double delta = std::abs(still.energy_j() - control.energy_j());
  require(delta > 1e-8 && delta < 0.1 * control.energy_j(), "secondary wave absent or excessive");
}

void identical(double a, double b) {
  require(std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b), "bit replay");
}

void replay_lake() {
  LakeGrid grid{17, 17, {-2.125, -2.125}};
  grid.splash_capacity = 37;
  grid.seed = 0;
  const std::vector<double> depth(grid.columns * grid.rows, 0.4);
  LakeWaveField a, b;
  WindField wind;
  checked(wind.reset({{3, -4}}));
  checked(a.reset(grid, depth));
  checked(b.reset(grid, depth));
  for (int tick = 0; tick < 150; ++tick) {
    if (tick == 0 || tick == 4) {
      auto c = impact;
      c.position_m.x = tick * 0.1;
      require(checked(a.add_body_contact(c)) == 32 && checked(b.add_body_contact(c)) == 32,
              "spray count");
      if (tick == 4) {
        for (std::size_t i = 0; i < 37; ++i) {
          require((a.read().droplets[i].remaining_s == 5) == (i < 27 || i >= 32),
                  "wrong ring overwrite");
        }
      }
    }
    checked(a.step(wind));
    checked(b.step(wind));
    wind.step();
    const auto x = a.read(), y = b.read();
    require(x.tick == y.tick && x.landings == y.landings, "counter replay");
    identical(a.energy_j(), b.energy_j());
    for (std::size_t i = 0; i < depth.size(); ++i) {
      identical(x.height_m[i], y.height_m[i]);
      identical(x.velocity_m_s[i], y.velocity_m_s[i]);
      identical(x.foam[i], y.foam[i]);
    }
    for (std::size_t i = 0; i < grid.splash_capacity; ++i) {
      const auto l = x.droplets[i], r = y.droplets[i];
      identical(l.remaining_s, r.remaining_s);
      identical(l.position_m.x, r.position_m.x);
      identical(l.position_m.y, r.position_m.y);
      identical(l.position_m.z, r.position_m.z);
      identical(l.velocity_m_s.x, r.velocity_m_s.x);
      identical(l.velocity_m_s.y, r.velocity_m_s.y);
      identical(l.velocity_m_s.z, r.velocity_m_s.z);
    }
  }
  checked(a.reset(grid, depth));
  grid.seed = 1;
  checked(b.reset(grid, depth));
  checked(a.add_body_contact(impact));
  checked(b.add_body_contact(impact));
  require(a.read().droplets.front().velocity_m_s.z != b.read().droplets.front().velocity_m_s.z,
          "seed ignored");
}

void limits() {
  LakeWaveField lake;
  require(!lake.step(calm) && !lake.add_body_contact(impact), "unconfigured");
  LakeGrid grid{9, 9, {-0.225, -0.225}, 0.05};
  grid.splash_capacity = 1;
  grid.damping_per_s = 0;
  std::array<double, 81> depth{};
  depth.fill(100);
  depth[41] = 0.5;
  depth[2] = 0;
  checked(lake.reset(grid, depth));
  auto c = impact;
  c.entry_m_s = 0.5;
  c.radius_m = 0.08;
  checked(lake.add_body_contact(c));
  const auto start = lake.energy_j();
  require(lake.read().substeps > 1 && lake.read().courant <= 0.65, "CFL violated");
  for (int t = 0; t < 200; ++t) {
    checked(lake.step(calm));
    near(lake.energy_j(), start, 1e-10 * start);
  }
  std::cout << "substeps=" << lake.read().substeps << " CFL=" << lake.read().courant << '\n';
  const double nan = std::numeric_limits<double>::quiet_NaN();
  depth[0] = nan;
  c.mass_kg = nan;
  require(!lake.reset(grid, depth) && !lake.add_body_contact(c) && lake.read().tick == 200,
          "invalid input mutated state");
  require(checked(lake.add_body_contact(impact)) == 1, "singleton ring");

  // Airborne exits cannot return momentum to an isolated wet cell.
  depth.fill(0);
  depth[40] = 0.25;
  checked(lake.reset(grid, depth));
  auto dry = impact;
  dry.position_m.x = 0.1;
  require(checked(lake.add_body_contact(dry)) == 0, "spray on land");
  checked(lake.add_body_contact(impact));
  for (int tick = 0; tick < 10; ++tick) {
    checked(lake.step(calm));
    require(lake.read().landings == 0 && lake.energy_j() == 0, "dry exit returned momentum");
  }
  require(lake.read().droplets.front().remaining_s == 0, "dry exit kept live droplet");
  depth.fill(0.25);
  auto energy = [&](double mass, double area) {
    checked(lake.reset(grid, depth));
    c.mass_kg = mass;
    c.area_m2 = area;
    checked(lake.add_body_contact(c));
    return lake.energy_j();
  };
  require(energy(10, 0.002) > energy(1, 0.002) && energy(10, 0.002) > energy(10, 0.001),
          "mass/area coupling");
}

void decay() {
  LakeGrid grid{8, 8, {-1, -1}};
  grid.splash_capacity = 13;
  std::array<double, 64> depth{};
  depth.fill(0.5);
  LakeWaveField lake;
  checked(lake.reset(grid, depth));
  checked(lake.add_body_contact(impact));
  const auto validate = [](double x) {
    require(std::isfinite(x) && std::fpclassify(x) != FP_SUBNORMAL, "invalid decay state");
  };
  for (int t = 0; t < 100000; ++t) {
    checked(lake.step(calm));
    const auto v = lake.read();
    for (auto channel : {v.height_m, v.velocity_m_s, v.foam, v.water_depth_m}) {
      for (double x : channel) {
        validate(x);
      }
    }
    for (double f : v.foam) {
      require(f >= 0 && f <= 1, "foam out of range");
    }
    for (auto d : v.droplets) {
      for (double x : {d.position_m.x, d.position_m.y, d.position_m.z, d.velocity_m_s.x,
                       d.velocity_m_s.y, d.velocity_m_s.z, d.remaining_s}) {
        validate(x);
      }
    }
    validate(lake.energy_j());
  }
  std::cout << "decay ticks=100000 residual_J=" << lake.energy_j() << '\n';
  near(lake.energy_j(), 0, 0);
  for (auto channel : {lake.read().height_m, lake.read().velocity_m_s, lake.read().foam}) {
    for (double x : channel) {
      near(x, 0, 0);
    }
  }
}
} // namespace
void lake() {
  ring();
  shore();
  wake();
  flight();
  replay_lake();
  limits();
  decay();
}
} // namespace wind::nature::test
