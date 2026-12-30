#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <wind/world/world.hpp>

namespace wind::assets {

struct Corner {
  world::Vec3 position;
  world::Vec3 normal;
  std::array<float, 2> uv{};
  std::array<float, 4> tangent{};
};
static_assert(sizeof(Corner) == 48);

struct Scan {
  std::vector<Corner> corners;
  world::Vec3 low, high;
};

// Local metres. The maximum plane distance is signed, conservative outside
// edges and corners, and exact on the faces of the convex outer proxy.
struct Plane {
  world::Vec3 normal;
  float offset{};
};
struct RockProxy {
  world::Vec3 low, high, center;
  float radius{};
  std::array<Plane, 98> planes{};
  [[nodiscard]] float distance(world::Vec3 point) const noexcept;
};
static_assert(sizeof(RockProxy) == 40 + 98 * 16);
struct Rock {
  std::array<Scan, 3> levels;
  RockProxy proxy;
  [[nodiscard]] std::span<const Corner> lod(std::size_t level) const noexcept {
    return level < levels.size() ? std::span<const Corner>(levels[level].corners)
                                 : std::span<const Corner>{};
  }
};
[[nodiscard]] RockProxy make_proxy(const Scan& scan) noexcept;
[[nodiscard]] world::Status load_rock(const std::filesystem::path& imported, std::string_view id,
                                      Rock& result) noexcept;

[[nodiscard]] world::Status load_nature_map(const std::filesystem::path& imported,
                                            std::string_view id, bool normal,
                                            std::span<char> destination) noexcept;

[[nodiscard]] world::Status load_nature_disp(const std::filesystem::path& imported,
                                             std::string_view id,
                                             std::span<char> destination) noexcept;

[[nodiscard]] world::Status load_pack_ground(const std::filesystem::path& directory,
                                             std::span<char> color_dst,
                                             std::span<char> normal_dst) noexcept;

struct Sources {
  std::string gltf, buffer, manifest_hash;
};

inline constexpr unsigned resolution = 4096;
inline constexpr unsigned mip_count = 13;
inline constexpr std::size_t map_bytes =
    ((std::size_t{resolution} * resolution * 4U - 1U) / 3U) * 4U;
inline constexpr std::size_t disp_base_bytes = std::size_t{resolution} * resolution;
inline constexpr std::size_t disp_bytes = ((std::size_t{resolution} * resolution * 4U - 1U) / 3U);
inline constexpr std::array maps{"rock-color.rgba", "rock-normal.rgba", "ground-color.rgba",
                                 "ground-normal.rgba"};
struct Package {
  Scan rock;
  std::array<std::string, maps.size()> hashes;
};

[[nodiscard]] std::string digest(std::string_view bytes);
[[nodiscard]] world::Status sources(const std::filesystem::path& directory, Sources& result,
                                    std::string_view model = {}) noexcept;
[[nodiscard]] world::Status verify(const std::filesystem::path& directory) noexcept;
[[nodiscard]] world::Status read_mesh(const std::filesystem::path& path, std::string_view expected,
                                      Scan& result) noexcept;
[[nodiscard]] world::Status load(const std::filesystem::path& directory, Package& package) noexcept;

} // namespace wind::assets
