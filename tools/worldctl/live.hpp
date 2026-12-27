#pragma once

#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <wind/world/world.hpp>

namespace wind::cli {
[[nodiscard]] world::Status live(std::string_view socket, std::span<const std::string_view> args,
                                 std::optional<std::uint32_t> revision,
                                 std::optional<std::uint32_t> generation, nlohmann::json& reply);
}
