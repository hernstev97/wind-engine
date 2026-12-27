#include "playback.hpp"

#include <algorithm>
#include <string>

namespace wind::capture {
namespace {
world::Status problem(sim::Status error) {
  return {3, "PHYSICS_FAILURE", std::string(error.message), {}, {}};
}
} // namespace

world::Status Playback::load(const world::Snapshot& snapshot, std::uint64_t elapsed) {
  const auto item = std::ranges::find(snapshot.placements, "jolt-ball", &world::Placement::prefab);
  if (item == snapshot.placements.end()) {
    return {};
  }
  id = render::object_id(*item) | render::moving_bit;
  pose.body.position = item->position;
  if (!snapshot.playing && elapsed == 0) {
    return {};
  }
  if (elapsed > 36'000) {
    return {4, "SIMULATION_BUDGET", "Preview seek exceeds ten minutes", {}, item->id};
  }
  if (auto result = run_.start(snapshot, item->position); !result) {
    return problem(result);
  }
  return advance(static_cast<std::uint32_t>(elapsed));
}

world::Status Playback::advance(std::uint32_t ticks) {
  if (!has_ball()) {
    return {};
  }
  if (pose.body.tick < 300 && pose.body.tick + ticks > 300) {
    const auto until = 300U - static_cast<std::uint32_t>(pose.body.tick);
    if (auto status = advance(until); !status) {
      return status;
    }
    ticks -= until;
  }
  if (auto result = run_.advance(ticks); !result) {
    return problem(result);
  }
  const auto sampled = run_.sample();
  if (!sampled) {
    return problem(sampled.status);
  }
  pose = sampled.value;
  if (pose.body.tick == 300) {
    at_300 = pose;
  }
  return {};
}

render::SphereTransform Playback::transform() const {
  if (!has_ball()) {
    return {};
  }
  const auto q = pose.rotation;
  return {pose.body.position, sim::BallRun::radius_m, {q.x, q.y, q.z, q.w}};
}
} // namespace wind::capture
