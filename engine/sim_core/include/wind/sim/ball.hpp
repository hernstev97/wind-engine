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

// Offline oracle, independent of Jolt's contact points and collision mesh.
// Always compare sampled poses against the authored surface.
[[nodiscard]] Result<ContactReport> diagnose_contacts(const world::Snapshot& source,
                                                      std::span<const BallPose> poses) noexcept;

class BallRun final {
public:
  static constexpr float radius_m = 0.5F;
  [[nodiscard]] Status start(const world::Snapshot& snapshot, world::Vec3 center) noexcept;
  [[nodiscard]] Status advance(std::uint32_t ticks) noexcept;
  [[nodiscard]] Result<BallPose> sample() const noexcept;

private:
  std::unique_ptr<Simulation> sim_;
  std::array<BodyHandle, Simulation::terrain_capacity> ground_;
  BodyHandle sphere_;
};

} // namespace wind::sim
