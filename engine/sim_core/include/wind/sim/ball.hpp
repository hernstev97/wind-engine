#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <wind/sim/simulation.hpp>

namespace wind::world {
struct Snapshot;
}

namespace wind::sim {

// One isolated 60 Hz preview. The input snapshot and all of its chunk data
// may be retired immediately after start. Poses are immutable value copies.
struct BallPose {
  BodyState body;
  Rotation rotation;
  bool contact{};
  bool operator==(const BallPose&) const = default;
};

struct ContactReport {
  std::uint32_t count{};
  std::uint64_t peak_tick{};
  float peak_mm{};
};

struct PlankPose {
  BodyState body;
  Rotation rotation;
  double deflection_m{}, impulse_ns{}, fracture_impulse_ns{}, stress_pa{};
  std::uint64_t fracture_tick{};
  bool operator==(const PlankPose&) const = default;
};

// Offline oracle, independent of Jolt's contact points and collision mesh.
// Always compare sampled poses against the authored surface.
[[nodiscard]] Result<ContactReport> diagnose_contacts(const world::Snapshot& source,
                                                      std::span<const BallPose> poses) noexcept;

namespace detail {
struct Decks;
}

class BallRun final {
public:
  static constexpr float radius_m = 0.5F;
  static constexpr float mass_kg = 32.0F;
  BallRun() noexcept;
  ~BallRun();
  BallRun(BallRun&&) noexcept;
  BallRun& operator=(BallRun&&) noexcept;
  [[nodiscard]] Status start(const world::Snapshot& snapshot, world::Vec3 center,
                             Launch launch = {}, float timber_kg_m3 = Box{}.density_kg_m3) noexcept;
  [[nodiscard]] Status advance(std::uint32_t ticks) noexcept;
  // One tick, including the impulse-weighted terrain manifold point. Planks,
  // hulls and free flight contribute no ground load.
  [[nodiscard]] Result<ContactImpulse> advance_tracked() noexcept;
  [[nodiscard]] Result<BallPose> sample() const noexcept;
  // Six slots in stable order for each placed bridge, including released bodies.
  [[nodiscard]] const nature::LakeWaveField* waves() const noexcept;
  [[nodiscard]] std::span<const PlankPose> planks() const noexcept;

private:
  std::unique_ptr<detail::Decks> decks_;
  std::unique_ptr<Simulation> sim_;
  std::array<BodyHandle, Simulation::terrain_capacity> ground_;
  BodyHandle sphere_;
};

} // namespace wind::sim
