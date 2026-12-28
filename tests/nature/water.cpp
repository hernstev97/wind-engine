#include "test.hpp"

#include <array>
#include <limits>
#include <numeric>
#include <wind/nature/overwash.hpp>

namespace wind::nature::test {
namespace {

double volume(WaterView v) {
  return std::accumulate(v.depth_m.begin(), v.depth_m.end(), 0.0) * v.grid.cell_m * v.grid.cell_m;
}

auto channels(WaterView v) {
  return std::array{v.depth_m,   v.vx_m_s,    v.vy_m_s,     v.turbulence,
                    v.east_m3_s, v.west_m3_s, v.north_m3_s, v.south_m3_s};
}

void validate(WaterView v) {
  require(v.stats.max_courant <= 0.24 && v.stats.substeps > 0, "CFL bound");
  for (auto channel : channels(v)) {
    for (double value : channel) {
      require(std::isfinite(value) && std::fpclassify(value) != FP_SUBNORMAL,
              "invalid water state");
    }
  }
  for (std::size_t i = 0; i < v.depth_m.size(); ++i) {
    require(v.depth_m[i] >= 0 && v.turbulence[i] >= 0 && v.turbulence[i] <= 1,
            "invalid depth or foam");
  }
}

void hydraulic_oracles() {
  ShallowWater water;
  WaterGrid cfg{2, 1};
  const std::array bed{0., 0.};
  const std::array depth{0.25, 0.125};
  require(!water.step(), "unconfigured simulation");
  checked(water.reset(cfg, bed, depth));
  checked(water.step());
  const double trial = 9.80665 * step_s * 0.125 / 0.5;
  const double expected =
      trial / (1 + step_s * (0.7 + 9.80665 * 0.035 * 0.035 * trial / std::pow(0.25, 4.0 / 3)));
  const auto v = water.read();
  oracle("Manning pipe m3/s", v.east_m3_s[0], 0.5 * 0.25 * expected);
  near(v.west_m3_s[1], -v.east_m3_s[0], 0);
  near(v.vx_m_s[0], expected / 2, 1e-14);
  near(v.depth_m[0], 0.25 - step_s * expected * 0.25 / 0.5, 1e-15);
  cfg.columns = 0;
  require(!water.reset(cfg, bed), "zero columns");
  cfg.columns = 2;
  require(!water.reset(cfg, std::array{0., std::numeric_limits<double>::quiet_NaN()}) &&
              !water.reset(cfg, bed, std::array{-1., 0.}) &&
              !water.reset(cfg, bed, {}, std::array{Spring{{10, 10}, 0.1, 1}}),
          "invalid inputs");
  require(water.read().stats.tick == 1 && water.read().depth_m.data() == v.depth_m.data(),
          "failed reset changed field");

  cfg.evaporation_m_s = 1e-6;
  checked(water.reset(cfg, bed, {}, std::array{Spring{{0.5, 0.25}, 0.3, 0.03}}));
  checked(water.step());
  oracle("evaporation m3", water.read().stats.evaporated_m3, 0.5e-6 * step_s);
  oracle("disk depth m", water.read().depth_m[0], (0.03 / 0.5 - 1e-6) * step_s);
  near(water.read().depth_m[0], water.read().depth_m[1], 0);
}

void basin() {
  constexpr WaterGrid cfg{12, 8};
  std::array<double, 96> bed{}, depth{};
  for (std::size_t i = 0; i < bed.size(); ++i) {
    bed[i] = static_cast<double>(i % 5) * 0.02;
    depth[i] = (i % 12 < 6 ? 0.7 : 0.3) - bed[i];
  }
  ShallowWater water;
  checked(water.reset(cfg, bed, depth));
  const double initial = volume(water.read());
  double drift = 0, peak = 0, amplitude = 0, energy = 0;
  for (int tick = 0; tick < 2000; ++tick) {
    checked(water.step());
    const auto v = water.read();
    validate(v);
    drift = std::max(drift, std::abs(volume(v) / initial - 1));
    energy = amplitude = 0;
    for (std::size_t i = 0; i < bed.size(); ++i) {
      const double e = bed[i] + v.depth_m[i] - 0.5;
      amplitude = std::max(amplitude, std::abs(e));
      energy += 0.5 *
                (gravity_m_s2 * e * e +
                 v.depth_m[i] * (v.vx_m_s[i] * v.vx_m_s[i] + v.vy_m_s[i] * v.vy_m_s[i])) *
                1000 * cfg.cell_m * cfg.cell_m;
    }
    peak = std::max(peak, energy);
  }
  const double start_j = 0.5 * 1000 * gravity_m_s2 * 0.2 * 0.2 * 24;
  std::cout << "basin max_drift_pct=" << 100 * drift << " surface_error_m=" << amplitude
            << " peak_energy_ratio=" << peak / start_j << " final_energy_J=" << energy << '\n';
  require(drift <= 0.001 && amplitude < 1e-5 && peak < 1.01 * start_j && energy < 1e-6 * start_j,
          "basin failed to settle");
}

void valley() {
  WaterGrid cfg{25, 13};
  std::array<double, 325> bed{};
  for (int y = 0; y < 13; ++y) {
    for (int x = 0; x < 25; ++x) {
      bed[static_cast<std::size_t>(y) * 25 + static_cast<std::size_t>(x)] =
          0.04 * std::abs(19 - x) + 0.02 * (y - 6) * (y - 6);
    }
  }
  ShallowWater water;
  checked(water.reset(cfg, bed, {}, std::array{Spring{{1.25, 3.25}, 0.3, 0.12}}));
  for (int tick = 0; tick < 1500; ++tick) {
    checked(water.step());
  }
  const auto v = water.read();
  validate(v);
  double pool = 0;
  for (std::size_t i = 0; i < bed.size(); ++i) {
    if (i % 25 >= 15) {
      pool += v.depth_m[i] * 0.25;
    }
  }
  oracle("spring volume m3", volume(v), 3);
  std::cout << "valley pool_m3=" << pool << " low_depth_m=" << v.depth_m[169]
            << " source_depth_m=" << v.depth_m[152] << '\n';
  require(pool > 1 && v.depth_m[169] > v.depth_m[152] && v.east_m3_s[160] > 0.01 &&
              v.depth_m[0] == 0,
          "missing downhill transport");
}

struct Flow {
  double upstream{}, left{}, right{}, wake{}, strain{};
};

Flow stream(bool rock) {
  WaterGrid cfg{32, 13};
  cfg.open_east = true;
  std::array<double, 416> bed{};
  for (int y = 0; y < 13; ++y) {
    for (int x = 0; x < 32; ++x) {
      const bool blocked = rock && x >= 14 && x <= 16 && std::abs(y - 6) <= 1;
      bed[static_cast<std::size_t>(y) * 32 + static_cast<std::size_t>(x)] =
          blocked ? 2 : 0.015 * (32 - x) + 0.01 * (y - 6) * (y - 6);
    }
  }
  ShallowWater water;
  checked(water.reset(cfg, bed, {}, std::array{Spring{{0.75, 3.25}, 0.4, 0.4}}));
  double escaped = 0;
  for (int tick = 0; tick < 2400; ++tick) {
    checked(water.step());
    escaped += water.read().stats.escaped_m3;
  }
  const auto v = water.read();
  validate(v);
  oracle("stream retained + escaped m3", volume(v) + escaped, 16);
  Flow flow{v.depth_m[6 * 32 + 13], 0, 0, v.vx_m_s[6 * 32 + 17], 0};
  for (std::size_t y = 0; y < 13; ++y) {
    if (y < 5) {
      flow.left += v.east_m3_s[y * 32 + 15];
    } else if (y > 7) {
      flow.right += v.east_m3_s[y * 32 + 15];
    } else if (rock) {
      near(v.depth_m[y * 32 + 15], 0, 0);
    }
    if (y >= 4 && y <= 8) {
      for (std::size_t x = 12; x <= 18; ++x) {
        flow.strain += v.turbulence[y * 32 + x];
      }
    }
  }
  std::cout << "rock=" << rock << " upstream_m=" << flow.upstream << " arms_m3_s=" << flow.left
            << "," << flow.right << " wake_m_s=" << flow.wake << " mean_foam=" << flow.strain / 35
            << '\n';
  return flow;
}

void waterfall() {
  WaterGrid cfg{16, 3};
  cfg.open_east = true;
  cfg.origin_m = {-1, 4};
  std::array<double, 48> bed{}, depth{};
  for (std::size_t i = 0; i < bed.size(); ++i) {
    if (i % 16 < 6) {
      bed[i] = 3;
      depth[i] = 0.22;
    }
  }
  const std::array sources{Spring{{-0.25, 4.75}, 0.5, 0.24}};
  ShallowWater water, copy;
  checked(water.reset(cfg, bed, depth, sources));
  checked(copy.reset(cfg, bed, depth, sources));
  for (int tick = 0; tick < 600; ++tick) {
    checked(water.step());
    checked(copy.step());
    const auto v = water.read();
    const auto other = copy.read();
    validate(v);
    for (std::size_t k = 0; k < channels(v).size(); ++k) {
      require(std::ranges::equal(std::as_bytes(channels(v)[k]), std::as_bytes(channels(other)[k])),
              "replay mismatch");
    }
    require(v.waterfalls.size() == 3 &&
                std::ranges::equal(std::as_bytes(v.waterfalls), std::as_bytes(other.waterfalls)),
            "jet count or repeatability");
    const auto& jet = v.waterfalls[1];
    near(jet.lip_m.x, 2, 0);
    near(jet.lip_m.y, 4.75, 0);
    near(jet.edge_tangent.y, 1, 0);
    near(jet.discharge_m3_s, v.east_m3_s[21], 0);
    near(jet.launch_m_s.x * 0.5 * (jet.lip_m.z - 3), jet.discharge_m3_s, 1e-14);
    near(jet.impact_m.y, jet.lip_m.y, 0);
    near(jet.lip_m.z - jet.impact_m.z, 4.903325 * jet.flight_s * jet.flight_s, 1e-12);
    if (tick == 599) {
      const double range =
          jet.launch_m_s.x * std::sqrt(2 * (jet.lip_m.z - jet.impact_m.z) / 9.80665);
      oracle("jet range m", jet.impact_m.x - jet.lip_m.x, range);
      std::cout << "jet m3_s=" << jet.discharge_m3_s << " speed_m_s=" << jet.launch_m_s.x
                << " flight_s=" << jet.flight_s << " drop_m=" << jet.lip_m.z - jet.impact_m.z
                << '\n';
      require(range > 0.1 && range < 3 && jet.discharge_m3_s > 0.01, "weak jet");
    }
  }
  depth.fill(3.1);
  checked(water.reset(cfg, bed, depth));
  checked(water.step());
  require(water.read().waterfalls.empty() && water.read().east_m3_s[21] > 0,
          "submerged edge emitted jet");
  checked(water.reset(cfg, bed));
  checked(water.step());
  require(water.read().waterfalls.empty(), "dry edge emitted jet");
}

void extremes() {
  WaterGrid cfg{1, 2};
  cfg.cell_m = 0.1;
  ShallowWater water;
  checked(water.reset(cfg, std::array{-1e5, 1e5}, std::array{0., 100.}));
  for (int i = 0; i < 10; ++i) {
    checked(water.step());
    const auto v = water.read();
    validate(v);
    near(volume(v), 1, 1e-12);
    if (!i) {
      require(v.stats.substeps > 1 && v.waterfalls.size() == 1 &&
                  v.waterfalls.front().launch_m_s.y < 0,
              "reverse cliff or subcycling");
      std::cout << "extreme substeps=" << v.stats.substeps << " max_CFL=" << v.stats.max_courant
                << '\n';
    }
  }
  cfg.open_south = true;
  cfg.evaporation_m_s = 0.001;
  checked(water.reset(cfg, std::array{0., 0.}, std::array{0., 0.1}));
  for (int i = 0; i < 100000; ++i) {
    checked(water.step());
    validate(water.read());
  }
  near(volume(water.read()), 0, 0);
  std::cout << "100000 ticks dry decay, no nonfinite/subnormal channels\n";
}
} // namespace

void water() {
  // The optional face correction must conserve both donors, leave a
  // level surface at rest and never diffuse across a dry sill.
  WaterGrid bore{4, 1};
  bore.damp_wave_fronts = true;
  ShallowWater dam;
  const std::array sill{0., .25, 2., 0.};
  checked(dam.reset(bore, sill, std::array{1., .75, 0., 0.}));
  checked(dam.step());
  near(dam.read().east_m3_s[0], 0, 0);
  checked(dam.reset(bore, sill, std::array{1., .25, 0., 0.}));
  const double initial = volume(dam.read());
  checked(dam.step());
  const auto front = dam.read();
  validate(front);
  near(volume(front), initial, 1e-14);
  near(front.east_m3_s[0], -front.west_m3_s[1], 0);
  require(front.depth_m[1] > .26 && front.depth_m[2] == 0 && front.depth_m[3] == 0,
          "undamped front or leak through sill");

  Overwash shore;
  WaterGrid cell{2, 2};
  cell.evaporation_m_s = .24;
  const std::array bed{50000., 50001., 50001., 50001.};
  checked(shore.reset(cell, bed, std::array{.004, 0., 0., 0.}, 50000, 7, 1));
  near(shore.read().cells[0].last_wetted_height, .004, 1e-8);
  for (int tick = 0; tick < 180; ++tick) {
    checked(shore.step());
  }
  const auto view = shore.read();
  require(view.revision == 7 && view.tick == 180 && view.cells[1].wetness_decay == 0,
          "shore metadata or spill");
  near(view.cells[0].wetness_decay, .125, 1e-5);
  require(!shore.reset(cell, bed, {}, 50000, 8, 0) && shore.read().tick == 180,
          "invalid half-life");
  checked(shore.reset(cell, bed, {}, 50000, 8, 1));
  require(shore.read().cells[0].wetness_decay == 0 && shore.read().tick == 0,
          "stale shore history");
  hydraulic_oracles();
  basin();
  valley();
  const auto clear = stream(false);
  const auto rock = stream(true);
  require(rock.upstream > clear.upstream * 1.1 && rock.left > 0.1 && rock.right > 0.1 &&
              rock.wake < clear.wake * 0.5 && rock.strain > clear.strain * 1.5,
          "no split, backwater, wake or turbulence");
  waterfall();
  extremes();
}
} // namespace wind::nature::test
