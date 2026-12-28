#include "basin.hpp"
#include "failure.hpp"
#include "output.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numeric>
#include <string_view>

namespace wind::capture {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr render::Camera hero{{2.25F, 4.05F, 2.52F}, {0, 0, .18F}, 32};
constexpr int crest = 70, exposed = 210, late = exposed + 3 * half_life_ticks;

double ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void checked(world::Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}

struct Run {
  platform::GpuLock lock;
  render::Metrics metrics;
  render::Renderer renderer;
  fs::path out;
  std::vector<std::uint32_t> baseline;
  Clock::time_point edit_start{};
  double first_pixels_ms{};
  render::WaterTier tier{};
  std::uint64_t tick{};
  bool audit{}, temporal{};
  void advance(Basin& b) {
    if (tier == render::WaterTier::off) {
      b.advance();
    } else {
      ++tick;
    }
  }
  Run(fs::path folder, bool validate, bool views, bool taa)
      : out(std::move(folder)), temporal(taa) {
    render::Options options;
    options.validation = validate;
    options.image_height = views ? 540 : 1080;
    options.single_sample = (validate && !views) || temporal;
    checked(renderer.start(lock, options, metrics));
    if (!fs::create_directories(out)) {
      throw std::runtime_error("Use a fresh output directory");
    }
  }
  void draw(const Basin& basin, Shot* shot = nullptr, bool wet = true,
            const nature::OverwashView* control = nullptr) {
    const auto state = control ? *control : basin.water.read();
    render::Frame frame{basin.scene, shot ? shot->camera : hero,
                        tier == render::WaterTier::off ? state.tick : tick};
    frame.water_tier = tier;
    frame.water_audit = audit;
    frame.contact_offset_m = control && tier != render::WaterTier::off ? -1.F : 0.F;
    frame.overwash = &state;
    frame.terrain.wind = frame.terrain.meniscus = frame.terrain.caustics = false;
    frame.terrain.wetness = wet;
    frame.effects.taa = temporal;
    frame.effects.sun_elevation_deg = 31;
    checked(renderer.draw(frame, shot ? &shot->image : nullptr));
    if (shot) {
      shot->gpu_ms = metrics.gpu_ms;
      shot->frame_ms = metrics.frame_ms;
      shot->visible_draws = metrics.visible_draws;
    }
  }
  void capture(const Basin& b, const std::string& label, bool wet = true, bool triple = false,
               const nature::OverwashView* control = nullptr) {
    const auto start = Clock::now();
    std::array<Shot, 3> shots{};
    shots[0].camera = hero;
    shots[1].camera = {{-3.1F, 1.8F, 1.45F}, {0, 0, .18F}, 44};
    shots[2].camera = {{.1F, .3F, 7.F}, {0, 0, 0}, 64};
    const auto views = std::span(shots).first(triple ? 3U : 1U);
    for (auto& shot : views) {
      draw(b, &shot, wet, control);
      if (&shot == shots.data()) {
        if (label == "impact") {
          baseline = shot.image.rgba;
        } else if (label == "moved") {
          if (baseline == shot.image.rgba) {
            throw std::runtime_error("Unchanged offscreen rock edit");
          }
          first_pixels_ms = ms(edit_start);
        }
      }
    }
    const auto state = control ? *control : b.water.read();
    Json report = {{"world_hash", b.scene.world_hash},
                   {"revision", state.revision},
                   {"motion_tick", tier == render::WaterTier::off ? state.tick : tick},
                   {"wetness", wet},
                   {"samples", metrics.samples},
                   {"wind", false},
                   {"meniscus", false}};
    (void)write_capture(out / label, views, report, start);
    std::ofstream file(out / label / "field.f32", std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    if (tier != render::WaterTier::off) {
      const auto& image = shots.front().image;
      const auto write = [](auto& out_file, const auto& values) {
        const auto bytes = std::as_bytes(std::span(values));
        out_file.write(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
      };
      write(file, image.shore);
      std::ofstream flow(out / label / "flow.f32", std::ios::binary);
      flow.exceptions(std::ios::failbit | std::ios::badbit);
      write(flow, image.flow);
      if (label == "impact") {
        std::ofstream ids(out / label / "particles.f32", std::ios::binary);
        ids.exceptions(std::ios::failbit | std::ios::badbit);
        write(ids, image.columns);
      }
      return;
    }
    static_assert(sizeof(nature::ShoreCell) == 16);
    file.write(reinterpret_cast<const char*>(state.cells.data()),
               static_cast<std::streamsize>(state.cells.size_bytes()));
  }
  void proof(Json& report) {
    Basin basin(0);
    auto stale = basin.water.read();
    ++stale.revision;
    render::Frame bad{basin.scene, hero};
    bad.water_tier = tier;
    bad.overwash = &stale;
    bad.effects.taa = false;
    const auto rejected = renderer.draw(bad);
    if (rejected.code != "INVALID_OVERWASH") {
      checked(rejected);
      throw std::runtime_error("stale revision accepted");
    }
    report["stale_revision"] = rejected.code;
    const auto volume = [&] {
      const auto d = basin.water.water().depth_m;
      return std::accumulate(d.begin(), d.end(), 0.) * spacing * spacing;
    };
    const double initial = volume();
    double cfl = 0, drift = 0;
    std::size_t negative = 0;
    std::ofstream history(out / "history.f32", std::ios::binary);
    history.exceptions(std::ios::failbit | std::ios::badbit);
    Shot sweep{};
    sweep.camera = hero;
    std::vector<unsigned char> coverage(std::size_t{1920} * 1080);
    const auto count = static_cast<std::size_t>(tier);
    std::vector<bool> seen(count);
    double max_render_error = 0, fastest = 0;
    float slip = 0;
    std::uint64_t contacts = 0;
    for (int t = 0; t <= 600; ++t) {
      if (t) {
        advance(basin);
      }
      // Accumulate every tick, including the first impact between stills.
      draw(basin, &sweep);
      for (std::size_t i = 0; i < coverage.size(); ++i) {
        if (sweep.image.ids[i] != render::rock_id || sweep.image.terrain[i].wetness) {
          coverage[i] = 1;
        }
      }
      const auto state = basin.water.read();
      if (count) {
        const auto& image = sweep.image;
        std::fill(seen.begin(), seen.end(), false);
        if (image.columns.size() != 5 * count || !(image.particle_volume_m3 > 0)) {
          throw std::runtime_error("Missing particle diagnostics");
        }
        for (std::size_t i = 0; i < count; ++i) {
          const auto [x, y] = image.columns[i];
          const auto [vx, vy] = image.columns[i + count];
          const auto [id, h] = image.columns[i + 2 * count];
          const auto [bed, courant] = image.columns[i + 3 * count];
          const auto [hits, tangent] = image.columns[i + 4 * count];
          if (!(std::isfinite(hits + tangent) && hits >= 0 && hits <= 1800 && courant <= .82001F)) {
            throw std::runtime_error("Invalid collision or CFL");
          }
          if (t == 600) {
            contacts += static_cast<std::uint64_t>(hits);
            slip = std::max(slip, tangent);
          }
          if (!(std::isfinite(x + y + vx + vy + h + bed + courant) && h > 0 && x >= 0 && y >= 0 &&
                x <= 9.481F && y <= 9.481F && id >= 0 && id < static_cast<float>(count) &&
                std::floor(id) == id && !seen[static_cast<std::size_t>(id)])) {
            throw std::runtime_error("Invalid, lost or duplicate particle");
          }
          seen[static_cast<std::size_t>(id)] = true;
          cfl = std::max(cfl, static_cast<double>(courant));
          fastest = std::max(fastest, static_cast<double>(std::hypot(vx, vy)));
        }
        const double mass =
            static_cast<double>(std::ranges::count(seen, true)) * image.particle_volume_m3;
        if (!t) {
          report["particle_m3"] = mass;
        }
        drift = std::max(drift, std::abs(mass / report.at("particle_m3").get<double>() - 1));
        double sum = 0;
        for (std::size_t i = 0; i < image.shore.size(); ++i) {
          const auto& cell = image.shore[i];
          const auto& v = image.flow[i];
          if (!std::isfinite(cell[0] + cell[1] + cell[2] + cell[3] + v[0] + v[1] + v[2] + v[3]) ||
              cell[1] < 0) {
            throw std::runtime_error("Invalid reconstructed column");
          }
          sum += cell[1];
        }
        max_render_error = std::max(max_render_error, std::abs(sum * .04 * .04 / mass - 1));
        history.write(reinterpret_cast<const char*>(image.shore.data()),
                      static_cast<std::streamsize>(image.shore.size() * 16));
      } else {
        const auto v = basin.water.water();
        for (double d : v.depth_m) {
          if (!std::isfinite(d)) {
            throw std::runtime_error("Nonfinite depth");
          }
          if (d < 0) {
            ++negative;
          }
        }
        cfl = std::max(cfl, v.stats.max_courant);
        drift = std::max(drift, std::abs(volume() / initial - 1));

        history.write(reinterpret_cast<const char*>(state.cells.data()),
                      static_cast<std::streamsize>(state.cells.size_bytes()));
      }
      if (t == 0) {
        capture(basin, "before");
      }
      if (t == 36) {
        capture(basin, "impact", true, true);
      }
      if (t == crest) {
        capture(basin, "crest");
      }
      if (t == exposed) {
        capture(basin, "exposed");
        capture(basin, "dry", false);
        // Keep XY, water, illumination and strength identical. Move only
        // the recorded contact plane below the exposed material.
        auto lowered = state;
        std::vector<nature::ShoreCell> cells(state.cells.begin(), state.cells.end());
        for (auto& c : cells) {
          c.last_wetted_height -= 1;
        }
        lowered.cells = cells;
        capture(basin, "lowered", true, false, &lowered);
      }
      if (t == late) {
        capture(basin, "late");
      }
    }
    if (count) {
      capture(basin, "settled");
      report["contacts"] = contacts;
      report["max_slip_m_s"] = slip;
      report["max_render_error"] = max_render_error;
      report["fastest_m_s"] = fastest;
    }
    report["physics"] = {{"ticks", 600},
                         {"negative", negative},
                         {"cfl", cfl},
                         {"relative_error", drift},
                         {"initial_m3", initial}};
    std::ofstream mask(out / "ever-covered-or-wet.u8", std::ios::binary);
    mask.exceptions(std::ios::badbit | std::ios::failbit);
    mask.write(reinterpret_cast<const char*>(coverage.data()),
               static_cast<std::streamsize>(coverage.size()));
    edit_start = Clock::now();
    Basin moved(18);
    tick = 0;
    for (int t = 0; t < 36; ++t) {
      advance(moved);
      if (count) {
        draw(moved);
      }
    }
    capture(moved, "moved", true, true);
    report["e2e_change_to_png_ms"] = ms(edit_start);
    report["e2e_change_to_window_ms"] = first_pixels_ms;
  }
  void movie(Basin& b) {
    std::ofstream raw(out / "frames.rgba", std::ios::binary);
    raw.exceptions(std::ios::badbit | std::ios::failbit);
    Shot shot{};
    shot.camera = hero;
    for (int t = 0; t < 480; ++t) {
      if (t) {
        advance(b);
      }
      draw(b, &shot);
      const auto bytes = std::as_bytes(std::span(shot.image.rgba));
      raw.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    }
  }
  void benchmark(Basin& b, Json& report) {
    std::array cycles{Basin(0), Basin(0), Basin(0)};
    std::vector<std::array<double, 8>> samples(1800);
    std::vector<std::array<double, 6>> stages(1800);
    for (int i = 0; i < 300; ++i) {
      advance(b);
      draw(b);
    }
    checked(renderer.collect());
    checked(renderer.collect());
    std::size_t done = 0;
    const auto record = [&] {
      auto& row = samples.at(done++);
      stages[done - 1] = metrics.sph_ms;
      row[1] = metrics.gpu_ms;
      row[2] = metrics.field_upload_ms;
      row[3] = metrics.snapshot_ms;
      row[4] = metrics.surface_ms;
      row[7] = metrics.opaque_ms;
    };
    const auto start = Clock::now();
    for (std::size_t i = 0; i < samples.size(); ++i) {
      if (i % 600 == 0) {
        tick = 0;
      }
      auto& basin = cycles.at(i / 600);
      const auto begin = Clock::now();
      advance(basin);
      samples[i][6] = ms(begin);
      draw(basin);
      samples[i][0] = ms(begin);
      samples[i][5] = metrics.prepare_ms;
      if (i >= 2) {
        record();
      }
    }
    for (int flight = 0; flight < 2; ++flight) {
      checked(renderer.collect());
      record();
    }
    report["fps"] = 1800000 / ms(start);
    if (tier != render::WaterTier::off) {
      report["stages_ms"] = stages;
    }
    report["timings_ms"] = samples;
  }
};
} // namespace

int overwash(std::span<char*> args) try {
  const bool taa = args.size() == 8 && std::string_view(args[6]) == "--water-aa" &&
                   std::string_view(args[7]) == "taa";
  if (taa) {
    args = args.first(6);
  }
  if ((args.size() != 4 && args.size() != 6) || std::string_view(args[1]) != "--headless") {
    return 2;
  }
  const std::string_view mode = args[2];
  if (mode != "proof" && mode != "movie" && mode != "benchmark" && mode != "views") {
    return 2;
  }
  render::WaterTier tier{};
  if (args.size() == 6) {
    if (std::string_view(args[4]) != "--water-particles") {
      return 2;
    }
    const std::string_view quality = args[5];
    if (quality == "64k") {
      tier = render::WaterTier::k64;
    } else if (quality == "128k") {
      tier = render::WaterTier::k128;
    } else if (quality == "250k") {
      tier = render::WaterTier::k250;
    } else {
      return 2;
    }
  }
  const bool validate = mode == "proof" || mode == "views";
  if (taa && mode == "proof") {
    return 2;
  }
  Run run(args[3], validate, mode == "views", taa);
  run.tier = tier;
  run.audit = tier != render::WaterTier::off && mode != "movie";
  Json report = {{"mode", mode},
                 {"particles", static_cast<std::uint32_t>(tier)},
                 {"taa", taa},
                 {"binary", binary_hash()},
                 {"half_life_ticks", half_life_ticks},
                 {"spacing_m", tier != render::WaterTier::off ? spacing / 3 : spacing},
                 {"side", tier != render::WaterTier::off ? side * 3 - 2 : side}};
  Basin b(0);
  if (mode == "proof") {
    run.proof(report);
  }
  if (mode == "movie") {
    run.movie(b);
  }
  if (mode == "benchmark") {
    run.benchmark(b, report);
  }
  if (mode == "views") {
    for (int i = 0; i < crest; ++i) {
      run.advance(b);
      if (run.audit) {
        run.draw(b);
      }
    }
    run.capture(b, "views", true, true);
  }
  checked(run.renderer.shutdown());
  const auto& m = run.metrics;
  report.update(Json{{"device", m.device},
                     {"samples", m.samples},
                     {"taa_frames", m.taa_frames},
                     {"validation", m.validate_sync},
                     {"errors", m.validation_errors},
                     {"warnings", m.validation_warnings},
                     {"sync", m.sync_errors},
                     {"peak_bytes", m.peak_bytes},
                     {"budget_checks", m.budget_checks},
                     {"frames", m.completed_frames},
                     {"width", m.render_width},
                     {"height", m.render_height}});
  write_report(run.out, report);
  if ((validate && !m.validate_sync) || m.validation_errors || m.validation_warnings ||
      m.sync_errors) {
    return 3;
  }
  std::cout << Json{{"schema", 1},
                    {"status", "ok"},
                    {"code", "OK"},
                    {"exit_code", 0},
                    {"mode", mode},
                    {"frames", m.completed_frames},
                    {"binary", report["binary"]}}
                   .dump()
            << '\n';
  return 0;
} catch (const Failure& failure) {
  std::cerr << failure.status.code << " " << failure.what() << '\n';
  return failure.status.exit_code;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 3;
}
} // namespace wind::capture
