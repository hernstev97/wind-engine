#pragma once

#include "application.hpp"

#include <array>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <vector>

struct SDL_Window;

namespace wind::editor {

class Controls final {
public:
  void theme(std::uint32_t rows);
  void set_state(const capture::State& state) noexcept;
  [[nodiscard]] capture::Input poll();
  [[nodiscard]] render::Footprint footprint() const noexcept {
    return footprint_;
  }
  void draw();

private:
  enum class Panel : std::uint8_t { hidden, brush, camera, lighting };
  using Point = std::array<int, 2>;

  void toolbar();
  void tools();
  void status();
  void viewport();
  void sample(world::Vec3 p);
  void stroke(capture::Action action);
  void cancel();
  void send(capture::Action action);
  void tab(Panel panel);
  [[nodiscard]] bool button(const char* label, float width, bool active = false) const;

  capture::State state_;
  capture::Input pending_;
  Panel panel_{Panel::hidden};
  bool initialized_{}, compact_{}, lake_{}, lower_{}, level_{};
  int radius_{4500}, strength_{1150}, depth_{3600}, water_{-270};
  float scale_{1};
  std::vector<Point> trail_;
  std::optional<world::Hit> hit_;
  render::Footprint footprint_;
  std::shared_ptr<const world::Snapshot> base_, picked_;
  render::Camera picked_camera_{};
  ImVec2 picked_mouse_{};
  std::string id_, lake_id_;
};

[[nodiscard]] world::Status software_frame(SDL_Window* window,
                                           std::span<const std::uint32_t> frozen);
} // namespace wind::editor
