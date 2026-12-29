#pragma once

#include "interaction.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <wind/render/renderer.hpp>

namespace wind::capture {

enum class Scene : std::uint8_t { custom, showcase, rapids, valley, underwater, editor };
inline constexpr std::array scene_names{"custom", "showcase",   "rapids",
                                        "valley", "underwater", "editor"};

enum class Action : std::uint8_t {
  none,
  close,
  cancel_close,
  save_close,
  discard_close,
  play_stop,
  undo,
  redo,
  next_view,
  set_view,
  save_view,
  camera,
  toggle_shadows,
  toggle_gtao,
  toggle_gi,
  toggle_csm,
  toggle_contacts,
  toggle_fog,
  toggle_clouds,
  toggle_bloom,
  toggle_auto_exposure,
  toggle_meshlets,
  toggle_hiz,
  toggle_meshlet_debug,
  toggle_grass,
  toggle_gpu,
  preview,
  commit,
  cancel,
  save,
  repro,
  select_ball,
  select_robot,
  drive,
  jump,
  switch_scene,
  set_sun,
  toggle_pcss,
  toggle_spray_light,
  toggle_foam,
  toggle_falls,
  toggle_volume_shadows
};

enum class DriveKey : std::uint8_t { forward, back, left, right, sprint, sprint_right, reset };

struct Input {
  Action action{};
  std::size_t view{};
  render::Camera camera{};
  std::string command{}, base_hash{};
  std::uint32_t revision{};
  DriveKey key{};
  bool pressed{};
  Scene preset{};
  float sun_elevation_deg{};
};

struct State {
  std::shared_ptr<const world::Snapshot> scene;
  render::Camera camera{};
  std::string_view error, notice, next_id;
  std::size_t view{};
  std::uint64_t ball_tick{};
  bool playing{}, shadows{};
  render::Effects effects{};
  bool paused{}, preview{}, connected{}, dirty{}, ball{}, compact{};
  bool closing{};
  const placement::Layout* layout{};
  std::size_t fractures{};
  double bend_mm{};
  bool grass{};
  std::size_t roots{};
  float max_depth_mm{};
  bool robot{};
  bool valley{};
  Scene preset{};
  render::Rapids rapids{};
};

// Values from the last submitted overlay, for live clients and window QA.
struct Cursor {
  std::string_view tool, result;
  world::Vec3 foot_m, end_m, center_m;
  std::uint32_t clipped{};
};

class Editor {
public:
  virtual ~Editor() = default;
  [[nodiscard]] virtual world::Status open(std::uint32_t rows, const PanelSize* headless) = 0;
  [[nodiscard]] virtual render::WindowTarget& target() noexcept = 0;
  [[nodiscard]] virtual Input poll(const Event* sample = nullptr) = 0;
  [[nodiscard]] virtual std::span<std::uint32_t> offscreen_pixels() noexcept = 0;
  [[nodiscard]] virtual const Layout& layout() const noexcept = 0;
  [[nodiscard]] virtual render::Footprint footprint() const noexcept = 0;
  [[nodiscard]] virtual Cursor cursor() const noexcept = 0;
  virtual void set_state(const State& state) noexcept = 0;
  [[nodiscard]] virtual world::Status
  paused_frame(std::span<const std::uint32_t> pixels) noexcept = 0;
  virtual void resume() noexcept = 0;
  virtual void close() noexcept = 0;
};

// Only the separately linked heap probe provides a counter.
using AllocationCounter = std::size_t (*)() noexcept;
int run(std::span<char*> args, Editor* editor, AllocationCounter counter = nullptr) noexcept;
} // namespace wind::capture
