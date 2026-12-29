#include "basin.hpp"
#include "failure.hpp"
#include "fingerprint.hpp"
#include "output.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::capture {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr render::Camera hero{{3.25F, 3.55F, 3.15F}, {-1.F, 0, -.52F}, 41};
constexpr render::Camera lip{{4.08F, 3.34F, .56F}, {.74F, .22F, -1.54F}, 49};
constexpr render::Camera rocks{{-.28F, 1.71F, 2.25F}, {-1.88F, .1F, 0}, 39};
constexpr render::Camera vista{{4.42F, 1.1F, .82F}, {.42F, .05F, -.53F}, 78};
constexpr render::Rapids falls{true, true, 1, 1.65F};

// One continuous dolly under the arch, towards the plunge pool and up over the lip.
// Keep focal length and sunlight fixed throughout the exposure change.
render::Camera travel(float time) {
  constexpr auto pi = std::numbers::pi_v<float>;
  const float t = .5F - .5F * std::cos(time * pi);
  const float arc = std::sin(t * pi);
  const float lift = std::clamp((t - .43F) / .57F, 0.F, 1.F);
  const float rise = lift * lift * (3 - 2 * lift);
  const world::Vec3 eye{8.F - 9.4F * t, .19F + 1.06F * arc, 1.48F - .95F * arc + 1.27F * rise};
  return {
      eye,
      {eye.x - 4.2F, eye.y - .24F - 1.15F * arc, eye.z - .78F - 2.24F * arc * arc + .29F * rise},
      68};
}

void check(world::Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}
void bytes(std::ofstream& file, const auto& values) {
  auto data = std::as_bytes(std::span(values));
  file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!file) {
    throw std::runtime_error("Failed to write rapids sample");
  }
}
void save(const fs::path& path, const auto& values) {
  std::ofstream file(path, std::ios::binary);
  bytes(file, values);
}

// Only the mesh, initial depths and open boundary conditions are prescribed.
// No emitter, river spline or flow map is part of this fixture.
struct Reach {
  world::Snapshot scene;
  nature::Overwash water;
  bool dry_bed{};
  std::vector<render::RiverRock> scans;
  Reach(bool step, bool stones, bool wall = false, float shift = 0, bool optics = false,
        bool dry = false, bool valley = false)
      : dry_bed(dry) {
    scene.revision = 33U + 64U * unsigned(valley) + 32U * unsigned(dry) + 16U * unsigned(optics) +
                     unsigned(step) + 2U * unsigned(stones) + 4U * unsigned(wall) +
                     8U * unsigned(shift != 0);
    scene.world_hash = "rapids-" + std::to_string(scene.revision);
    std::array<std::shared_ptr<world::TerrainChunkMesh>, 4> chunks;
    for (unsigned i = 0; i < 4; ++i) {
      chunks[i] = std::make_shared<world::TerrainChunkMesh>();
      chunks[i]->id = i;
      scene.chunks[i] = chunks[i];
    }
    if (stones) {
      // Centers in metres, uniform scale and yaw in radians. Keep dense
      // silhouettes close to the camera and use the coarse LOD on the rim.
      scans = {{0, 1, {-2.15F, shift, .085F}, .94F, 1.08F},
               {1, 2, {-3.1F, -1.47F, -.035F}, .47F, -.44F},
               {3, 2, {-1.4F, 1.4F, .028F}, 1.06F, .76F},
               {2, 2, {-.64F, -1.72F, .11F}, .54F, .56F},
               {4, 1, {-3.44F, 1.66F, -.015F}, 4.35F, -.93F},
               {5, 0, {-2.9F, .89F, -.12F}, 6.1F, .84F},
               {4, 1, {-1.1F, -.73F, -.18F}, 2.4F, 1.23F},
               {5, 1, {-3.7F, -.65F, -.16F}, 4.6F, -.41F},
               {1, 2, {-6.24F, -1.55F, .48F}, 1.31F, .24F},
               {2, 2, {-6.28F, 2.24F, .68F}, 1.39F, -.67F},
               {0, 2, {-2.56F, -4.24F, .85F}, 2.18F, 1.17F},
               {2, 2, {-1.8F, 4.35F, .56F}, 1.48F, 1.34F}};
      if (step) {
        scans.insert(scans.end(),
                     {{1, 2, {.26F, -3.11F, -.44F}, 1.27F, 1.28F},
                      {3, 2, {.09F, 3.37F, .16F}, 2.72F, .67F},
                      {0, 2, {.44F, -2.62F, -1.67F}, 1.92F, -.16F},
                      {2, 2, {.72F, 2.55F, -1.9F}, 1.07F, .44F},
                      // Use a rounded bank on the valley route. The flat-topped
                      // scan forms a small, isolated pool above the outflow.
                      valley ? render::RiverRock{0, 1, {2.92F, -3.04F, -2.61F}, 1.88F, .09F}
                             : render::RiverRock{1, 2, {2.72F, -3.22F, -2.63F}, 1.24F, .83F},
                      {4, 2, {2.36F, 1.7F, -2.94F}, 6.2F, .73F},
                      // Continue the canyon beyond the open boundary. Keep
                      // the inlet clear of the support of each convex hull.
                      {0, 2, {-5.58F, -.42F, .23F}, 1.13F, .12F},
                      {2, 2, {-5.81F, -1.96F, .42F}, .78F, .0F},
                      {3, 2, {-5.23F, 1.19F, .17F}, 1.31F, 0.F},
                      {4, 2, {-5.17F, 2.4F, .23F}, 4.51F, 0.F},
                      {3, 2, {-5.36F, -3.45F, .43F}, 1.6F, .0F}});
      }
    }
    if (valley) {
      // Scan-built arch downstream of the particle grid. No overhead triangle
      // crosses the solver's single-valued bed or changes the hydraulic head.
      scans.insert(scans.end(), {{1, 1, {6.93F, -2.54F, .06F}, 1.29F, -.16F},
                                 {1, 1, {6.95F, 2.62F, .25F}, 1.34F, .21F},
                                 {2, 1, {6.86F, -2.61F, 1.54F}, 1.27F, .37F},
                                 {0, 0, {6.86F, 2.53F, 1.72F}, 1.91F, -.19F},
                                 {5, 0, {6.93F, 0, 2.85F}, 42.F, .08F}});
    }
    const auto bed = [=](double x, double y) {
      double z = optics ? (x < 0 ? -1. : -.10) : -.27;
      if (stones) {
        z += .018 * std::sin(12 * x + 3 * y) * std::cos(16 * y) + .011 * std::sin(29 * y - 8 * x);
      }
      double bank = std::abs(y) - 3.25 + .13 * std::sin(3 * x + y) + .07 * std::cos(6 * y - x);
      if (step && stones) {
        double crag = std::abs(y + .16 * std::sin(5 * x)) - 1.95 + .11 * std::cos(9 * y + x);
        double rim = 1.65 * crag - 1.12 * std::abs(x) + .095 * std::cos(11 * x + 2 * y) +
                     .046 * std::cos(17 * y);
        z = std::max(z - (x > 0 ? 3 : 0), rim);
      } else if (step && x > 0) {
        z -= 3;
      }
      return std::max(z, bank * 1.28 - (step && x > 0 ? 3 : 0));
    };
    // A shared vertex gets the same tangent on either side of the waterline.
    // Take one-sided differences at the cliff so its vertical face stays sharp.
    auto bank_normal = [&](world::Vec3 pt) {
      const double x = pt.x, y = pt.y;
      double left = x - spacing, right = x + spacing;
      if (step) {
        if (x > 0 || (x == 0 && pt.z < bed(0, y) - .001)) {
          left = std::max(.0001, left);
        } else {
          right = std::min(0., right);
        }
      }
      const double u = (left + right) * .5;
      const double nx = (bed(left, y) - bed(right, y)) / (right - left);
      const double ny = (bed(u, y - spacing) - bed(u, y + spacing)) / (2 * spacing);
      const double length = std::hypot(nx, ny, 1.);
      return world::Vec3{float(nx / length), float(ny / length), float(1 / length)};
    };
    auto quad = [&](unsigned chunk, std::array<world::Vec3, 4> points, world::Vec3 normal) {
      auto& mesh = *chunks.at(chunk);
      auto k = static_cast<std::uint32_t>(mesh.positions.size());
      for (auto pt : points) {
        mesh.positions.push_back(pt);
        const bool bank =
            stones && normal.z > 0 && std::abs(pt.x) < 4.75F && std::abs(pt.y) < 4.75F;
        mesh.normals.push_back(bank ? bank_normal(pt) : normal);
        mesh.shore.push_back({chunk == 0 ? 0.F : 1.6F});
      }
      auto mat = chunk == 0 ? render::rock_id : render::terrain_id;
      mesh.triangles.push_back({{k, k + 1, k + 2}, mat});
      mesh.triangles.push_back({{k, k + 2, k + 3}, mat});
    };
    std::vector<double> bed_samples, depth;
    for (int j = 0; j < side; ++j) {
      for (int i = 0; i < side; ++i) {
        const double x = (i - 39.5) * spacing, y = (j - 39.5) * spacing;
        double level = step && x > 0 ? -3 : 0;
        bed_samples.push_back(bed(x, y));
        depth.push_back(dry ? 0. : std::max(0., level - bed(x, y)));
        if (i == side - 1 || j == side - 1) {
          continue;
        }
        auto pt = [&](double u, double v) {
          return world::Vec3{float(u), float(v), float(bed(u, v))};
        };
        auto a = pt(x, y), b = pt(x + spacing, y), c = pt(x + spacing, y + spacing),
             d = pt(x, y + spacing);
        if (i == 0 && step && stones && !valley) {
          // Share the bed edge exactly. A fixed-height skirt leaves a crack
          // below the inlet when the pebble relief rises above its edge.
          const world::Vec3 west_a{-4.76F, a.y, -.16F}, west_d{-4.76F, d.y, -.16F};
          quad(1, {west_a, a, d, west_d}, {0, 0, 1});
        }
        if (step && i == 39) {
          auto e = pt(0, y), f = pt(0, y + spacing), g = e, h = f;
          g.z = float(bed(.0001, y));
          h.z = float(bed(.0001, y + spacing));
          quad(1, {a, e, f, d}, {0, 0, 1});
          quad(0, {e, g, h, f}, {1, 0, 0});
          quad(2, {g, b, c, h}, {0, 0, 1});
        } else {
          double nx = (a.z - b.z + d.z - c.z) / (2 * spacing),
                 ny = (a.z - d.z + b.z - c.z) / (2 * spacing);
          double length = std::hypot(nx, ny, 1);
          quad(!optics && std::max({a.z, b.z, c.z, d.z}) > level - .18 ? 0U
               : x < 0                                                 ? 1U
               : y < 0                                                 ? 2U
                                                                       : 3U,
               {a, b, c, d}, {float(nx / length), float(ny / length), float(1 / length)});
        }
      }
    }
    // Continue the canyon beyond the hydraulic patch to close the horizon.
    for (int j = -86; j < 86; ++j) {
      for (int i = -86; i < 86; ++i) {
        if (i >= -40 && i < 40 && j >= -40 && j < 40) {
          continue;
        }
        auto cliff = [step, stones, valley, &bed](int u, int v) {
          double x = u * .119, y = v * .119;
          double d = std::max(std::abs(x), std::abs(y)) - 4.76;
          double z = std::min(4., 1.4 * d) + .46 * std::sin(2 * x + 3 * y) +
                     .34 * std::sin(4 * y - 2 * x) + .12 * std::cos(16 * x + y) +
                     .12 * std::sin(21 * y);
          if (valley) {
            // A rounded rim with irregular buttresses. Keep the inlet, scanner
            // contacts and SPH domain unchanged.
            const double wall_height = std::clamp(d / 3.8, 0., 1.);
            z = 4.1 * wall_height * (2 - wall_height) + .42 * std::sin(.83 * x + 1.63 * y) +
                .28 * std::cos(2.4 * y - 1.76 * x) + .10 * std::cos(4.7 * x + y) +
                .055 * std::sin(6.7 * y + x);
          }
          if (u <= -40) {
            z += .55;
            if (step && stones) {
              // Join the inlet at the bed and let the rim climb behind the scans.
              const double run = std::clamp((-4.76 - x) * 1.75, 0., 1.);
              z = -.16 + run * (z + .16);
            }
          }
          if (std::abs(v) >= 40) {
            z += valley ? 1.75 * std::min(1., (std::abs(v) - 40) * .08) : 1.75;
          }
          if (valley && std::abs(u) > 40) {
            // Open a sightline upstream to the distant ridges and leave
            // clearance under the downstream arch. Keep the inlet seam fixed.
            const double width = x < 0 ? 4.7 : 2.7;
            const double w = std::clamp(2. - std::abs(y) * 2 / width, 0., 1.);
            z *= 1 - (x < 0 ? .92 : .52) * w * w * (3 - 2 * w) * std::min(1., d);
          }
          z += x > 0 && step ? -3 : 0;
          if (valley && d < 1.65) {
            // Join the canyon to the actual edge vertices of the hydraulic
            // patch. Each side has 79 cells and a split at the lip. Fade
            // the small difference in spacing into the outer apron.
            const auto edge = [](int cell) {
              return cell == 0 ? 0. : std::copysign((std::abs(cell) - .5) * spacing, cell);
            };
            const auto sx = edge(u), sy = edge(v);
            const auto bx = std::clamp(sx, -4.74, 4.74), by = std::clamp(sy, -4.74, 4.74);
            const double rim = v == 0 ? .5 * (bed(bx, -.06) + bed(bx, .06)) : bed(bx, by);
            const double t = std::max(0., d / 1.65);
            const double w = t * t * (3 - 2 * t);
            x = std::lerp(sx, x, w);
            y = std::lerp(sy, y, w);
            z = std::lerp(rim, z, w);
          }
          return world::Vec3{float(x), float(y), float(z)};
        };
        auto a = cliff(i, j), b = cliff(i + 1, j), c = cliff(i + 1, j + 1), d = cliff(i, j + 1);
        double nx = (a.z - b.z + d.z - c.z) / .238, ny = (a.z - d.z + b.z - c.z) / .238;
        double length = std::hypot(nx, ny, 1);
        quad(0, {a, b, c, d}, {float(nx / length), float(ny / length), float(1 / length)});
      }
    }
    if (!valley) {
      for (int i = -40; i < 40; ++i) {
        auto a = .119F * float(i), b = a + .119F;
        if (!(stones && step)) {
          quad(0, {{{-4.75F, a, -2}, {-4.75F, b, -2}, {-4.75F, b, 1.25F}, {-4.75F, a, 1.25F}}},
               {1, 0, 0});
        }
        for (float y : {-4.75F, 4.75F}) {
          quad(0, {{{a, y, -5}, {b, y, -5}, {b, y, 1.85F}, {a, y, 1.85F}}},
               {0, y > 0 ? -1.F : 1.F, 0});
        }
      }
    }
    if (wall) {
      quad(0, {{{-15, 3.12F, -10}, {-15, 3.12F, 10}, {15, 3.12F, 10}, {15, 3.12F, -10}}},
           {0, 1, 0});
    }
    nature::WaterGrid grid{side, side, {-4.8, -4.8}, spacing};
    grid.open_west = grid.open_east = true;
    if (!water.reset(grid, bed_samples, depth, 0, scene.revision, 1)) {
      throw std::runtime_error("Invalid reach");
    }
  }
};

struct DiveProbe {
  const nature::LakeWaveField* contacts{};
  bool absorption{true};
};

struct Trial {
  platform::GpuLock lock;
  render::Metrics m;
  render::Renderer renderer;
  fs::path root;
  Json report;
  render::Effects light;
  std::vector<std::uint32_t> baseline;
  Clock::time_point edit_start{};
  Trial(const fs::path& folder, bool validation, unsigned height) : root(folder) {
    if (!fs::create_directories(root)) {
      throw std::runtime_error("Use a fresh output directory");
    }
    render::Options options;
    options.validation = validation;
    options.image_height = height;
    options.single_sample = true;
    check(renderer.start(lock, options, m));
  }
  [[nodiscard]] Json switches() const {
    return {{"gi", light.gi},
            {"contact_shadows", light.contacts},
            {"sun_elevation_deg", light.sun_elevation_deg},
            {"fog", light.fog},
            {"clouds", light.fog && light.clouds},
            {"spray_light", light.fog && light.spray_light},
            {"bloom", light.bloom},
            {"auto_exposure", light.auto_exposure},
            {"volume_shadows", light.fog && light.volume_shadows},
            {"spray_layer", light.spray_layer},
            {"horizon", light.horizon}};
  }
  void draw(const Reach& reach, render::Rapids effects, unsigned tick, render::Camera camera,
            render::Readback* image = nullptr, bool taa = false, bool audit = true,
            DiveProbe probe = {}) {
    const auto state = reach.water.read();
    render::Frame frame{reach.scene, camera, tick};
    frame.water_tier = reach.dry_bed ? render::WaterTier::off : render::WaterTier::k250;
    frame.overwash = &state;
    frame.rapids = effects;
    frame.river_rocks = reach.scans;
    frame.water_sill_m = .035F;
    frame.water_audit = audit;
    frame.effects = light;
    frame.effects.taa = taa;
    frame.terrain.water_probe = audit;
    frame.terrain.wind = false;
    frame.terrain.absorption = probe.absorption;
    frame.waves = probe.contacts;
    check(renderer.draw(frame, image));
  }
  [[nodiscard]] Json setup(const Reach& reach) const {
    auto metadata = switches();
    metadata["revision"] = reach.scene.revision;
    metadata["world_hash"] = reach.scene.world_hash;
    auto& instances = metadata["river_rocks"] = Json::array();
    for (const auto& a : reach.scans) {
      instances.push_back({{"asset", render::river_materials.at(a.layer)},
                           {"lod", a.lod},
                           {"center_m", {a.center.x, a.center.y, a.center.z}},
                           {"scale", a.scale},
                           {"yaw_rad", a.yaw}});
    }
    return metadata;
  }
  void still(const Reach& reach, render::Rapids effects, unsigned tick, const std::string& name,
             render::Camera camera = hero, bool triple = false, DiveProbe probe = {}) {
    auto start = Clock::now();
    std::array<Shot, 3> shots{};
    shots[0].camera = camera;
    shots[1].camera = light.horizon ? travel(0) : rocks;
    shots[2].camera = light.horizon ? travel(.75F) : lip;
    auto span = std::span(shots).first(triple ? 3U : 1U);
    for (auto& shot : span) {
      draw(reach, effects, tick, shot.camera, &shot.image, false, true, probe);
      shot.gpu_ms = m.gpu_ms;
      shot.frame_ms = m.frame_ms;
      shot.visible_draws = m.visible_draws;
    }
    if (name == "main") {
      baseline = shots[0].image.rgba;
    }
    if (name == "moved") {
      if (baseline == shots[0].image.rgba) {
        throw std::runtime_error("No pixel delta after moving rock");
      }
      // Offscreen rendercheck has no client window.
      report["e2e_change_to_window_ms"] = nullptr;
      report["e2e_change_to_readback_ms"] =
          std::chrono::duration<double, std::milli>(Clock::now() - edit_start).count();
    }
    auto dir = root / name;
    auto metadata = setup(reach);
    metadata["motion_tick"] = tick;
    if (name.starts_with("dive-")) {
      const auto& image = shots.front().image;
      metadata["particles"] = image.columns.size() / 5;
      metadata["absorption"] = probe.absorption;
      metadata["adaptive_diagonal"] = probe.contacts != nullptr;
      metadata["eye_head_m"] = image.water_level_m ? Json(*image.water_level_m) : Json(nullptr);
    }
    (void)write_capture(dir, span, std::move(metadata), start);
    if (name == "moved") {
      report["e2e_change_to_png_ms"] =
          std::chrono::duration<double, std::milli>(Clock::now() - edit_start).count();
    }
    auto& data = shots.front().image;
    save(dir / "shore.f32", data.shore);
    save(dir / "flow.f32", data.flow);
    save(dir / "details.f32", data.whitewater);
    if (triple && name == "main") {
      // Export actual triangle corners for the independent Cycles reference.
      std::ofstream terrain(dir / "terrain.f32", std::ios::binary);
      for (const auto& chunk : reach.scene.chunks) {
        for (const auto& tri : chunk->triangles) {
          for (auto k : tri.indices) {
            const auto v = chunk->positions[k];
            const auto n = chunk->normals[k];
            bytes(terrain, std::array{v.x, v.y, v.z, n.x, n.y, n.z});
          }
        }
      }
    }
    if (triple) {
      save(dir / "particles.f32", data.columns);
      save(dir / "flights.f32", data.flights);
    }
  }
  void dive() {
    Reach stream(true, true);
    auto clear = falls;
    clear.sediment = 0;
    nature::LakeWaveField contacts;
    if (!contacts.reset({side, side, {-4.8, -4.8}, spacing},
                        std::vector<double>(std::size_t{side} * side, .27))) {
      throw std::runtime_error("Invalid contact field");
    }
    for (unsigned tick = 0; tick < 150; ++tick) {
      draw(stream, clear, tick, hero);
      if (!contacts.step({})) {
        throw std::runtime_error("Contact clock failed");
      }
    }
    // Both eyes lie inside cells, away from extrapolated banks. Reuse the
    // identical reconstructed field for all shots, including both topologies.
    constexpr render::Camera upper{{-2.92F, .12F, -.02F}, {-1.92F, .12F, .19F}, 92};
    constexpr render::Camera lower{{2.12F, .12F, -3.11F}, {1.12F, .12F, -2.9F}, 92};
    still(stream, clear, 150, "dive-upper", upper);
    still(stream, clear, 150, "dive-upper-off", upper, false, {nullptr, false});
    still(stream, clear, 150, "dive-air", {{2.12F, .12F, -1.65F}, {3.32F, .12F, -3.F}, 72});
    still(stream, clear, 150, "dive-dry", {{5.06F, .12F, -1.05F}, {2.12F, .12F, -3.F}, 72});
    // Enable the contact-coupled mesh without introducing another SPH step.
    still(stream, clear, 150, "dive-lower", lower, false, {&contacts});
    still(stream, clear, 150, "dive-lower-off", lower, false, {&contacts, false});
  }
  void movie(bool taa, bool demo, bool daylight) {
    Reach stream(true, true);
    render::Readback image;
    std::ofstream video(root / "frames.rgba", std::ios::binary);
    std::ofstream mask(root / "mask.u8", std::ios::binary);
    std::vector<std::uint8_t> moving;
    render::Rapids effects{true, true, 1, 1.65F};
    for (unsigned t = 0; t < 540; ++t) {
      const int i = static_cast<int>(t) - 60;
      float pan = float(std::clamp(std::max(120 - i, i - 359), 0, 120)) / 120.F;
      auto camera = rocks;
      if (daylight) {
        const float u = float(std::max(i, 0)) / 479.F;
        pan = .5F - .5F * std::cos(6.2831853F * u);
        light.sun_elevation_deg = 31 + 28 * u;
        camera.eye.y += .45F * pan;
      }
      camera.target.x += .85F * pan;
      if (demo) {
        if (i >= 240) {
          camera = lip;
        }
        effects.sediment = std::clamp((float(i) - 60) / 90.F, 0.F, 1.F);
      }
      draw(stream, effects, t, camera, i >= 0 ? &image : nullptr, taa, false);
      if (i < 0) {
        continue;
      }
      bytes(video, image.rgba);
      if (demo && i >= 240) {
        moving.resize(image.ids.size());
        for (std::size_t k = 0; k < moving.size(); ++k) {
          moving[k] = static_cast<std::uint8_t>(image.ids[k]);
        }
        bytes(mask, moving);
      } else if (!demo && i >= 120 && i < 360) {
        moving.resize(image.ids.size());
        for (std::size_t k = 0; k < moving.size(); ++k) {
          moving[k] = image.ids[k] == 2 && image.terrain[k].reactive
                          ? 2
                          : static_cast<std::uint8_t>(image.ids[k] == 6 ? 6 : 0);
        }
        bytes(mask, moving);
      }
      if (daylight) {
        report["sun_degrees"].push_back(light.sun_elevation_deg);
        report["gi_pixels"].push_back(image.gi_pixels);
      }
      report["trajectory"].push_back(
          {i, pan, std::ranges::count(image.ids, 9U), std::ranges::count(image.ids, 10U)});
    }
  }
  void pairs(const Reach& stream) {
    // Reuse the same reconstructed particles and the same exposure. A
    // second simulation launch would also change the order of splat sums.
    const auto fixed = light;
    light.fog = light.clouds = light.bloom = light.spray_light = false;
    still(stream, falls, 150, "before", vista, true);
    light = fixed;
    still(stream, falls, 150, "after", vista, true);
    const auto isolate = [&](const char* name, bool render::Effects::* flag,
                             bool all_views = false) {
      light.*flag = false;
      still(stream, falls, 150, name, vista, all_views);
      light = fixed;
    };
    isolate("no-fog", &render::Effects::fog);
    isolate("no-clouds", &render::Effects::clouds, true);
    isolate("no-bloom", &render::Effects::bloom);
    isolate("no-spray-light", &render::Effects::spray_light);
    still(stream, falls, 150, "repeat", vista);
    // Keep material shading and transmission fixed. Only remove the CSM
    // shadow term inside the air column for the light-shaft comparison.
    isolate("no-volume-shadows", &render::Effects::volume_shadows, true);
    // Aim through the impact plume at both clear sky and solid receivers.
    constexpr render::Camera beneath{{2.83F, -.58F, -2.25F}, {1.67F, -.42F, -1.37F}, 87};
    still(stream, falls, 150, "beneath", beneath);
    light.spray_light = false;
    still(stream, falls, 150, "beneath-control", beneath);
    light = fixed;
    light.spray_layer = false;
    still(stream, falls, 150, "receiver", beneath);
    light = fixed;
  }
  void sequence(const Reach& stream, const std::string& name, bool film = false) {
    const bool live = name == "live", control = name == "control";
    const auto output = control ? "no-bloom.rgba" : live ? "live.rgba" : "frames.rgba";
    std::ofstream video(root / output, std::ios::binary);
    std::ofstream masks, depth, decisions;
    if (!film && !control) {
      decisions.open(root / (live ? "live-taa.u8" : "taa.u8"), std::ios::binary);
      masks.open(root / (live ? "live-mask.u8" : "mask.u8"), std::ios::binary);
      depth.open(root / (live ? "live-depth.f32" : "depth.f32"), std::ios::binary);
    }
    render::Readback image;
    std::vector<std::uint8_t> ids;
    const auto base = film ? travel(0) : vista;
    // Reset and prime both TAA paths identically before recording the first
    // Halton period. The held and panning halves share continuous history.
    draw(stream, falls, 150, base, nullptr, false, false);
    // Settle the meter under the arch before starting the dolly.
    const auto warmup = film ? 240U : 16U;
    for (unsigned i = 0; i < warmup; ++i) {
      draw(stream, falls, 150, base, nullptr, true, false);
    }
    report["warmup"][name] = warmup;
    const auto accumulated = m.taa_frames;
    for (unsigned i = 0; i < (film ? 480U : 64U); ++i) {
      auto camera = film ? travel(float(i) / 479) : vista;
      if (!film && i >= 32) {
        const float delta = float(i - 31) * .001F;
        camera.eye.y += delta;
        camera.target.y += delta;
      }
      const auto tick = film || live ? 151 + i : 150U;
      draw(stream, falls, tick, camera, &image, true, false);
      bytes(video, image.rgba);
      Json row{
          {"motion_tick", tick},
          {"camera_pose", pose(camera, image.far_clip)},
          {"active_spray", std::ranges::count(image.ids, 10U)},
          {"active_bands", std::ranges::count(image.ids, 9U)},
          {"far_pixels", std::ranges::count_if(image.depth_m, [](float z) { return z >= 1024; })}};
      add_optics(row, image);
      if (!film) {
        ids.resize(image.ids.size());
        std::ranges::transform(image.ids, ids.begin(),
                               [](auto id) { return static_cast<std::uint8_t>(id); });
        Fingerprint geometry;
        geometry.update(std::as_bytes(std::span(ids)));
        geometry.update(std::as_bytes(std::span(image.depth_m)));
        row["geometry"] = geometry.result();
        if (control) {
          if (report.at("trajectory").at(i).at("geometry") != row.at("geometry")) {
            throw std::runtime_error("Mismatched geometry in bloom control");
          }
        } else {
          bytes(masks, ids);
          bytes(decisions, image.taa_decisions);
          bytes(depth, image.depth_m);
        }
      }
      report[name].push_back(std::move(row));
    }
    const auto reused = m.taa_frames - accumulated;
    report["taa_reuse"][name] = reused;
    if (reused != report.at(name).size()) {
      throw std::runtime_error("TAA history lost during continuous sequence");
    }
  }
  void atmosphere(std::string_view mode) {
    Reach stream(true, true, false, 0, false, false, true);
    stream.scene.playing = true;
    if (mode == "atmosphere-pair") {
      light.auto_exposure = false;
    }
    report = setup(stream);
    for (unsigned tick = 0; tick < 150; ++tick) {
      draw(stream, falls, tick, mode == "atmosphere" ? travel(0) : vista, nullptr, true, false);
    }
    if (mode == "atmosphere-pair") {
      pairs(stream);
    } else if (mode == "atmosphere") {
      sequence(stream, "trajectory", true);
    } else {
      const auto configured = light;
      light.auto_exposure = false;
      sequence(stream, "trajectory");
      light.bloom = false;
      sequence(stream, "control");
      light = configured;
      sequence(stream, "live");
      // Meter the dark underside of the capstone, then sky, then stone.
      // No jitter or simulation step may perturb the histogram within a hold.
      constexpr render::Camera dark{{6.93F, 0, 1.38F}, {6.67F, .17F, 2.85F}, 41};
      constexpr render::Camera bright{{4.42F, 1.1F, .82F}, {1.22F, -1.3F, 3.47F}, 41};
      render::Readback image;
      for (auto camera : {dark, bright, dark}) {
        for (unsigned i = 0; i < 60; ++i) {
          draw(stream, falls, 214, camera, &image, false, false);
          Json row{{"motion_tick", 214}, {"camera_pose", pose(camera, image.far_clip)}};
          add_optics(row, image);
          report["adaptation"].push_back(std::move(row));
        }
      }
    }
  }
  void activity(const Reach& stream, unsigned tick, const render::Readback* previous = nullptr) {
    render::Readback image;
    draw(stream, falls, tick, hero, &image, true);
    add_optics(report, image);
    report["active_bands"] = std::ranges::count(image.ids, 9U);
    report["active_spray"] = std::ranges::count(image.ids, 10U);
    report["active_foam"] =
        std::ranges::count_if(image.whitewater, [](auto c) { return c[0] > .25F; });
    if (previous) {
      std::size_t changed = 0;
      for (std::size_t i = 0; i < image.ids.size(); ++i) {
        if ((image.ids[i] == 10U) != (previous->ids.at(i) == 10U) &&
            image.rgba[i] != previous->rgba.at(i)) {
          ++changed;
        }
      }
      report["changed_spray_pixels"] = changed;
    }
  }
  void benchmark(std::size_t (*heap)(), bool sync) {
    Reach stream(true, true);
    if (sync) {
      for (unsigned t = 0; t < 119; ++t) {
        draw(stream, falls, t, hero, nullptr, true);
      }
      render::Readback previous;
      draw(stream, falls, 119, hero, &previous, true);
      activity(stream, 120, &previous);
      return;
    }
    std::vector<std::array<double, 8>> rows(1800);
    std::vector<double> ao(rows.size()), compose(rows.size()), display(rows.size()),
        bounce(rows.size()), contacts(rows.size()), fog(rows.size()), cull(rows.size()),
        resolve(rows.size());
    for (unsigned t = 0; t < 300; ++t) {
      draw(stream, falls, t, hero, nullptr, true);
    }
    check(renderer.collect());
    check(renderer.collect());
    std::size_t done = 0;
    std::uint64_t headroom = ~std::uint64_t{};
    auto collect = [&] {
      bounce.at(done) = m.gi_ms;
      contacts.at(done) = m.contact_ms;
      fog.at(done) = m.fog_ms;
      cull.at(done) = m.pass_ms[0] - m.field_upload_ms;
      resolve.at(done) = m.resolve_ms;
      ao.at(done) = m.pass_ms[5];
      compose.at(done) = m.pass_ms[6] - m.resolve_display_ms;
      display.at(done) = m.resolve_display_ms;
      auto& row = rows.at(done++);
      row[1] = m.gpu_ms;
      row[2] = m.field_upload_ms + m.snapshot_ms + m.surface_ms + m.pass_ms[2];
      row[3] = m.pass_ms[5] + m.pass_ms[6];
      row[4] = m.prepare_ms;
      row[5] = m.field_upload_ms;
      row[6] = m.opaque_ms;
      row[7] = m.pass_ms[1];
      headroom = std::min(headroom, m.vram_budget_bytes - m.vram_used_bytes);
    };
    auto before = heap();
    auto start = Clock::now();
    for (unsigned i = 0; i < 1800; ++i) {
      auto begin = Clock::now();
      draw(stream, falls, i + 300, hero, nullptr, true);
      rows[i][0] = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
      if (i >= 2) {
        collect();
      }
    }
    for (unsigned i = 0; i < 2; ++i) {
      check(renderer.collect());
      collect();
    }
    auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    auto allocations = heap() - before;
    report["setup_calls"] = before;
    report["heap"] = allocations;
    report["fps"] = 1800 / elapsed;
    report["headroom"] = headroom;
    report["timings_ms"] = rows;
    report["gi_ms"] = bounce;
    report["contact_ms"] = contacts;
    report["fog_ms"] = fog;
    report["cull_ms"] = cull;
    report["resolve_ms"] = resolve;
    report["post_breakdown_ms"] = {{"gtao", ao}, {"compose", compose}, {"taa_display", display}};
    activity(stream, 2100);
    if (allocations || done != 1800) {
      throw std::runtime_error("Invalid measured frame loop");
    }
  }
  void gravel() {
    // Expose the 4K river bed at low water. The three closed scans cross
    // the same horizontal receiver at -270 mm, with no proxy in the draw.
    Reach bed(false, false, false, 0, false, true);
    bed.scans = {{4, 0, {-.13F, .04F, -.255F}, .36F, .31F},
                 {4, 0, {.01F, -.06F, -.259F}, .26F, -.83F},
                 {4, 0, {.12F, .03F, -.25F}, .42F, .04F}};
    constexpr render::Camera close{{.36F, -.48F, .12F}, {0, 0, -.26F}, 32};
    light.sun_elevation_deg = 58;
    still(bed, {}, 0, "gravel", close);
    light.contacts = false;
    still(bed, {}, 0, "gravel-off", close);
    light.contacts = true;
  }
  void proof(bool quick, bool pair) {
    const render::Rapids all{true, true, 1, 1.65F};
    Reach stream(true, true);
    for (unsigned t = 0; t <= 150; ++t) {
      if (t == 149) {
        still(stream, all, t, "prior", hero, true);
      } else if (t == 150) {
        still(stream, all, t, "main", hero, true);
        if (pair) {
          // Reuse the solver at exactly the same tick. Independent SPH
          // launches need not agree at every wet, moving silhouette.
          light.gi = false;
          still(stream, all, t, "no-gi", hero, true);
          light.gi = true;
          light.contacts = false;
          still(stream, all, t, "no-contacts", hero, true);
          light.contacts = true;
          // Contact hits belong to the surface behind translucent spray.
          // Record its exact post-water depth and material at this tick.
          light.spray_layer = false;
          still(stream, all, t, "receiver", hero);
          light.spray_layer = true;
        }
      } else {
        draw(stream, all, t, hero);
      }
    }
    if (quick) {
      return;
    }
    for (auto name : {"clear", "no-foam", "no-falls", "off", "blocked", "unblocked", "moved"}) {
      std::string_view label = name;
      bool occlusion = label == "blocked" || label == "unblocked";
      edit_start = Clock::now();
      Reach scene(true, true, label == "blocked", label == "moved" ? .83F : 0.F);
      auto r = all;
      if (label == "clear" || label == "off") {
        r.sediment = 0;
      }
      if (label == "no-foam" || label == "off") {
        r.foam = false;
      }
      if (label == "no-falls" || label == "off") {
        r.falls = false;
      }
      auto camera = occlusion ? lip : hero;
      for (unsigned t = 0; t < 150; ++t) {
        draw(scene, r, t, camera);
      }
      still(scene, r, 150, name, camera);
    }
    for (bool stones : {false, true}) {
      Reach channel(false, stones);
      render::Rapids r{true, false, 0, 1.65F};
      for (unsigned t = 0; t < 150; ++t) {
        draw(channel, r, t, rocks);
      }
      still(channel, r, 150, stones ? "rocks" : "open", rocks);
    }
    Reach slab(false, false, false, 0, true);
    const render::Camera gauge{{0, 0, 5}, {.001F, 0, 0}, 47};
    still(slab, {true, false, 1, 0, false, true}, 0, "silt", gauge);
    still(slab, {true, false, 0, 0, false, true}, 0, "clean", gauge);
    Reach ledge(true, false);
    for (unsigned t = 0; t < 150; ++t) {
      draw(ledge, all, t, lip);
    }
    still(ledge, all, 150, "ledge", lip, true);
    Reach channel(false, false);
    render::Rapids tracer{true, false, 0, 1, true};
    for (unsigned t = 0; t <= 42; ++t) {
      if (t == 0 || t == 30 || t == 42) {
        still(channel, tracer, t, "tracer-" + std::to_string(t));
      } else {
        draw(channel, tracer, t, hero);
      }
    }
  }
};
} // namespace
int rapids(std::span<char*> args, std::size_t (*heap)()) try {
  if (args.size() < 4 || std::string_view(args[1]) != "--headless") {
    return 2;
  }
  const std::string_view mode = args[2];
  const bool atmosphere =
      mode == "atmosphere" || mode == "atmosphere-pair" || mode == "atmosphere-test";
  render::Effects light;
  light.auto_exposure = mode != "dive";
  light.sun_elevation_deg = atmosphere ? 55.F : 51.F;
  light.horizon = atmosphere || mode == "benchmark" || mode == "benchmark-sync";
  for (std::string_view key : args.subspan(4)) {
    if (key == "--no-gi" && mode != "gi-pair") {
      light.gi = false;
    } else if (key == "--no-fog") {
      light.fog = false;
    } else if (key == "--no-clouds") {
      light.clouds = false;
    } else if (key == "--no-bloom") {
      light.bloom = false;
    } else if (key == "--no-auto-exposure") {
      light.auto_exposure = false;
    } else {
      return 2;
    }
  }
  const bool validate = mode == "gravel" || mode == "pilot" || mode == "gi-pair" ||
                        mode == "proof" || mode == "views" || mode == "demo-sync" ||
                        mode == "atmosphere-pair" || mode == "atmosphere-test" ||
                        mode == "benchmark-sync" || mode == "dive";
  const bool demo = mode == "preview" || mode == "demo" || mode == "demo-sync";
  const bool film = mode == "movie" || mode == "--no-taa" || demo || mode == "daylight";
  if (!validate && !film && !atmosphere && !(mode == "benchmark" && heap)) {
    return 2;
  }
  Trial run(args[3], validate,
            film && mode != "preview" && mode != "daylight" ? 720U
            : (mode == "views" || mode == "gi-pair")        ? 540U
                                                            : 1080U);
  run.light = light;
  run.report = run.switches();
  if (atmosphere) {
    run.atmosphere(mode);
  } else if (mode == "benchmark" || mode == "benchmark-sync") {
    run.benchmark(heap, validate);
  } else if (film) {
    run.movie(mode != "--no-taa", demo, mode == "daylight");
  } else if (mode == "gravel") {
    run.gravel();
  } else if (mode == "dive") {
    run.dive();
  } else {
    run.proof(mode == "views" || mode == "pilot" || mode == "gi-pair", mode == "gi-pair");
  }
  check(run.renderer.shutdown());
  const auto& m = run.m;
  run.report.update(Json{{"mode", mode},
                         {"binary", binary_hash()},
                         {"device", m.device},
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
  write_report(run.root, run.report);
  if ((validate && !m.validate_sync) || m.validation_errors || m.validation_warnings ||
      m.sync_errors) {
    std::cerr << m.validation_message << '\n';
    return 3;
  }
  std::cout << mode << " frames " << m.completed_frames << '\n';
  return 0;
} catch (const Failure& failure) {
  std::cerr << failure.status.code << " " << failure.what() << '\n';
  return failure.status.exit_code;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 3;
}
} // namespace wind::capture
