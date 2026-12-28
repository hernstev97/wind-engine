#include "failure.hpp"
#include "output.hpp"

#include <array>
#include <iostream>

namespace wind::capture {
namespace {
using world::Vec3;
using Quad = std::array<Vec3, 4>;
constexpr std::array corners{0U, 1U, 2U, 0U, 2U, 3U};

// A red or green diffuse panel lies on the sunlit floor. The entire
// vertical receiver (ID 6) is on the other side of a removable partition.
world::Snapshot chamber(bool closed) {
  world::Snapshot scene;
  auto face = [&](unsigned id, Quad points, Vec3 n) {
    auto part = std::make_shared<world::TerrainChunkMesh>();
    part->id = id;
    part->positions.assign(points.begin(), points.end());
    part->normals.resize(4, n);
    part->shore.resize(4);
    auto material = id == 0 ? render::rock_id : render::terrain_id;
    part->triangles = {{{0, 1, 2}, material}, {{0, 2, 3}, material}};
    scene.chunks.at(id) = part;
  };
  face(0, {{{2, -2, 0}, {2, -2, 2}, {2, 2, 2}, {2, 2, 0}}}, {-1, 0, 0});
  face(1, {{{-7, -7, 0}, {7, -7, 0}, {7, 7, 0}, {-7, 7, 0}}}, {0, 0, 1});
  face(2, {{{-7, 6, 0}, {7, 6, 0}, {7, 6, 4}, {-7, 6, 4}}}, {0, -1, 0});
  float x = closed ? 0.F : -6.F;
  face(3, {{{x, -7, 0}, {x, 7, 0}, {x, 7, 3}, {x, -7, 3}}}, {1, 0, 0});
  scene.placements.push_back({"sender", "live-model", {}, {}});
  return scene;
}

std::shared_ptr<render::LiveAsset> panel(bool red) {
  auto asset = std::make_shared<render::LiveAsset>();
  asset->color = red ? Vec3{.9F, .01F, .01F} : Vec3{.01F, .9F, .01F};
  asset->roughness = 1;
  asset->low = {-4, -3, .03F};
  asset->high = {-.6F, 3, .03F};
  asset->width = asset->height = 1;
  asset->rgba = {255, 255, 255, 255};
  asset->texture_hash = "white";
  const Quad points{{asset->low, {-.6F, -3, .03F}, asset->high, {-4, 3, .03F}}};
  for (auto k : corners) {
    asset->vertices.push_back({points[k], {0, 0, 1}, {}});
  }
  return asset;
}
} // namespace

int gi_wall(std::span<char*> args) try {
  if (args.size() != 3 || std::string_view(args[1]) != "--headless" ||
      !std::filesystem::create_directories(args[2])) {
    return 2;
  }
  platform::GpuLock lock;
  render::Metrics metrics;
  render::Renderer renderer;
  render::Options options;
  options.validation = true;
  options.single_sample = true;
  auto check = [](world::Status status) {
    if (!status) {
      throw Failure{std::move(status)};
    }
  };
  check(renderer.start(lock, options, metrics));
  std::filesystem::path folder(args[2]);
  for (bool closed : {true, false}) {
    auto scene = chamber(closed);
    for (bool red : {true, false}) {
      auto start = std::chrono::steady_clock::now();
      scene.revision = 1U + unsigned(closed) * 2U + unsigned(red);
      scene.world_hash = std::string(closed ? "closed-" : "open-") + (red ? "red" : "green");
      std::array<Shot, 2> shots{};
      shots[0].camera = {{-.95F, -5, 6.8F}, {0, 0, .7F}, 53};
      // Look away from the floor panel. Only world-space transport can
      // retain its color in the second view.
      shots[1].camera = {{.25F, -.2F, 1.15F}, {2, 0, 1}, 48};
      const auto source = panel(red);
      for (auto& shot : shots) {
        render::Frame frame{scene, shot.camera};
        frame.model = source;
        frame.effects.taa = false;
        frame.effects.sun_elevation_deg = 55;
        check(renderer.draw(frame, &shot.image));
        shot.visible_draws = metrics.visible_draws;
        shot.gpu_ms = metrics.gpu_ms;
        shot.frame_ms = metrics.frame_ms;
      }
      (void)write_capture(folder / scene.world_hash, shots,
                          {{"sender", render::object_id(scene.placements.front())},
                           {"receiver", render::rock_id},
                           {"revision", scene.revision},
                           {"world_hash", scene.world_hash}},
                          start);
    }
  }
  check(renderer.shutdown());
  write_report(folder, {{"binary", binary_hash()},
                        {"validation", metrics.validate_sync},
                        {"errors", metrics.validation_errors},
                        {"warnings", metrics.validation_warnings},
                        {"sync", metrics.sync_errors}});
  return metrics.validate_sync && !metrics.validation_errors && !metrics.validation_warnings &&
                 !metrics.sync_errors
             ? 0
             : 3;
} catch (const Failure& failure) {
  std::cerr << failure.status.code << " " << failure.what() << '\n';
  return failure.status.exit_code;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 3;
}
} // namespace wind::capture
