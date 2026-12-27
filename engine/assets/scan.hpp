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

struct Sources {
  std::string gltf, buffer, manifest_hash;
};

inline constexpr unsigned resolution = 4096;
inline constexpr unsigned mip_count = 13;
inline constexpr std::size_t map_bytes =
    ((std::size_t{resolution} * resolution * 4U - 1U) / 3U) * 4U;
inline constexpr std::array maps{"rock-color.rgba", "rock-normal.rgba", "ground-color.rgba",
                                 "ground-normal.rgba"};
struct Package {
  Scan rock;
  std::array<std::string, maps.size()> hashes;
};

[[nodiscard]] std::string digest(std::string_view bytes);
[[nodiscard]] world::Status sources(const std::filesystem::path& directory,
                                    Sources& result) noexcept;
[[nodiscard]] world::Status verify(const std::filesystem::path& directory) noexcept;
[[nodiscard]] world::Status read_mesh(const std::filesystem::path& path, std::string_view expected,
                                      Scan& result) noexcept;
[[nodiscard]] world::Status load(const std::filesystem::path& directory, Package& package) noexcept;

} // namespace wind::assets
