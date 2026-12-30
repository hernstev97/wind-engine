#include "playback.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace wind::capture {
namespace {
world::Status problem(sim::Status error) {
  return {3, "PHYSICS_FAILURE", std::string(error.message), {}, {}};
}
world::Status problem(nature::Status error) {
  return {3, "MEADOW_FAILURE", std::string(error.message), {}, {}};
}
} // namespace

world::Status Playback::load(const world::Snapshot& snapshot, std::uint64_t elapsed,
                             const render::TerrainEffects& effects, PreviewMaterials materials) {
  auto next = std::make_shared<placement::Layout>();
  if (auto result = next->build(snapshot); !result) {
    return result;
  }
  layout = std::move(next);
  const auto item = std::ranges::find(snapshot.placements, "jolt-ball", &world::Placement::prefab);
  if ((materials.robot || effects.grass || item != snapshot.placements.end()) && elapsed > 36'000) {
    return {4, "SIMULATION_BUDGET", "Preview seek exceeds ten minutes", {}, {}};
  }
  if (effects.grass) {
    grass = std::make_unique<placement::GrassField>();
    const auto& surface = materials.grass_surface ? *materials.grass_surface : snapshot;
    const auto result = materials.grass_ring
                            ? grass->build_ring(surface, layout->paths, effects.wind,
                                                *materials.grass_ring, materials.grass_ring_eye,
                                                effects.wind_shelter, materials.wind_obstacles)
                            : grass->build(surface, layout->paths, effects.wind,
                                           effects.wind_shelter, materials.wind_obstacles);
    if (!result) {
      return problem(result);
    }
    track_ = effects.tracks;
  }
  if (materials.robot) {
    robot_ = std::move(materials.robot);
    route_ = std::move(materials.route);
    id = render::robot_id;
    const auto spawn = item == snapshot.placements.end() ? world::Vec3{0, 0, 24} : item->position;
    if (auto status = character_.start(snapshot, spawn, robot_->rig, materials.movement, 0,
                                       materials.timber_kg_m3);
        !status) {
      return problem(status);
    }
    spawn_ = character_.pose().body.position;
    if (snapshot.playing) {
      inputs_.reserve(36000);
    }
    return walk(static_cast<std::uint32_t>(elapsed));
  }
  if (item == snapshot.placements.end()) {
    return grass ? advance(static_cast<std::uint32_t>(elapsed)) : world::Status{};
  }
  id = render::object_id(*item) | render::moving_bit;
  pose.body.position = placement::ball_center(snapshot, *item);
  if (!snapshot.playing && elapsed == 0) {
    return {};
  }
  if (auto result = run_.start(snapshot, pose.body.position, {materials.ball_mass_kg},
                               materials.timber_kg_m3);
      !result) {
    return problem(result);
  }
  return advance(static_cast<std::uint32_t>(elapsed));
}

world::Status Playback::update_grass_camera(world::Vec3 eye_m) {
  if (!grass) {
    return {};
  }
  if (auto status = grass->update_camera(eye_m); !status) {
    return problem(status);
  }
  return {};
}

world::Status Playback::walk(std::uint32_t ticks) {
  for (std::uint32_t i = 0; i < ticks; ++i) {
    const auto tick = character_.pose().body.tick;
    const auto input = route_ && tick < route_->size() ? (*route_)[tick] : drive;
    if (auto status = character_.step(input); !status) {
      return problem(status);
    }
    if (inputs_.size() < inputs_.capacity()) {
      inputs_.push_back(input);
    }
    drive.jump = false;
    ground = {};
    std::array<nature::Track, 2> contacts{};
    std::size_t count = 0;
    for (const auto& foot : character_.pose().feet) {
      if (!foot.terrain || foot.load.impulse_ns <= 0) {
        continue;
      }
      const auto p = foot.load.point_m;
      ground.point_m = p;
      ground.impulse_ns += foot.load.impulse_ns;
      // The boot pushes through a 30 cm canopy. Its pressure kernel
      // includes neighbouring tillers on the 25 cm grid. Never join feet.
      const float angle = character_.pose().yaw_rad;
      constexpr double radius_m = .235;
      contacts[count++] = {{p.x - .035 * std::sin(angle), p.y + .035 * std::cos(angle)},
                           {p.x, p.y},
                           radius_m,
                           0,
                           foot.load.impulse_ns};
    }
    if (grass) {
      if (auto status = grass->step(std::span(contacts).first(track_ ? count : 0)); !status) {
        return problem(status);
      }
    }
  }
  if (grass && ticks > 0) {
    if (auto status = grass->pack(); !status) {
      return problem(status);
    }
  }
  const auto& actor = character_.pose();
  pose = {actor.body, actor.joints[sim::RobotRig::root].rotation, actor.grounded};
  for (std::size_t i = 0; i < joints_.size(); ++i) {
    const auto& joint = actor.joints[i];
    const auto q = joint.rotation;
    joints_[i] = {joint.position_m, 0, {q.x, q.y, q.z, q.w}};
  }
  sync_deck();
  return {};
}

world::Status Playback::advance(std::uint32_t ticks) {
  if (robot_) {
    return walk(ticks);
  }
  if (has_ball() && pose.body.tick < 300 && pose.body.tick + ticks > 300) {
    const auto until = 300U - static_cast<std::uint32_t>(pose.body.tick);
    if (auto status = advance(until); !status) {
      return status;
    }
    ticks -= until;
  }
  if (grass) {
    for (std::uint32_t i = 0; i < ticks; ++i) {
      if (has_ball()) {
        const auto result = run_.advance_tracked();
        if (!result) {
          return problem(result.status);
        }
        ground = result.value;
      }
      const auto p = ground.point_m;
      if (auto status = grass->step({p.x, p.y}, track_ ? ground.impulse_ns : 0); !status) {
        return problem(status);
      }
    }
    if (auto status = grass->pack(); !status) {
      return problem(status);
    }
  } else if (has_ball()) {
    if (auto result = run_.advance(ticks); !result) {
      return problem(result);
    }
  }
  if (!has_ball()) {
    return {};
  }
  const auto sampled = run_.sample();
  if (!sampled) {
    return problem(sampled.status);
  }
  pose = sampled.value;
  sync_deck();
  if (pose.body.tick == 300) {
    at_300 = pose;
  }
  return {};
}

void Playback::sync_deck() {
  bend_mm = 0;
  fractures = 0;
  std::size_t slot = 0;
  for (const auto& beam : planks()) {
    const auto q = beam.rotation;
    const bool freed = beam.fracture_tick != 0;
    fractures += freed ? 1U : 0U;
    bend_mm = std::max(bend_mm, beam.deflection_m * 1000);
    transforms_[slot++] = {beam.body.position,
                           freed ? -1.0F : static_cast<float>(beam.deflection_m),
                           {q.x, q.y, q.z, q.w}};
  }
}

render::RigidTransform Playback::transform() const {
  if (robot_) {
    return {pose.body.position, 1.16F};
  }
  if (!has_ball()) {
    return {};
  }
  const auto q = pose.rotation;
  return {pose.body.position, sim::BallRun::radius_m, {q.x, q.y, q.z, q.w}};
}
} // namespace wind::capture
