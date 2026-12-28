#include "playback.hpp"

#include <algorithm>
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
  if ((effects.grass || item != snapshot.placements.end()) && elapsed > 36'000) {
    return {4, "SIMULATION_BUDGET", "Preview seek exceeds ten minutes", {}, {}};
  }
  if (effects.grass) {
    grass = std::make_unique<placement::GrassField>();
    if (auto result = grass->build(snapshot, layout->paths, effects.wind); !result) {
      return problem(result);
    }
    track_ = effects.tracks;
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

world::Status Playback::advance(std::uint32_t ticks) {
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
  if (pose.body.tick == 300) {
    at_300 = pose;
  }
  return {};
}

render::RigidTransform Playback::transform() const {
  if (!has_ball()) {
    return {};
  }
  const auto q = pose.rotation;
  return {pose.body.position, sim::BallRun::radius_m, {q.x, q.y, q.z, q.w}};
}
} // namespace wind::capture
