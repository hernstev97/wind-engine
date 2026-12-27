#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <wind/render/renderer.hpp>

namespace wind::capture {

enum class Action : std::uint8_t {
  none,
  close,
  play_stop,
  undo,
  redo,
  next_view,
  toggle_shadows,
  toggle_gtao
};

struct State {
  std::string_view revision;
  std::string_view error;
  std::size_t view{};
  bool playing{}, shadows{}, gtao{};
};

class Editor {
public:
  virtual ~Editor() = default;
  [[nodiscard]] virtual world::Status open() noexcept = 0;
  [[nodiscard]] virtual render::WindowTarget& target() noexcept = 0;
  [[nodiscard]] virtual Action poll() noexcept = 0;
  virtual void set_state(const State& state) noexcept = 0;
  virtual void close() noexcept = 0;
};

int run(std::span<char*> args, Editor* editor) noexcept;
} // namespace wind::capture
