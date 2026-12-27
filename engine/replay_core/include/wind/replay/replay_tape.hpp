#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <wind/replay/status.hpp>
#include <wind/world/world.hpp>

namespace wind::replay {

struct TickEvent {
  std::uint64_t sim_tick{};
  std::uint32_t input_bits{};
  std::string command_payload;
  bool operator==(const TickEvent&) const = default;
};

struct ReplayFrame {
  std::uint64_t sim_tick{};
  std::uint32_t input_bits{};
  std::span<const TickEvent> events;
  // A new world revision on command ticks and the final tick, otherwise null.
  const world::Snapshot* revision{};
};

// Owns all event bytes and prepared revisions. Frames borrow this storage.
// Consume one frame before each 60 Hz simulation step on the owner thread.
class Playback {
public:
  [[nodiscard]] std::optional<ReplayFrame> next() noexcept;
  [[nodiscard]] const world::World* completed_world() const noexcept;

private:
  friend class ReplayTape;
  std::unique_ptr<world::World> world_;
  std::vector<TickEvent> events_;
  std::vector<std::shared_ptr<const world::Snapshot>> revisions_;
  std::size_t event_{}, revision_{};
  std::uint64_t tick_{};
  std::uint32_t bits_{};
};

class ReplayTape {
public:
  [[nodiscard]] Status begin(const world::World& start, std::uint64_t seed) noexcept;
  // Absolute destination ticks. Ties retain insertion order. The last input
  // mask holds until the next event. Record a final sample to end a quiet run.
  [[nodiscard]] Status record(std::uint64_t sim_tick, std::uint32_t input_bits,
                              std::string_view command_payload = {}) noexcept;
  [[nodiscard]] Status serialize(std::string& text) const noexcept;
  [[nodiscard]] Status load(std::string_view text) noexcept;
  [[nodiscard]] Status save_file(const std::filesystem::path& file) const noexcept;
  [[nodiscard]] Status load_file(const std::filesystem::path& file) noexcept;

  // Stage all command transactions through World::replay before publishing.
  // Source edits and further recording cannot change the prepared playback.
  [[nodiscard]] Status prepare(const world::World& start, std::uint64_t seed,
                               Playback& playback) const noexcept;
  [[nodiscard]] std::uint64_t start_seed() const noexcept {
    return seed_;
  }
  [[nodiscard]] std::uint64_t start_tick() const noexcept {
    return tick_;
  }
  [[nodiscard]] std::string_view start_world_hash() const noexcept {
    return hash_;
  }
  [[nodiscard]] std::span<const TickEvent> events() const noexcept {
    return events_;
  }

private:
  std::string hash_, scene_sha256_;
  std::uint64_t seed_{}, tick_{};
  std::vector<TickEvent> events_;
  std::size_t payload_bytes_{};
};

} // namespace wind::replay
