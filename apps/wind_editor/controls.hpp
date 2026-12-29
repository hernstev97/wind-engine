#pragma once

#include "application.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

struct SDL_Window;

namespace wind::editor {

// Rotate about the viewer, not an orbit pivot. A static terrain query cannot
// represent the two water levels or the space underneath the rock arch.
struct Flight {
  float forward{}, right{}, up{};
  float dx{}, dy{}, wheel{};

  [[nodiscard]] render::Camera move(render::Camera camera, float focus, float distance) const {
    const auto eye = camera.eye;
    const float x = camera.target.x - eye.x, y = camera.target.y - eye.y,
                z = camera.target.z - eye.z;
    const auto yaw = std::atan2(y, x) - dx / focus;
    const auto pitch = std::clamp(std::atan2(z, std::hypot(x, y)) - dy / focus, -1.55F, 1.55F);
    const auto u = std::cos(yaw), v = std::sin(yaw);
    const world::Vec3 look{u * std::cos(pitch), v * std::cos(pitch), std::sin(pitch)};
    const float step = distance / std::max(1.F, std::hypot(forward, right, up));
    const float dolly = forward * step + wheel * .35F;
    const float strafe = right * step;
    const auto limit = [](float p) { return std::clamp(p, -99.F, 99.F); };
    camera.eye = {limit(eye.x + look.x * dolly + v * strafe),
                  limit(eye.y + look.y * dolly - u * strafe),
                  limit(eye.z + look.z * dolly + up * step)};
    // Keep the focus distance for subsequent panning. Shorten it at the
    // boundary so even a saved view stays within the 100 m camera domain.
    const auto depth = std::min(
        std::hypot(x, y, z),
        100.F - std::max({std::abs(camera.eye.x), std::abs(camera.eye.y), std::abs(camera.eye.z)}));
    camera.target = {camera.eye.x + depth * look.x, camera.eye.y + depth * look.y,
                     camera.eye.z + depth * look.z};
    return camera;
  }
};

// Shared by ordinary orbit navigation and captured Play input.
inline render::Camera constrained(const capture::State& state, render::Camera camera) {
  const auto p = camera.eye;
  if (!(std::abs(p.x) <= 99 && std::abs(p.y) <= 99 && std::abs(p.z) <= 99)) {
    return state.camera;
  }
  if (const auto ground = state.scene->surface_below({p.x, p.y, 100}, 200)) {
    camera.eye.z = std::max(p.z, ground->position.z + 0.201F);
  }
  return camera.eye.z <= 99 ? camera : state.camera;
}

inline render::Camera orbit(const capture::State& state, float focus, float dx, float dy,
                            float wheel) {
  auto camera = state.camera;
  const auto target = camera.target;
  const float x = camera.eye.x - target.x, y = camera.eye.y - target.y, z = camera.eye.z - target.z;
  const auto distance = std::sqrt(x * x + y * y + z * z);
  const auto yaw = std::atan2(y, x) - dx * 3 / focus;
  const auto pitch = std::clamp(std::atan2(z, std::hypot(x, y)) + dy * 3 / focus, -1.47F, 1.47F);
  const auto next = std::clamp(distance * std::exp(-0.15F * wheel), 0.5F, 86.0F);
  const auto radius = next * std::cos(pitch);
  camera.eye = {target.x + radius * std::cos(yaw), target.y + radius * std::sin(yaw),
                target.z + next * std::sin(pitch)};
  return constrained(state, camera);
}

class PlayMouse final {
public:
  using SetMode = bool (*)(SDL_Window*, bool);
  explicit PlayMouse(SDL_Window* window = nullptr, SetMode mode = nullptr)
      : window_(window), mode_(mode) {}

  [[nodiscard]] bool captured() const noexcept {
    return captured_;
  }

  void click(const capture::State& state, bool over_ui, float x, float y, float width,
             float height) {
    if (!captured_ && focused_ && state.playing && !state.paused && !state.closing && !over_ui &&
        x >= 0 && y >= 0 && x < width && y < height && (!mode_ || mode_(window_, true))) {
      captured_ = true;
      x_ = x;
      y_ = y;
    }
  }

  void focus(bool focused) {
    focused_ = focused;
    if (!focused) {
      release();
    }
  }

  void release() {
    dx_ = dy_ = 0;
    if (captured_ && (!mode_ || mode_(window_, false))) {
      captured_ = false;
    }
  }

  capture::Action escape() {
    if (!captured_) {
      return capture::Action::close;
    }
    release();
    return capture::Action::none;
  }

  capture::Action dispatch(capture::Action action) {
    using capture::Action;
    if (action == Action::toggle_gpu || action == Action::play_stop || action == Action::close ||
        action == Action::switch_scene) {
      release();
    }
    return action;
  }

  void motion(float dx, float dy) {
    if (captured_ && std::isfinite(dx_ + dx) && std::isfinite(dy_ + dy)) {
      dx_ += dx;
      dy_ += dy;
    }
  }

  // Script events carry absolute client pixels. Start each sequence at the press.
  void move_to(float x, float y) {
    motion(x - x_, y - y_);
    x_ = x;
    y_ = y;
  }

  [[nodiscard]] capture::Input look(const capture::State& state, float focus) {
    const auto dx = std::exchange(dx_, 0.F), dy = std::exchange(dy_, 0.F);
    if ((dx == 0 && dy == 0) || !(focus > 0) || !std::isfinite(focus)) {
      return {};
    }
    return {capture::Action::camera, 0, orbit(state, focus, dx, dy, 0)};
  }

private:
  SDL_Window* window_;
  SetMode mode_;
  bool focused_{true}, captured_{};
  float x_{}, y_{}, dx_{}, dy_{};
};
} // namespace wind::editor

#ifndef WIND_EDITOR_INPUT_ONLY
#include <array>
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>

union SDL_Event;

namespace wind::editor {

struct View;

class Controls final {
public:
  void bind_mouse(SDL_Window* window);
  void release_mouse() {
    mouse_.release();
  }
  void theme(std::uint32_t rows);
  void set_state(const capture::State& state) noexcept;
  [[nodiscard]] capture::Input poll(const capture::Event* sample);
  void trace(capture::PanelSize size) noexcept {
    tracing_ = true;
    panel_size_ = size;
  }
  [[nodiscard]] const capture::Layout& layout() const noexcept {
    return layout_;
  }
  [[nodiscard]] render::Footprint footprint() const noexcept {
    return footprint_;
  }
  void draw();
  [[nodiscard]] capture::Cursor cursor() const noexcept {
    return cursor_;
  }

private:
  enum class Panel : std::uint8_t { hidden, brush, camera, lighting, path, place };
  using Point = std::array<int, 2>;

  [[nodiscard]] bool named() const noexcept {
    return state_.preset != capture::Scene::custom;
  }
  [[nodiscard]] bool editable() const noexcept {
    return !named() || state_.preset == capture::Scene::editor;
  }
  [[nodiscard]] capture::Input read_events(const capture::Event* sample);
  [[nodiscard]] capture::Input handle(const SDL_Event& event);
  void begin(const char* title, ImGuiWindowFlags flags);
  void item(std::string_view kind, const char* label, bool activated = false,
            std::optional<ImVec2> origin = {});
  void draw_text(ImVec4 color, const char* format, ...) IM_FMTARGS(3);
  void right_label(const char* label, ImVec4 color);
  void camera_hint(const char* gesture, const char* action);
  void meter(const char* name, int& value, int minimum, int maximum);
  bool checkbox(const char* label, bool& value);
  void scene_bar();
  void history_buttons();
  void construction_buttons();
  void toolbar();
  void lighting();
  void tools();
  void status();
  void viewport();
  void construct(const View& view, ImVec2 mouse);
  void path_handles(const View& view, ImVec2 mouse);
  void path_command(capture::Action action);
  void place(const View& view, ImVec2 mouse);
  void placement_tools();
  void path_tools();
  void icon(placement::Prop prop, const char* text);
  void check_panel();
  [[nodiscard]] const world::Path* selected_path() const noexcept;
  [[nodiscard]] bool has_bridge() const noexcept;
  void sample(world::Vec3 p);
  void stroke(capture::Action action);
  void cancel();
  void send(capture::Action action);
  void tab(Panel panel);
  [[nodiscard]] bool button(const char* label, float width, bool active = false);

  PlayMouse mouse_;
  capture::State state_;
  capture::Input pending_;
  Panel panel_{Panel::hidden};
  bool initialized_{}, compact_{}, lake_{}, lower_{}, level_{}, hidden_{};
  int radius_{4500}, strength_{1150}, depth_{3600}, water_{-270};
  float scale_{1};
  std::vector<Point> trail_;
  std::optional<world::Hit> hit_;
  render::Footprint footprint_;
  std::shared_ptr<const world::Snapshot> base_, picked_;
  render::Camera picked_camera_{};
  ImVec2 picked_mouse_{};
  std::string id_, lake_id_;

  capture::Cursor cursor_{};
  int width_mm_{2480};
  std::string route_;
  std::optional<world::Vec3> first_;
  std::optional<std::size_t> dragging_;
  std::shared_ptr<const world::Snapshot> knots_scene_;
  struct Knot {
    std::size_t path, index;
    world::Vec3 position;
  };
  std::vector<Knot> knots_;
  std::optional<world::Vec3> cursor_m_;
  placement::Prop prop_{placement::Prop::rock};
  placement::Proposal proposal_;
  placement::BridgeAssembly ghost_;
  bool cursor_dirty_{true}, ghost_valid_{}, placed_{};
  std::uint32_t clipped_{};
  bool tracing_{};
  capture::PanelSize panel_size_;
  capture::Layout layout_;
  std::uint32_t placed_at_{};
};

[[nodiscard]] world::Status software_frame(SDL_Window* window, std::uint32_t rows,
                                           std::span<const std::uint32_t> frozen,
                                           std::vector<std::uint32_t>& pixels);
} // namespace wind::editor
#endif
