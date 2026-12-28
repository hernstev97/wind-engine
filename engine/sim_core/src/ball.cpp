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
constexpr auto count = placement::BridgeAssembly::plank_count;
static_assert(placement::max_bodies == Simulation::body_capacity);
static_assert(BallRun::radius_m == placement::ball_radius_m);
static_assert(Simulation::ticks_per_second == nature::ticks_per_second);

world::Vec3 narrow(nature::Vec3 v) {
  return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

Box box(const placement::ColliderBox& p, bool releasable = false) {
  return {narrow(p.center_m), narrow(p.half_extents_m),
          static_cast<float>(std::atan2(p.axis_x.y, p.axis_x.x)), releasable};
}
} // namespace

struct BallRun::Decks {
  std::array<placement::BridgeAssembly, placement::max_bridges> bridges;
  std::array<SupportContact, placement::max_bridges * count> contacts;
  std::array<PlankPose, placement::max_bridges * count> poses;
  std::vector<WaterPlane> water;
  std::size_t size{};

  Status build(Simulation& sim, const world::Placement& item, float timber_kg_m3) {
    if (size == bridges.size()) {
      return {Error::capacity, "Too many bridges"};
    }
    auto& deck = bridges[size];
    const auto spec = placement::timber_spec(item.position, item.end);
    if (auto result = deck.reset(item.position, item.end, spec); !result) {
      return {Error::invalid_mesh, result.message};
    }
    for (const auto& bank : deck.abutments()) {
      if (auto body = sim.add_box(box(bank)); !body) {
        return body.status;
      }
    }
    for (const auto& beam : deck.colliders()) {
      auto wood = box(beam.box, beam.plank == spec.sacrificial);
      wood.density_kg_m3 = timber_kg_m3;
      auto body = sim.add_box(wood);
      if (!body) {
        return body.status;
      }
      contacts[size * count + beam.plank].body = std::move(body.value);
    }
    ++size;
    return {};
  }

  Status read(const Simulation& sim) {
    for (std::size_t i = 0; i < size * count; ++i) {
      auto& pose = poses[i];
      const auto body = sim.sample(contacts[i].body);
      const auto rotation = sim.rotation(contacts[i].body);
      if (!body || !rotation) {
        return {Error::stale_handle, "Lost plank during preview"};
      }
      pose.body = body.value;
      pose.rotation = rotation.value;
    }
    return {};
  }

  Status step(Simulation& sim, const BodyHandle& sphere, ContactImpulse* terrain = nullptr) {
    if (auto status = sim.step(sphere, std::span(contacts).first(size * count), water, terrain);
        !status) {
      return status;
    }
    for (std::size_t i = 0; i < size; ++i) {
      auto& deck = bridges[i];
      std::array<placement::MovingLoad, count> loads{};
      std::size_t active = 0;
      for (const auto& beam : deck.colliders()) {
        const auto& hit = contacts[i * count + beam.plank];
        if (hit.impulse_ns <= 0) {
          continue;
        }
        // Jolt's real contact selects the body. Project onto its nominal
        // top and clamp float roundoff at shared edges toward this beam.
        const auto& b = beam.box;
        const auto u = b.axis_x;
        const auto dx = hit.point_m.x - b.center_m.x;
        const auto dy = hit.point_m.y - b.center_m.y;
        const auto x = std::clamp(dx * u.x + dy * u.y, -b.half_extents_m.x, b.half_extents_m.x);
        const auto y = std::clamp(dy * u.x - dx * u.y, -b.half_extents_m.y, b.half_extents_m.y);
        loads[active++] = {{b.center_m.x + x * u.x - y * u.y, b.center_m.y + x * u.y + y * u.x,
                            b.center_m.z + b.half_extents_m.z},
                           0,
                           hit.impulse_ns};
      }
      if (auto result = deck.step(std::span(loads).first(active)); !result) {
        return {Error::update, result.message};
      }
      for (std::size_t j = 0; j < count; ++j) {
        auto& pose = poses[i * count + j];
        const auto& plank = deck.planks()[j];
        pose.deflection_m = plank.beam.midspan_deflection_m;
        pose.impulse_ns = contacts[i * count + j].impulse_ns;
        if (!plank.broken) {
          pose.stress_pa = plank.beam.peak_stress_pa;
        }
      }
      for (const auto& event : deck.events()) {
        const auto index = i * count + event.plank;
        if (auto status = sim.release_box(contacts[index]); !status) {
          return status;
        }
        auto& pose = poses[index];
        pose.fracture_tick = event.tick;
        pose.fracture_impulse_ns = contacts[index].impulse_ns;
        pose.stress_pa = event.at_failure.peak_stress_pa;
      }
    }
    return read(sim);
  }
};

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
  std::unique_ptr<Decks> decks;
  if (bridge) {
    decks = std::make_unique<Decks>();
    for (const auto& lake : snapshot.lakes) {
      decks->water.push_back({lake.center, lake.radius});
    }
    if (launch.mass_kg == 0) {
      launch.mass_kg = mass_kg;
    }
  }
  for (const auto& item : snapshot.placements) {
    if (item.prefab == "timber-bridge") {
      if (auto status = decks->build(*candidate.value, item, timber_kg_m3); !status) {
        return status;
      }
    } else if (item.prefab == "rock") {
      const auto hull = placement::rock_points(item.position);
      if (auto result = candidate.value->add_hull(hull); !result) {
        return result.status;
      }
    }
  }
  if (decks) {
    if (auto status = decks->read(*candidate.value); !status) {
      return status;
    }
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
