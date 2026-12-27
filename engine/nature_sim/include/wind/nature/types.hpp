#pragma once

#include <cstdint>
#include <string_view>

namespace wind::nature {

inline constexpr std::uint32_t ticks_per_second = 60;
inline constexpr double step_s = 1.0 / ticks_per_second;
inline constexpr double gravity_m_s2 = 9.80665;

struct Vec2 {
  double x{}, y{};
};

struct Vec3 {
  double x{}, y{}, z{};
};

enum class Error : std::uint8_t { none, invalid_input, capacity, initialization };

struct [[nodiscard]] Status {
  Error code{};
  std::string_view message{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return code == Error::none;
  }
};

template <typename T> struct [[nodiscard]] Result {
  T value{};
  Status status{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return static_cast<bool>(status);
  }
};

} // namespace wind::nature
