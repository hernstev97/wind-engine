#pragma once

#include "application.hpp"
#include "failure.hpp"
#include "output.hpp"
#include "playback.hpp"
#include "reload.hpp"
#include "river.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <wind/platform/channel.hpp>
#include <wind/platform/watcher.hpp>

namespace wind::capture {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using world::Status;
using Cameras = std::array<render::Camera, 3>;

inline constexpr std::uint32_t scene_changed = 1U;

struct Arguments {
  Scene preset{};
  render::Rapids rapids{};
  fs::path scene{"examples/calibration/scene.json"};
  fs::path views, ipc, presets, asset, movement, route, wind_probes_file;
  bool robot{}, fixed_camera{}, custom_views{}, valley{}, film{}, dive{};
  fs::path output, inputs, shader, script, video;
  render::Options gpu;
  render::Effects effects;
  render::TerrainEffects terrain;
  PreviewMaterials materials;
  std::optional<std::uint64_t> tick;
  std::uint64_t frames{}, sequence{};
  std::optional<float> orbit_sun;
  bool contact_waves{true};
  bool headless{}, bench{}, return_trip{}, watch{}, verify_motion{}, freeze{}, shadows{true};

  [[nodiscard]] float far_clip() const {
    return effects.horizon ? render::horizon_m : render::far_m;
  }
};

inline void require(Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}

enum class Issue : std::uint8_t { input, scene, shader, scan, asset, count };

class Script;

struct Session {
  explicit Session(Editor* ui) : editor(ui) {}
  const Clock::time_point start{Clock::now()};
  Editor* editor;
  AllocationCounter counter{};
  std::size_t steady_frames{}, steady_calls{};
  Arguments config;
  Cameras cameras{};
  std::shared_ptr<Reach> reach;
  [[nodiscard]] std::shared_ptr<const world::Snapshot> visible_scene() const;
  void prepare_scene();
  [[nodiscard]] Status switch_scene(Scene name);
  void prime_river(render::Renderer& renderer, std::uint64_t ticks);
  std::vector<render::RiverRock> cliffs;
  std::vector<world::Vec3> wind_probes;
  std::unique_ptr<world::World> world{std::make_unique<world::World>()};
  Cameras presets{}, draft_cameras{};
  struct ViewState {
    Cameras cameras, presets;
    std::size_t selected{};
  };
  std::optional<ViewState> prior_view;
  std::unique_ptr<world::World> draft;
  Playback draft_preview, brush_preview;
  std::shared_ptr<const world::Snapshot> brush;
  std::uint64_t draft_tick{}, transitions{}, ipc_changes{}, ipc_conflicts{}, pause_count{},
      resume_count{}, busy_resumes{};
  std::size_t draft_view{};
  bool paused{}, dirty{}, closing{}, brush_visible{};
  std::string file_state, last_command, diagnostic, notice;
  std::string next_id, repro_path;
  std::uint64_t sequence{};
  std::uint32_t generation{};
  platform::Channel channel;
  platform::Watcher watcher;
  Reloads reloads;
  std::array<std::string, static_cast<std::size_t>(Issue::count)> errors{};
  [[nodiscard]] std::shared_ptr<const world::Snapshot> design() const;
  [[nodiscard]] Status save();
  [[nodiscard]] Status repro();
  [[nodiscard]] Status save_view(std::size_t index);
  [[nodiscard]] Status apply(std::string_view command, bool temporary = false);
  [[nodiscard]] Status input(const Input& event);
  [[nodiscard]] Status request(std::string_view packet);
  void poll_channel(Script* script);
  void feedback(const Status& status, Issue issue = Issue::input);
  void reserve_id();
  void sync_ui();
  [[nodiscard]] Status configure_robot();
  [[nodiscard]] Status select_character(bool robot);
  [[nodiscard]] Json robot_report() const;
  [[nodiscard]] Json robot_inputs() const;
  void drive_character();
  void follow(world::Vec3 before);
  void focus_robot();
  std::array<bool, static_cast<std::size_t>(DriveKey::reset)> held{};

  std::array<std::uint64_t, 30> reload_usage{};
  render::Metrics metrics;
  Motion motion;
  Playback preview;
  Json performance;
  std::vector<Shot> shots;
  std::uint64_t motion_tick{}, reload_count{}, rejected_reloads{};
  std::size_t selected{};
  std::uint64_t shader_reloads{}, shader_rejections{}, asset_rejections{};
  std::shared_ptr<const render::LiveAsset> model;
  std::uint64_t asset_reloads{};
  bool invalid_source{};

  [[nodiscard]] Status load_scene();
  [[nodiscard]] Json report(const Status& status) const;
  [[nodiscard]] Json execute(std::span<char*> args);
  enum class Capture : std::uint8_t { display, warmup, scene, editor_planes, freeze };
  void capture(render::Renderer& renderer, std::size_t view, Capture mode, float exposure_dt_s);
  void window_loop(render::Renderer& renderer, std::optional<platform::GpuLock>& lock,
                   Script* script);
  void offscreen(render::Renderer& renderer);
};

} // namespace wind::capture
