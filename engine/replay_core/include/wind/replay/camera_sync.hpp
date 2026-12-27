#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <wind/replay/status.hpp>
#include <wind/sim/simulation.hpp>

namespace wind::replay {

struct CameraPose {
  world::Vec3 eye_m, target_m;
  int vertical_fov_deg{};
  bool operator==(const CameraPose&) const = default;
};

// A single clock for all three views. Positive Z is up and forward is -Y.
struct CameraFrame {
  std::uint64_t sim_tick{}, sim_time_ns{};
  CameraPose player, observer, overview;
  bool operator==(const CameraFrame&) const = default;
};

class CameraRigSync {
public:
  // The first sample anchors the filter. Advance once per completed tick.
  // Repeated renders read the same frame and never advance the simulation.
  [[nodiscard]] Status advance(const sim::BodyState& body) noexcept;
  [[nodiscard]] const std::optional<CameraFrame>& frame() const noexcept {
    return frame_;
  }
  [[nodiscard]] Status manifest(std::string& text) const noexcept;
  // Exact schema-1 --views input, with no extra keys.
  [[nodiscard]] Status capture_views(std::string& text) const noexcept;

private:
  std::optional<CameraFrame> frame_;
};

} // namespace wind::replay
