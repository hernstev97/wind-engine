#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <wind/world/world.hpp>

namespace wind::world::detail {

constexpr std::size_t max_file_size = std::size_t{4} * 1024 * 1024;
constexpr std::size_t max_commands = 1024;
constexpr std::uint64_t max_tick = 4'294'967'295ULL;

struct Point {
  int x{}, y{};
  bool operator==(const Point&) const = default;
};

enum class Profile : std::uint8_t { Plain, Crater, Ridge };

struct Brush {
  Point center;
  int radius{}, delta{};
  bool smooth{};
  std::optional<int> water_level;
  int wet_band{};
  Profile profile{};
  std::vector<Point> trail;
};

struct WaterLevel {
  std::string lake;
  int level{};
  // Resolved against the active lake before the immutable command is stored.
  Point center{};
  int radius{};
};

struct Route {
  std::vector<Point> points;
  int width{};
};

enum class Control : std::uint8_t { Undo, Redo, Play, Stop };
using Edit = std::variant<Brush, WaterLevel, Route, Placement, Control>;
using Dirty = std::bitset<4>;

struct Command {
  std::string id, encoded;
  Edit edit;
  std::uint64_t tick{};
  std::string replace_id{};
  std::optional<std::size_t> replaced{};
};

struct Generator {
  std::uint32_t version{1}, seed{};
  bool operator==(const Generator&) const = default;
};

struct Scene {
  std::vector<Command> commands;
  std::uint64_t tick{};
  Generator generator;
};

[[nodiscard]] Status parse_scene(std::string_view text, Scene& scene);
[[nodiscard]] Status parse_command(std::string_view text, Command& command);
[[nodiscard]] Status parse_inputs(std::string_view text, std::vector<Command>& commands);

[[nodiscard]] std::string base_hash(std::uint32_t version);
[[nodiscard]] Dirty dirty_chunks(const Edit& edit, Generator generator);
using Rebuilt = std::array<std::shared_ptr<TerrainChunkMesh>, Dirty{}.size()>;
[[nodiscard]] std::shared_ptr<TerrainChunkMesh>
build_chunk(std::uint32_t id, std::span<const Edit* const> edits, Generator generator);

void add_water(Snapshot& draft, Rebuilt& rebuilt);

constexpr float meters(int mm) noexcept {
  return static_cast<float>(mm) / 1000.0F;
}

} // namespace wind::world::detail
