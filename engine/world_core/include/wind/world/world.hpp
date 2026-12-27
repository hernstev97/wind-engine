#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <wind/world/terrain.hpp>

namespace wind::world {

struct [[nodiscard]] Status {
  int exit_code{};
  std::string code{"OK"}, message, pointer, op_id;
  [[nodiscard]] explicit operator bool() const noexcept {
    return exit_code == 0;
  }
};

// A handle belongs to one World. Use the authored ID for persistent references.
struct Handle {
  std::uint32_t slot{};
  std::uint64_t generation{};
  bool operator==(const Handle&) const = default;
};

struct Placement {
  std::string id, prefab;
  Vec3 position;
  Handle handle;
  Vec3 end{};      // second bank pivot for timber-bridge
  bool grounded{}; // position is the surface pivot, including for a placed ball
};

struct Lake {
  std::string id;
  Vec3 center;
  float radius{}, depth{};
  int water_level_mm{}, wet_band_mm{};
  bool operator==(const Lake&) const = default;
};

struct Path {
  std::string id;
  std::vector<std::array<float, 2>> points;
  float width{};
};

struct Snapshot {
  std::array<std::shared_ptr<const TerrainChunkMesh>, 4> chunks;
  std::vector<Placement> placements;
  std::vector<Lake> lakes;
  std::vector<Path> paths;
  std::string world_hash;
  std::uint32_t revision{}, seed{};
  bool playing{};
  std::uint64_t tick{};
  std::uint64_t playing_ticks{};

  [[nodiscard]] const Placement* resolve(Handle handle) const noexcept;
  [[nodiscard]] std::optional<Hit> raycast(Vec3 origin, Vec3 direction,
                                           float max_distance) const noexcept;
  [[nodiscard]] std::optional<Hit> surface_below(Vec3 origin, float max_distance) const noexcept;
};

// Load a scene before use. Published snapshots remain immutable across edits and reloads.
// Concurrent transactions based on a superseded revision are rejected, never merged silently.
class World {
public:
  World() = default;
  // Stage a candidate against one immutable revision, with an independent publication lock.
  explicit World(const World& base) noexcept : state_(base.current()) {}
  World& operator=(const World&) = delete;

  [[nodiscard]] Status load(std::string_view scene_json) noexcept;
  [[nodiscard]] Status load_file(const std::filesystem::path& file) noexcept;
  [[nodiscard]] Status apply(std::string_view command_json) noexcept;
  [[nodiscard]] Status apply_file(const std::filesystem::path& file) noexcept;
  [[nodiscard]] Status replay(std::string_view inputs_json, std::uint64_t target_tick) noexcept;
  [[nodiscard]] Status replay_file(const std::filesystem::path& file,
                                   std::uint64_t target_tick) noexcept;

  [[nodiscard]] std::shared_ptr<const Snapshot> snapshot() const noexcept;
  // IDs remain reserved even for commands that were undone or superseded.
  [[nodiscard]] bool has_command(const std::string& id) const noexcept;
  [[nodiscard]] bool history_full() const noexcept;
  [[nodiscard]] Status inspect(std::string_view id, std::string& command_json) const noexcept;
  [[nodiscard]] Status serialize(std::string& scene_json) const noexcept;
  [[nodiscard]] Status save_file(const std::filesystem::path& file) const noexcept;

private:
  struct State;
  [[nodiscard]] std::shared_ptr<const State> current() const noexcept;
  [[nodiscard]] Status publish(const std::shared_ptr<const State>& before,
                               std::shared_ptr<const State> after);
  mutable std::mutex mutex_;
  std::shared_ptr<const State> state_;
};

[[nodiscard]] Status schema(std::string& schema_json) noexcept;
[[nodiscard]] Status save_atomic(const std::filesystem::path& file, std::string_view text) noexcept;

} // namespace wind::world
