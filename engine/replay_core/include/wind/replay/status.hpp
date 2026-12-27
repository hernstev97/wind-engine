#pragma once

#include <cstdint>
#include <string_view>

namespace wind::replay {

enum class Error : std::uint8_t {
  none,
  io,
  budget,
  malformed,
  missing_field,
  unexpected_field,
  duplicate_key,
  unsupported_version,
  integrity,
  invalid_world,
  invalid_state,
  invalid_timeline,
  wrong_start,
  invalid_camera
};

struct [[nodiscard]] Status {
  Error code{};
  std::string_view message{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return code == Error::none;
  }
};

} // namespace wind::replay
