#include "decks.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>
#include <wind/world/world.hpp>

namespace wind::sim {
namespace {
constexpr Status idle{Error::initialization, "No ball preview"};
constexpr auto count = detail::Decks::count;
static_assert(placement::max_bodies == Simulation::body_capacity);
static_assert(BallRun::radius_m == placement::ball_radius_m);
static_assert(Simulation::ticks_per_second == nature::ticks_per_second);

} // namespace

BallRun::BallRun() noexcept = default;
BallRun::~BallRun() = default;
BallRun::BallRun(BallRun&&) noexcept = default;
BallRun& BallRun::operator=(BallRun&&) noexcept = default;

Status BallRun::start(const world::Snapshot& snapshot, world::Vec3 center, Launch launch,
                      float timber_kg_m3) noexcept try {
  const bool bridge = std::ranges::any_of(
      snapshot.placements, [](const auto& item) { return item.prefab == "timber-bridge"; });
  auto candidate =
      Simulation::create(bridge ? Simulation::Contacts::deck : Simulation::Contacts::fine);
  if (!candidate) {
    return candidate.status;
  }
  std::array<BodyHandle, Simulation::terrain_capacity> ground;
  auto decks = (bridge || !snapshot.lakes.empty()) ? std::make_unique<detail::Decks>() : nullptr;
  if (bridge && launch.mass_kg == 0) {
    launch.mass_kg = mass_kg;
  }
  if (auto result =
          detail::build_scene(*candidate.value, snapshot, timber_kg_m3, ground, decks.get());
      !result) {
    return result;
  }
  auto sphere = candidate.value->add_sphere(center, radius_m, launch);
  if (!sphere) {
    return sphere.status;
  }
  sim_ = std::move(candidate.value);
  ground_ = std::move(ground);
  sphere_ = std::move(sphere.value);
  decks_ = std::move(decks);
  return {};
} catch (...) {
  return {Error::initialization, "Failed to allocate preview"};
}

const nature::LakeWaveField* BallRun::waves() const noexcept {
  return decks_ ? decks_->waves.get() : nullptr;
}

std::span<const PlankPose> BallRun::planks() const noexcept {
  return decks_ ? std::span(decks_->poses).first(decks_->size * count)
                : std::span<const PlankPose>{};
}

Status BallRun::advance(std::uint32_t ticks) noexcept {
  if (!sim_) {
    return idle;
  }
  for (std::uint32_t i = 0; i < ticks; ++i) {
    const auto status = decks_ ? decks_->step(*sim_, sphere_) : sim_->step();
    if (!status) {
      return status;
    }
  }
  return {};
}

Result<ContactImpulse> BallRun::advance_tracked() noexcept {
  if (!sim_) {
    return {{}, idle};
  }
  ContactImpulse load;
  const auto status =
      decks_ ? decks_->step(*sim_, sphere_, &load) : sim_->step(sphere_, {}, {}, &load);
  return {load, status};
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
