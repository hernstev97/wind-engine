#pragma once

#include "application.hpp"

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

struct SDL_Window;
union SDL_Event;

namespace wind::editor {

struct View;

class Controls final {
public:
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

  [[nodiscard]] capture::Input handle(const SDL_Event& event);
  void begin(const char* title, ImGuiWindowFlags flags);
  void item(std::string_view kind, const char* label, bool activated = false,
            std::optional<ImVec2> origin = {});
  void draw_text(ImVec4 color, const char* format, ...) IM_FMTARGS(3);
  void right_label(const char* label, ImVec4 color);
  void camera_hint(const char* gesture, const char* action);
  void meter(const char* name, int& value, int minimum, int maximum);
  bool checkbox(const char* label, bool& value);
  void toolbar();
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
