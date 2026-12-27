#include <utility>
#include <wind/sim/ball.hpp>
#include <wind/world/world.hpp>

namespace wind::sim {
namespace {
constexpr Status idle{Error::initialization, "No ball preview"};
}

Status BallRun::start(const world::Snapshot& snapshot, world::Vec3 center) noexcept {
  auto candidate = Simulation::create(Simulation::Contacts::fine);
  if (!candidate) {
    return candidate.status;
  }
  std::array<BodyHandle, Simulation::terrain_capacity> ground;
  for (std::size_t i = 0; i < ground.size(); ++i) {
    if (!snapshot.chunks[i]) {
      return {Error::invalid_mesh, "Missing terrain chunk"};
    }
    auto collider = candidate.value->add_terrain(*snapshot.chunks[i]);
    if (!collider) {
      return collider.status;
    }
    ground[i] = std::move(collider.value);
  }
  auto sphere = candidate.value->add_sphere(center, radius_m);
  if (!sphere) {
    return sphere.status;
  }
  sim_ = std::move(candidate.value);
  ground_ = std::move(ground);
  sphere_ = std::move(sphere.value);
  return {};
}

Status BallRun::advance(std::uint32_t ticks) noexcept {
  if (!sim_) {
    return idle;
  }
  for (std::uint32_t i = 0; i < ticks; ++i) {
    if (const auto status = sim_->step(); !status) {
      return status;
    }
  }
  return {};
}

Result<BallPose> BallRun::sample() const noexcept {
  if (!sim_) {
    return {{}, idle};
  }
  const auto body = sim_->sample(sphere_);
  if (!body) {
    return {{}, body.status};
  }
  const auto spin = sim_->rotation(sphere_);
  if (!spin) {
    return {{}, spin.status};
  }
  bool contact = false;
  for (const auto& chunk : ground_) {
    const auto touching = sim_->in_contact(chunk, sphere_);
    if (!touching) {
      return {{}, touching.status};
    }
    contact |= touching.value;
  }
  return {{body.value, spin.value, contact}};
}
} // namespace wind::sim
