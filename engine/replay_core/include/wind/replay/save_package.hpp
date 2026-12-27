#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <wind/replay/status.hpp>
#include <wind/sim/simulation.hpp>

namespace wind::world {
class World;
}

namespace wind::replay {

// Save IDs survive a restart. Runtime handles never cross this boundary.
struct SavedBody {
  std::uint64_t id{};
  float radius_m{};
  sim::BodyState state;
};

struct TrailDelta {
  std::uint32_t cell{};
  float depth_m{};
};

struct FractureDelta {
  std::uint64_t tick{};
  std::uint32_t plank{};
  std::uint64_t body_id{};
};

// One immutable world revision and its matching simulation samples. A failed
// capture or load retains all previous data. Serialize always writes version 2.
class SavePackage {
public:
  static constexpr std::uint32_t schema_version = 2;

  [[nodiscard]] Status capture(const world::World& world, std::uint64_t seed,
                               std::span<const SavedBody> bodies,
                               std::span<const TrailDelta> trails = {},
                               std::span<const FractureDelta> fractures = {}) noexcept;
  [[nodiscard]] Status load(std::string_view text) noexcept;
  [[nodiscard]] Status load_file(const std::filesystem::path& file) noexcept;
  [[nodiscard]] Status serialize(std::string& text) const noexcept;
  [[nodiscard]] Status save_file(const std::filesystem::path& file) const noexcept;
  [[nodiscard]] Status restore_world(world::World& world) const noexcept;

  [[nodiscard]] std::uint64_t seed() const noexcept {
    return seed_;
  }
  [[nodiscard]] std::uint64_t tick() const noexcept {
    return tick_;
  }
  [[nodiscard]] std::string_view world_hash() const noexcept {
    return hash_;
  }
  [[nodiscard]] std::string_view scene() const noexcept {
    return scene_;
  }
  [[nodiscard]] std::span<const SavedBody> bodies() const noexcept {
    return bodies_;
  }
  [[nodiscard]] std::span<const TrailDelta> trails() const noexcept {
    return trails_;
  }
  [[nodiscard]] std::span<const FractureDelta> fractures() const noexcept {
    return fractures_;
  }

private:
  std::string scene_, hash_;
  std::uint64_t tick_{}, seed_{};
  std::vector<SavedBody> bodies_;
  std::vector<TrailDelta> trails_;
  std::vector<FractureDelta> fractures_;
};

} // namespace wind::replay
