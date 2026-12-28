#include "basin.hpp"
#include "failure.hpp"
#include "output.hpp"
#include "robot_asset.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/sim/simulation.hpp>

namespace wind::capture {
namespace {
using world::Vec3;
using Clock = std::chrono::steady_clock;
constexpr render::Camera hero{{0, -4.6F, 1.08F}, {0, 0, .14F}, 35};

void check(world::Status s) {
  if (!s) {
    throw Failure{std::move(s)};
  }
}
template <class T> void check(const T& status) {
  if (!status) {
    throw std::runtime_error(std::string(status.message));
  }
}
template <class T> T take(sim::Result<T> result) {
  check(result.status);
  return std::move(result.value);
}

// A forked silhouette with known straight edges for the reflection oracle.
std::shared_ptr<render::LiveAsset> tree() {
  auto asset = std::make_shared<render::LiveAsset>();
  asset->low = {-2, -.3F, -1};
  asset->high = {2, .3F, 4};
  asset->width = asset->height = 1;
  asset->rgba = {255, 255, 255, 255};
  asset->color = {.14F, .061F, .024F};
  asset->roughness = .83F;
  const auto branch = [&](Vec3 start, Vec3 finish, float radius, float tip) {
    const auto angle = std::atan2(finish.x - start.x, finish.z - start.z);
    const auto vertex = [&](Vec3 p, float r, int side) {
      const auto a = std::numbers::pi_v<float> * static_cast<float>(side) / 8;
      Vec3 n{std::cos(a) * std::cos(angle), std::sin(a), -std::cos(a) * std::sin(angle)};
      return render::ModelVertex{{p.x + r * n.x, p.y + r * n.y, p.z + r * n.z}, n, {}};
    };
    for (int i = 0; i < 16; ++i) {
      const auto a = vertex(start, radius, i), b = vertex(start, radius, i + 1);
      const auto c = vertex(finish, tip, i + 1), d = vertex(finish, tip, i);
      asset->vertices.insert(asset->vertices.end(), {a, b, c, a, c, d});
    }
  };
  branch({0, 0, -.4F}, {0, 0, 1.45F}, .168F, .123F);
  branch({0, 0, 1.4F}, {.33F, 0, 3.8F}, .124F, .045F);
  branch({0, 0, .69F}, {-.83F, 0, 1.47F}, .078F, .042F);
  branch({-.83F, 0, 1.47F}, {-1.6F, 0, 1.73F}, .045F, .009F);
  branch({-.71F, 0, 1.36F}, {-.83F, 0, 2.1F}, .031F, .007F);
  branch({0, 0, 1.17F}, {1.25F, 0, 1.83F}, .06F, .015F);
  branch({.7F, 0, 1.53F}, {.92F, 0, 2.13F}, .036F, .008F);
  return asset;
}

world::Snapshot pond(bool robot) {
  world::Snapshot scene;
  scene.revision = 1;
  scene.world_hash = robot ? "ford" : "pond";
  scene.playing = true;
  scene.lakes = {{"pond", {}, 4, .28F}, {"upper", {0, 5, .31F}, 1, .2F}};
  scene.placements = {{"willow", "live-model", {0, 2.1F, 0}, {}},
                      {"west", "rock", {-1.85F, 1.55F, -.14F}, {}},
                      {"east", "rock", {1.95F, 2.4F, -.17F}, {}},
                      {"ball", "jolt-ball", {0, 0, 2}, {}}};
  if (!robot) {
    scene.placements.push_back(
        {"pier", "timber-bridge", {-2.15F, 5.9F, .35F}, {}, {2.15F, 5.9F, .35F}});
  }
  for (unsigned i = 0; i < 4; ++i) {
    auto tile = std::make_shared<world::TerrainChunkMesh>();
    tile->id = i;
    const float x0 = i % 2 ? 0.F : -8.F, y0 = i < 2 ? -8.F : 0.F;
    const float bed = robot ? -.063F : -.28F;
    for (int y = 0; y <= 80; ++y) {
      for (int x = 0; x <= 80; ++x) {
        const float u = x0 + .1F * static_cast<float>(x), v = y0 + .1F * static_cast<float>(y);
        float bank = std::max(std::abs(u) - 3.4F, v - 2.65F);
        const float z =
            bank > 0 ? bed + std::min(.62F, bank * .54F) + .07F * std::sin(3 * u + v) : bed;
        tile->positions.push_back({u, v, z});
        tile->normals.push_back({0, 0, 1});
        tile->shore.push_back({std::clamp(1 - z * 2, 0.F, 2.F)});
        if (!x || !y) {
          continue;
        }
        const auto k = static_cast<unsigned>(tile->positions.size() - 1);
        for (auto tri :
             std::array<world::Triangle, 2>{{{{k - 82, k - 81, k}, 1}, {{k - 82, k, k - 1}, 1}}}) {
          tile->triangles.push_back(tri);
          const bool upper = v > 4.5F && std::abs(u) < 2;
          if (!upper && (v > 4 || std::abs(u) > 4.4F)) {
            continue;
          }
          std::array<world::WaterVertex, 3> face{};
          for (unsigned j = 0; j < 3; ++j) {
            const auto p = tile->positions[tri.indices[j]];
            const float level = upper ? .31F : 0.F;
            face[j] = {{p.x, p.y, level}, std::max(0.F, level - p.z)};
          }
          tile->water.push_back(face);
        }
      }
    }
    scene.chunks[i] = tile;
  }
  return scene;
}

struct Channel {
  nature::LakeWaveField lake;
  std::unique_ptr<sim::Simulation> solver =
      take(sim::Simulation::create(sim::Simulation::Contacts::deck));
  sim::BodyHandle ball;
  std::array<sim::SupportContact, 1> supports{};
  std::array<render::RigidTransform, 6> deck{};
  render::RigidTransform sphere{{1.35F, .18F, 3}, .23F};
  int tick{};
  Channel() {
    nature::LakeGrid grid{160, 160, {-4, -4}, .05};
    grid.current_m_s = {1, 0};
    grid.air_drag_per_s = 0;
    check(lake.reset(grid, std::vector<double>(std::size_t{160} * 160, .28)));
    ball = take(solver->add_sphere(sphere.center, .23F, {41}));
    (void)take(solver->add_box({{0, 0, -.38F}, {5, 5, .1F}}));
    const Vec3 start{-2.3F, -.98F, 0};
    supports[0].body = take(solver->add_box({start, {.65F, .22F, .04F}, 0, true}));
    supports[0].point_m = start;
    supports[0].impulse_ns = .01;
    check(solver->release_box(supports[0]));
    for (std::size_t i = 0; i < deck.size(); ++i) {
      deck[i].center = {0, 5.9F + (static_cast<float>(i) - 2.5F) * .472F, .402F};
    }
    deck[0] = {start, -1};
  }
  void step() {
    ++tick;
    if (tick == 12 || tick == 30 || (tick > 125 && tick % 32 == 0)) {
      const double x = tick == 12 || (tick > 125 && tick % 64 == 0) ? -.4 : .4;
      check(lake.add_body_contact({{x, 0}, {}, .19, .042, 75, 4.2}).status);
    }
    if (tick > 60) {
      const std::array water{sim::WaterPlane{{}, 4, &lake}};
      check(solver->step(ball, supports, water));
      const auto q = take(solver->rotation(supports[0].body));
      deck[0] = {take(solver->sample(supports[0].body)).position, -1, {q.x, q.y, q.z, q.w}};
      sphere.center = take(solver->sample(ball)).position;
    }
    check(lake.step({}));
  }
};

Json drops(const nature::LakeWaveField& lake) {
  Json result = Json::array();
  for (const auto& d : lake.read().droplets) {
    if (d.remaining_s <= 0) {
      continue;
    }
    const auto p = d.position_m, v = d.velocity_m_s;
    result.push_back({p.x, p.y, p.z, v.x, v.y, v.z, 5 - d.remaining_s});
  }
  return result;
}

void save(const std::filesystem::path& out, render::Renderer& renderer, render::Frame frame,
          bool triple = false) {
  const auto start = Clock::now();
  std::array<Shot, 3> shots{};
  shots[0].camera = frame.camera;
  shots[1].camera = {{2, -2.5F, 2}, {0, 0, 0}, 48};
  shots[2].camera = {{0, -.2F, 5}, {0, 0, 0}, 58};
  frame.terrain.water_probe = true;
  frame.effects.taa = false;
  auto views = std::span(shots).first(triple ? 3U : 1U);
  for (auto& shot : views) {
    frame.camera = shot.camera;
    check(renderer.draw(frame, &shot.image));
  }
  Json report = {{"motion_tick", frame.motion_tick},
                 {"revision", frame.snapshot.revision},
                 {"world_hash", frame.snapshot.world_hash}};
  if (frame.waves) {
    report["drops"] = drops(*frame.waves);
    const auto g = frame.waves->read().grid;
    report["grid"] = {g.rows, g.columns, g.origin_m.x, g.origin_m.y, g.cell_m, g.level_m};
  }
  (void)write_capture(out, views, report, start);
  if (frame.waves) {
    std::ofstream field(out / "height.f64", std::ios::binary);
    field.exceptions(std::ios::badbit | std::ios::failbit);
    const auto h = frame.waves->read().height_m;
    field.write(reinterpret_cast<const char*>(h.data()),
                static_cast<std::streamsize>(h.size_bytes()));
  }
}
void boots(const std::filesystem::path& out, render::Renderer& renderer, bool proof) {
  auto scene = pond(true);
  auto model = load_robot("assets/characters/default-robot", "docs/agents/default-robot-spec.json");
  check(model.status);
  sim::RobotRun actor;
  check(actor.start(scene, {-2.15F, 0, 0}, model.rig, {}, std::numbers::pi_v<float> * .5F));
  std::array<render::RigidTransform, sim::RobotRig::count> joints{};
  render::Frame frame{scene, {{0, -4.6F, 1.08F}, {0, 0, .49F}, 35}};
  frame.model = tree();
  frame.terrain.wind = false;
  frame.robot = {model.asset, joints};
  frame.effects.taa = !proof;
  frame.effects.sun_elevation_deg = 31;
  std::ofstream film;
  if (!proof) {
    film.open(out / "boots.rgba", std::ios::binary);
    film.exceptions(std::ios::badbit | std::ios::failbit);
  }
  render::Readback image;
  for (int t = 1; t <= 144; ++t) {
    check(actor.step({0, t <= 113 ? 1.F : 0.F, 0, true, false}));
    frame.waves = actor.waves();
    frame.motion_tick = actor.pose().body.tick;
    frame.ball = {actor.pose().body.position, 1.16F};
    for (std::size_t i = 0; i < joints.size(); ++i) {
      const auto& joint = actor.pose().joints[i];
      const auto q = joint.rotation;
      joints[i] = {joint.position_m, 0, {q.x, q.y, q.z, q.w}};
    }
    if (proof) {
      if (t == 55 || t == 65 || t == 75) {
        save(out / ("boots-" + std::to_string(t)), renderer, frame);
        if (t == 65) {
          frame.waves = nullptr;
          save(out / "dry-boots", renderer, frame);
        }
      }
    } else {
      check(renderer.draw(frame, &image));
      const auto bytes = std::as_bytes(std::span(image.rgba));
      film.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    }
  }
}
} // namespace

int wading(std::span<char*> args) try {
  if (args.size() != 4 || std::string_view(args[1]) != "--headless") {
    return 2;
  }
  const std::string_view mode = args[2];
  const bool proof = mode == "proof", movie = mode == "movie", taa = mode == "taa" || movie;
  if (!proof && !taa && mode != "--no-taa") {
    return 2;
  }
  const std::filesystem::path out = args[3];
  if (!std::filesystem::create_directories(out)) {
    return 2;
  }
  platform::GpuLock lock;
  render::Renderer renderer;
  render::Metrics metrics;
  render::Options options;
  options.validation = proof;
  // Keep the tap oracle single-sampled. Both films use gameplay coverage
  // so a subpixel jitter cannot toggle a whole silhouette pixel at once.
  options.single_sample = proof;
  options.image_height = proof ? 540 : 720;
  check(renderer.start(lock, options, metrics));
  auto scene = pond(false);
  Channel channel;
  render::Frame frame{scene, hero};
  frame.model = tree();
  frame.terrain.wind = false;
  frame.effects.taa = taa;
  frame.planks = channel.deck;
  frame.effects.sun_elevation_deg = 31;
  std::ofstream video;
  render::Readback image;
  std::ofstream mask;
  std::vector<std::uint8_t> moving(std::size_t{1280} * 720);
  if (!proof) {
    video.open(out / "frames.rgba", std::ios::binary);
    mask.open(out / "mask.u8", std::ios::binary);
    mask.exceptions(std::ios::failbit | std::ios::badbit);
    video.exceptions(std::ios::failbit | std::ios::badbit);
  }
  Json report = {{"mode", mode}, {"binary", binary_hash()}};
  for (int t = 0; t < (proof ? 124 : 480); ++t) {
    if (t) {
      channel.step();
    }
    frame.motion_tick = channel.lake.read().tick;
    frame.waves = &channel.lake;
    frame.ball = channel.sphere;
    if (proof) {
      if (t == 0) {
        nature::LakeWaveField slow;
        check(slow.reset(channel.lake.read().grid, channel.lake.read().water_depth_m));
        check(slow.add_body_contact({{-.4, 0}, {}, .19, .042, 75, .1}).status);
        check(slow.step({}));
        frame.waves = &slow;
        frame.motion_tick = 1;
        save(out / "slow", renderer, frame);
      }
      if (t == 40) {
        save(out / "rings", renderer, frame, true);
        frame.spray = false;
        save(out / "wave-only", renderer, frame, true);
        frame.spray = true;
        frame.waves = nullptr;
        save(out / "flat", renderer, frame, true);
        frame.terrain.reflections = false;
        save(out / "sky", renderer, frame);
        frame.terrain.reflections = true;
      }
      if (t == 17 || t == 24 || t == 110 || t == 120) {
        save(out / ("flight-" + std::to_string(t)), renderer, frame);
        if (t == 24) {
          frame.spray = false;
          save(out / "no-spray", renderer, frame);
          frame.spray = true;
        }
      }
    } else {
      const float pan =
          static_cast<float>(std::clamp(t - 120, -120, 0) + std::max(0, t - 359)) / 160;
      frame.camera.target.x = pan;
      check(renderer.draw(frame, &image));
      const auto bytes = std::as_bytes(std::span(image.rgba));
      video.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
      if (t >= 120 && t < 360) {
        if (moving.size() != image.ids.size()) {
          throw std::runtime_error("Expected 720p");
        }
        for (std::size_t i = 0; i < moving.size(); ++i) {
          moving[i] = image.ids[i] == 2 ? (image.terrain[i].reactive ? 2 : 1) : 0;
        }
        mask.write(reinterpret_cast<const char*>(moving.data()),
                   static_cast<std::streamsize>(moving.size()));
      }
      report["trajectory"].push_back({t, pan, channel.deck[0].center.x, channel.sphere.center.z,
                                      std::ranges::count(image.ids, 8U)});
    }
  }
  report["samples"] = metrics.samples;
  report["sequence_taa_frames"] = metrics.taa_frames;
  report["sequence_resets"] = metrics.taa_resets;
  if (proof || movie) {
    boots(out, renderer, proof);
  }
  check(renderer.shutdown());
  report.update(Json{{"device", metrics.device},
                     {"taa_frames", metrics.taa_frames},
                     {"taa_resets", metrics.taa_resets},
                     {"validation", metrics.validate_sync},
                     {"errors", metrics.validation_errors},
                     {"warnings", metrics.validation_warnings},
                     {"sync", metrics.sync_errors},
                     {"peak_bytes", metrics.peak_bytes}});
  write_report(out, report);
  if (proof && !metrics.validate_sync) {
    return 3;
  }
  return 0;
} catch (const Failure& failure) {
  std::cerr << failure.status.code << " " << failure.what() << '\n';
  return failure.status.exit_code;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 3;
}
} // namespace wind::capture
