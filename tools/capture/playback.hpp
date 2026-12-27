#pragma once

#include <cstdint>
#include <optional>
#include <wind/render/renderer.hpp>
#include <wind/sim/ball.hpp>

namespace wind::capture {

// A stopped draft only needs the authored transform. Build the actual collider
// set once, when starting a preview or seeking a playing capture.
class Playback final {
public:
  [[nodiscard]] world::Status load(const world::Snapshot& snapshot, std::uint64_t elapsed);
  [[nodiscard]] world::Status advance(std::uint32_t ticks);
  [[nodiscard]] render::SphereTransform transform() const;
  [[nodiscard]] bool has_ball() const {
    return id != 0;
  }

  std::uint32_t id{};
  sim::BallPose pose{};
  std::optional<sim::BallPose> at_300;

private:
  sim::BallRun run_;
};

} // namespace wind::capture
