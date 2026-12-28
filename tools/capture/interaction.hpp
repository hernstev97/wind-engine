#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wind::capture {

// Device-independent input samples in client pixels. A sample is never a
// world command: only the editor can turn the gesture into an Action.
struct Event {
  enum class Kind : std::uint8_t { idle, move, down, up, wheel, key, key_down, key_up, focus };
  Kind kind{};
  int x{}, y{}, button{1}, delta{};
  std::string key{};
  bool ctrl{}, shift{}, focused{};
};

struct PanelSize {
  int width{}, height{};
};

using Rect = std::array<float, 4>;
struct Widget {
  std::string_view type;
  std::string label;
  std::uint32_t id{};
  Rect rect{};
  std::optional<Rect> text;
  bool hovered{}, activated{}, disabled{}, clipped{};
};

struct Panel {
  std::string label;
  std::uint32_t id{};
  Rect rect{}, clip{};
  std::vector<Widget> widgets;
};

struct Layout {
  std::vector<Panel> panels;
  std::string_view gesture;
  bool viewport{};
};

} // namespace wind::capture
