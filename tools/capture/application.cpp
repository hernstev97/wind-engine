#include "application.hpp"

#include "benchmark.hpp"
#include "failure.hpp"
#include "output.hpp"
#include "playback.hpp"
#include "reload.hpp"
#include "scan.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wind::capture {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using world::Status;
using Cameras = std::array<render::Camera, 3>;

struct Arguments {
  fs::path scene{"examples/calibration/scene.json"};
  fs::path views;
  fs::path output, inputs, shader;
  render::Options gpu;
  render::Effects effects;
  render::TerrainEffects terrain;
  std::optional<std::uint64_t> tick;
  std::uint64_t frames{};
  bool bench{}, watch{}, verify_motion{}, freeze{}, shadows{true};
};

[[noreturn]] void invalid(std::string context) {
  throw Failure{{2, "INVALID_INPUT", std::move(context), {}, {}}};
}

void require(Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}

std::uint64_t number(std::string_view text, std::uint64_t limit) {
  std::uint64_t result{};
  const auto* first = text.data();
  const auto* end = first + text.size();
  const auto parsed = std::from_chars(first, end, result);
  if (parsed.ec != std::errc{} || parsed.ptr != end || result > limit) {
    invalid("Invalid integer or out of range");
  }
  return result;
}

void parse(Arguments& config, std::span<char*> args, bool editor) {
  std::size_t cursor = 0;
  if (!editor && !args.empty() && std::string_view(args.front()) == "capture") {
    ++cursor;
  }
  if (cursor < args.size() && !std::string_view(args[cursor]).starts_with("--")) {
    config.scene = args[cursor++];
  }
  std::set<std::string_view> seen;
  while (cursor < args.size()) {
    const std::string_view key = args[cursor++];
    if (!seen.insert(key).second) {
      invalid("Repeated argument");
    }
    const auto value = [&]() -> std::string_view {
      if (cursor == args.size() || std::string_view(args[cursor]).starts_with("--") ||
          std::string_view(args[cursor]).empty()) {
        invalid("Missing argument");
      }
      return args[cursor++];
    };
    if (key == "--out") {
      config.output = value();
    } else if (key == "--views") {
      config.views = value();
    } else if (key == "--inputs") {
      config.inputs = value();
    } else if (key == "--tick") {
      config.tick = number(value(), 4'294'967'295ULL);
    } else if (key == "--benchmark" && !editor) {
      config.bench = true;
      config.gpu.image_height = 1080;
    } else if (key == "--validate") {
      config.gpu.validation = true;
    } else if (key == "--test-sync-hazard" && !editor) {
      config.gpu.test_sync_hazard = true;
    } else if (key == "--max-vram-mb") {
      config.gpu.cap_bytes = number(value(), 4096) * render::mib;
      if (config.gpu.cap_bytes == 0) {
        invalid("VRAM cap must be in [1, 4096] MiB");
      }
    } else if (key == "--no-gtao") {
      config.effects.gtao = false;
    } else if (key == "--no-sky") {
      config.effects.atmosphere = false;
    } else if (key == "--no-normal-maps") {
      config.effects.normals = false;
    } else if (key == "--no-agx") {
      config.effects.agx = false;
    } else if (key == "--no-specular") {
      config.effects.specular = false;
    } else if (key == "--sun-deg") {
      const auto degrees = number(value(), 89);
      if (degrees == 0) {
        invalid("Expected solar elevation of 1..89 degrees");
      }
      config.effects.sun_elevation_deg = static_cast<float>(degrees);
    } else if (key == "--asset-root") {
      config.gpu.asset_root = value();
    } else if (key == "--no-shadows") {
      config.shadows = false;
    } else if (key == "--no-triplanar") {
      config.terrain.triplanar = false;
    } else if (key == "--no-wetness") {
      config.terrain.wetness = false;
    } else if (key == "--no-reflections") {
      config.terrain.reflections = false;
    } else if (key == "--no-water") {
      config.terrain.water = false;
    } else if (key == "--verify-motion" && !editor) {
      config.verify_motion = true;
    } else if (key == "--no-motion") {
      config.freeze = true;
    } else if (key == "--watch-shader" && editor) {
      config.shader = value();
    } else if (key == "--watch" && editor) {
      config.watch = true;
    } else if (key == "--frames" && editor) {
      config.frames = number(value(), 1'000'000);
      if (config.frames == 0) {
        invalid("Expected a positive frame count");
      }
    } else {
      invalid("Unknown argument");
    }
  }
  if (!config.shader.empty() && !config.watch) {
    invalid("Shader reload requires --watch");
  }
  if (!config.inputs.empty() && (!config.tick || config.watch)) {
    invalid("Replay requires --tick and a fixed scene");
  }
  if (editor && !config.watch && !config.output.empty() && config.frames == 0) {
    config.frames = 1;
  }
  if (config.bench && (!config.output.empty() || config.freeze || config.verify_motion ||
                       config.tick.value_or(0) != 0)) {
    invalid("Benchmark requires a moving scene at tick 0 and no capture output");
  }
  if (!editor && !config.bench && config.output.empty()) {
    config.output = "runs/capture-" + std::to_string(Clock::now().time_since_epoch().count());
  }
  if (!config.output.empty() && fs::exists(config.output)) {
    throw Failure{{2, "OUTPUT_EXISTS", "Use a fresh output directory", {}, {}}};
  }
}

int camera_integer(const Json& value, int lower, int upper) {
  // Check unsigned tokens before conversion so UINT64_MAX cannot become -1.
  if (!value.is_number_integer() ||
      (value.is_number_unsigned() &&
       value.get<std::uint64_t>() > static_cast<std::uint64_t>(upper))) {
    invalid("Invalid camera integer");
  }
  const auto integer = value.get<std::int64_t>();
  if (integer < lower || integer > upper) {
    invalid("Camera value outside the supported range");
  }
  return static_cast<int>(integer);
}

world::Vec3 vector_mm(const Json& value) {
  if (!value.is_array() || value.size() != 3) {
    invalid("Expected three integer millimeter coordinates");
  }
  const auto component = [&](std::size_t i) {
    return static_cast<float>(camera_integer(value.at(i), -100'000, 100'000)) / 1000.0F;
  };
  return {component(0), component(1), component(2)};
}

Cameras load_cameras(const fs::path& path) {
  if (!fs::is_regular_file(path)) {
    throw Failure{{5, "MISSING_VIEWS", "Cannot read camera configuration", {}, {}}};
  }
  const auto size = fs::file_size(path);
  if (size > 65536) {
    invalid("Oversized camera configuration");
  }
  std::ifstream input(path, std::ios::binary);
  std::string bytes(static_cast<std::size_t>(size), '\0');
  if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) ||
      input.peek() != std::char_traits<char>::eof() || input.bad()) {
    throw Failure{{5, "MISSING_VIEWS", "Unreadable or changing camera configuration", {}, {}}};
  }
  if (bytes.find('\0') != std::string::npos) {
    invalid("Unexpected NUL in camera configuration");
  }
  std::vector<std::set<std::string>> keys;
  const auto check_keys = [&](int depth, Json::parse_event_t event, const Json& value) {
    if (depth > 8) {
      invalid("Excessive camera nesting");
    }
    if (event == Json::parse_event_t::object_start) {
      keys.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      keys.pop_back();
    } else if (event == Json::parse_event_t::key &&
               !keys.back().insert(value.get<std::string>()).second) {
      invalid("Duplicate camera field");
    }
    return true;
  };
  const auto data = Json::parse(bytes, check_keys);
  Cameras views{};
  const bool grid = data.contains("metric_grid");
  if (!data.is_object() || data.size() != (grid ? 3U : 2U) ||
      (grid && !data.at("metric_grid").is_boolean()) ||
      camera_integer(data.at("schema"), 1, 1) != 1 || !data.at("views").is_array() ||
      data.at("views").size() != views.size()) {
    invalid("Expected three calibrated views");
  }
  for (std::size_t i = 0; i < views.size(); ++i) {
    const auto& view = data.at("views").at(i);
    if (!view.is_object() || view.size() != 3) {
      invalid("Unexpected camera fields");
    }
    views[i] = {vector_mm(view.at("eye_mm")), vector_mm(view.at("target_mm")),
                static_cast<float>(camera_integer(view.at("vertical_fov_deg"), 5, 140)),
                data.value("metric_grid", false)};
    const auto& camera = views[i];
    if (camera.eye.x == camera.target.x && camera.eye.y == camera.target.y) {
      invalid("Camera must have a nonvertical view direction");
    }
  }
  return views;
}

struct Session {
  explicit Session(Editor* ui) : editor(ui) {}
  const Clock::time_point start{Clock::now()};
  Editor* editor;
  Arguments config;
  Cameras cameras{};
  std::unique_ptr<world::World> world{std::make_unique<world::World>()};
  fs::file_time_type modified{};
  std::array<std::uint64_t, 30> reload_usage{};
  render::Metrics metrics;
  Motion motion;
  Playback preview;
  Json performance;
  std::vector<Shot> shots;
  std::uint64_t motion_tick{}, reload_count{}, rejected_reloads{};
  std::size_t selected{};
  std::uint64_t shader_reloads{}, shader_rejections{}, asset_rejections{};
  bool invalid_source{};

  [[nodiscard]] Status update(std::string_view command = {});
  [[nodiscard]] Json report(const Status& status) const;
  [[nodiscard]] Json execute(std::span<char*> args);
  void capture(render::Renderer& renderer, std::size_t view, bool save);
  void window_loop(render::Renderer& renderer);
  void offscreen(render::Renderer& renderer);
};

void Session::capture(render::Renderer& renderer, std::size_t view, bool save) {
  const auto snapshot = world->snapshot();
  const render::Frame frame{*snapshot,      cameras[view],  motion_tick,        config.shadows,
                            config.effects, config.terrain, preview.transform()};
  if (!save) {
    require(renderer.draw(frame));
    return;
  }
  auto& shot = shots.emplace_back();
  shot.camera = frame.camera;
  require(renderer.draw(frame, &shot.image));
  shot.frame_ms = metrics.frame_ms;
  shot.gpu_ms = metrics.gpu_ms;
  shot.visible_draws = metrics.visible_draws;
}

void Session::offscreen(render::Renderer& renderer) {
  shots.reserve(cameras.size());
  for (std::size_t i = 0; i < cameras.size(); ++i) {
    capture(renderer, i, true);
  }
  if (config.verify_motion) {
    const auto snapshot = world->snapshot();
    const std::uint64_t interval = preview.has_ball() ? 30 : 3;
    const auto advanced = motion_tick + (snapshot->playing && !config.freeze ? interval : 0);
    Playback moved;
    require(moved.load(*snapshot, advanced));
    render::Readback next;
    require(renderer.draw({*snapshot, cameras.front(), advanced, config.shadows, config.effects,
                           config.terrain, moved.transform()},
                          &next));
    const auto ticks = advanced - motion_tick;
    const auto a = preview.pose.body.position;
    const auto b = moved.pose.body.position;
    const auto displacement =
        preview.has_ball() ? std::hypot(b.x - a.x, b.y - a.y, b.z - a.z)
        : render::has_scan(*snapshot)
            ? std::abs(render::sphere_travel(advanced) - render::sphere_travel(motion_tick))
            : 2.0F * render::blade_radius *
                  std::abs(std::sin(std::numbers::pi_v<float> * static_cast<float>(ticks) /
                                    static_cast<float>(render::revolution_ticks)));
    motion = compare(shots.front().image, next, ticks, displacement, preview.id);
  }
}

Status Session::update(std::string_view command) {
  auto candidate = std::make_unique<world::World>(*world);
  auto status = command.empty() ? candidate->load_file(config.scene) : candidate->apply(command);
  if (status && command.empty() && config.tick) {
    status = config.inputs.empty() ? candidate->replay(R"({"schema":1,"events":[]})", *config.tick)
                                   : candidate->replay_file(config.inputs, *config.tick);
  }
  if (status) {
    status = render::validate_placements(*candidate->snapshot());
  }
  // A scene edit can introduce a scan into an already running editor.
  // Reject an invalid source before replacing the current world and its mesh.
  if (status && config.watch && render::has_scan(*candidate->snapshot()) &&
      (invalid_source || (world->snapshot() && !render::has_scan(*world->snapshot())))) {
    status = assets::verify(config.gpu.asset_root);
  }
  Playback next;
  if (status) {
    const auto seek = config.freeze ? 0 : candidate->snapshot()->playing_ticks;
    status = next.load(*candidate->snapshot(), seek);
  }
  if (status) {
    preview = std::move(next);
    world.swap(candidate);
    if (command.empty()) {
      motion_tick = config.freeze ? 0 : world->snapshot()->playing_ticks;
    }
  } else if (status.exit_code == 4) {
    throw Failure{std::move(status)};
  }
  return status;
}

void Session::window_loop(render::Renderer& renderer) {
  std::string error;
  std::uint64_t sequence = 0;
  const std::array watched{config.gpu.asset_root / "source/manifest.json",
                           config.gpu.asset_root / "source/boulder_01_4k.gltf",
                           config.gpu.asset_root / "source/boulder_01.bin", config.shader};
  std::array<fs::file_time_type, 4> timestamps{};
  const auto modified_at = [](const fs::path& path) {
    std::error_code ec;
    return fs::last_write_time(path, ec);
  };
  if (config.watch) {
    // The scan is already loaded. A custom shader may differ from the
    // embedded module, so compile its initial contents on the first frame.
    for (std::size_t i = 0; i < 3; ++i) {
      timestamps[i] = modified_at(watched[i]);
    }
  }
  auto previous = Clock::now();
  double fraction = 0.0;
  for (std::uint64_t frame = 1;; ++frame) {
    const auto prior_count = reload_count;
    if (config.watch) {
      bool asset_changed = false;
      for (std::size_t i = 0; i < watched.size(); ++i) {
        const auto& path = watched[i];
        if (path.empty()) {
          continue;
        }
        const auto stamp = modified_at(path);
        if (timestamps[i] == stamp) {
          continue;
        }
        timestamps[i] = stamp;
        if (i < 3) {
          asset_changed = true;
          continue;
        }
        const auto result = reload_shader(renderer, path);
        if (!result) {
          if (result.exit_code == 4) {
            throw Failure{result};
          }
          error = result.code;
          std::cerr << result.code << " " << result.message << '\n';
          ++shader_rejections;
        } else {
          ++shader_reloads;
          error.clear();
        }
      }
      if (asset_changed && render::has_scan(*world->snapshot())) {
        const auto result = assets::verify(config.gpu.asset_root);
        invalid_source = !result;
        if (!result) {
          if (result.exit_code == 4) {
            throw Failure{result};
          }
          error = result.code;
          std::cerr << result.code << " " << result.message << '\n';
          ++asset_rejections;
        } else {
          error.clear();
        }
      }
      std::error_code ec;
      const auto changed = fs::last_write_time(config.scene, ec);
      if (!ec && changed != modified) {
        modified = changed;
        const auto loaded = update();
        if (!loaded) {
          error = loaded.code;
          ++rejected_reloads;
        } else {
          error.clear();
          ++reload_count;
          fraction = 0.0;
          previous = Clock::now();
        }
      }
    }
    const auto action = editor->poll();
    if (action == Action::next_view) {
      selected = (selected + 1) % cameras.size();
    } else if (action == Action::toggle_shadows) {
      config.shadows = !config.shadows;
    } else if (action == Action::toggle_gtao) {
      config.effects.gtao = !config.effects.gtao;
    } else if (action == Action::play_stop || action == Action::undo || action == Action::redo) {
      const auto* op = action == Action::play_stop ? (world->snapshot()->playing ? "stop" : "play")
                                                   : (action == Action::undo ? "undo" : "redo");
      std::string id;
      do {
        id = "editor-" + std::to_string(++sequence);
      } while (world->has_command(id));
      const auto command = Json{{"schema", 1}, {"op", op}, {"id", id}};
      const auto result = update(command.dump());
      error = result ? "" : result.code;
    }
    const auto snapshot = world->snapshot();
    editor->set_state({snapshot->world_hash, error, selected, snapshot->playing, config.shadows,
                       config.effects.gtao});
    const auto now = Clock::now();
    if (!config.tick && !config.freeze && snapshot->playing) {
      fraction += std::chrono::duration<double>(now - previous).count() * 60.0;
      const auto elapsed = static_cast<std::uint64_t>(fraction);
      require(preview.advance(static_cast<std::uint32_t>(elapsed)));
      motion_tick += elapsed;
      fraction -= static_cast<double>(elapsed);
    }
    previous = now;
    const bool last = action == Action::close || frame == config.frames;
    capture(renderer, selected, last && !config.output.empty());
    if (prior_count != reload_count && prior_count < reload_usage.size()) {
      reload_usage[prior_count] = metrics.vram_used_bytes;
    }
    if (last) {
      return;
    }
  }
}

Json Session::report(const Status& status) const {
  const auto snapshot = world->snapshot();
  const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
  Json objects = Json::object();
  if (snapshot) {
    for (const auto& item : snapshot->placements) {
      objects[item.id] = render::object_id(item);
    }
  }
  Json usage = Json::array();
  for (std::size_t i = 0; i < reload_count && i < reload_usage.size(); ++i) {
    usage.push_back(reload_usage[i]);
  }
  return {
      {"schema", 1},
      {"status", status ? "ok" : "error"},
      {"code", status.code},
      {"exit_code", status.exit_code},
      {"file", config.scene.string()},
      {"pointer", status.pointer},
      {"op_id", status.op_id},
      {"tick", snapshot ? snapshot->tick : 0},
      {"world_hash", snapshot ? snapshot->world_hash : ""},
      {"revision", snapshot ? snapshot->revision : 0U},
      {"playing", snapshot && snapshot->playing},
      {"elapsed_ms", elapsed.count()},
      {"camera_pose", pose(cameras[selected])},
      {"hashes", Json::object()},
      {"object_ids", objects},
      {"ball_id", preview.id},
      {"ball_tick", preview.pose.body.tick},
      {"ball_position_m",
       {preview.pose.body.position.x, preview.pose.body.position.y, preview.pose.body.position.z}},
      {"ball_rotation_xyzw", preview.transform().rotation},
      {"ball_contact", preview.pose.contact},
      {"device", metrics.device},
      {"frame_ms", shots.empty() ? metrics.frame_ms : shots.front().frame_ms},
      {"gpu_ms", shots.empty() ? metrics.gpu_ms : shots.front().gpu_ms},
      {"vram_used_bytes", metrics.vram_used_bytes},
      {"vram_budget_bytes", metrics.vram_budget_bytes},
      {"vram_peak_bytes", metrics.peak_bytes},
      {"allocation_bytes", metrics.allocation_bytes},
      {"vram_cap_bytes", config.gpu.cap_bytes},
      {"budget_checks", metrics.budget_checks},
      {"rejected_bytes", metrics.rejected_bytes},
      {"budget_source", metrics.device.empty()
                            ? "unavailable"
                            : (metrics.memory_budget_ext ? "VK_EXT_memory_budget"
                                                         : "heap_size_75_percent_estimate")},
      {"samples", metrics.samples},
      {"validation_errors", metrics.validation_errors},
      {"validation_warnings", metrics.validation_warnings},
      {"sync_errors", metrics.sync_errors},
      {"validate_sync", metrics.validate_sync},
      {"validation_message_id", metrics.validation_message},
      {"presented_frames", metrics.presented_frames},
      {"scene_reloads", reload_count},
      {"reload_vram_bytes", std::move(usage)},
      {"rejected_reloads", rejected_reloads},
      {"shader_reloads", shader_reloads},
      {"shader_rejections", shader_rejections},
      {"asset_rejections", asset_rejections},
      {"shadows", config.shadows},
      {"gtao", config.effects.gtao},
      {"sky", config.effects.atmosphere},
      {"agx", config.effects.agx},
      {"normal_maps", config.effects.normals},
      {"specular", config.effects.specular},
      {"sun_elevation_deg", config.effects.sun_elevation_deg},
      {"scan", snapshot && render::has_scan(*snapshot)},
      {"displacement_m", motion.tip_displacement_m},
      {"triplanar", config.terrain.triplanar},
      {"wetness", config.terrain.wetness},
      {"water", config.terrain.water},
      {"reflections", config.terrain.reflections},
      {"motion_tick", motion_tick},
      {"benchmark", performance},
      {"changed_moving_pixels", motion.changed_pixels},
      {"motion_sample_ticks", motion.interval_ticks},
      {"tip_displacement_m", snapshot && (preview.has_ball() || render::has_scan(*snapshot))
                                 ? 0.0F
                                 : motion.tip_displacement_m}};
}

struct WindowLifetime {
  Editor* editor;
  ~WindowLifetime() {
    if (editor) {
      editor->close();
    }
  }
};

Json Session::execute(std::span<char*> args) {
  parse(config, args, editor != nullptr);
  {
    const platform::GpuLock lock;
    if (!lock.held()) {
      throw Failure{
          {5, lock.busy() ? "GPU_BUSY" : "LOCK_ERROR", "Cannot acquire GPU lock", {}, {}}};
    }
    if (config.watch) {
      modified = fs::last_write_time(config.scene);
    }
    require(update());
    if (config.views.empty()) {
      const auto terrain = std::ranges::any_of(world->snapshot()->chunks, [](const auto& mesh) {
        return !mesh->water.empty() ||
               std::ranges::any_of(mesh->positions, [](world::Vec3 p) { return p.z != 0; });
      });
      if (preview.has_ball()) {
        config.views = "examples/editor/views.json";
      } else if (terrain) {
        config.views = "examples/terrain/views.json";
      } else {
        config.views = render::has_scan(*world->snapshot()) ? "examples/pbr/views.json"
                                                            : "examples/calibration/views.json";
      }
    }
    cameras = load_cameras(config.views);
    const WindowLifetime window{editor};
    if (editor) {
      require(editor->open());
    }
    render::Renderer renderer;
    require(renderer.start(lock, config.gpu, metrics, editor ? &editor->target() : nullptr));
    if (editor) {
      window_loop(renderer);
    } else if (config.bench) {
      performance = benchmark(
          renderer, metrics,
          {*world->snapshot(), cameras.front(), 0, config.shadows, config.effects, config.terrain},
          config.gpu.validation);
    } else {
      offscreen(renderer);
    }
    require(renderer.shutdown());
  }
  if (shots.empty()) {
    return report({});
  }
  return write_capture(config.output, shots, report({}), start);
}
} // namespace

int run(std::span<char*> args, Editor* editor) noexcept try {
  Session session(editor);
  Status result;
  try {
    const auto data = session.execute(args);
    std::cout << data.dump() << '\n';
    return 0;
  } catch (Failure& error) {
    result = std::move(error.status);
  } catch (const Json::exception&) {
    result = {2, "INVALID_INPUT", "Malformed JSON or invalid fields", {}, {}};
  } catch (const std::bad_alloc&) {
    result = {4, "OUT_OF_MEMORY", {}, {}, {}};
  } catch (const fs::filesystem_error& error) {
    result = {5, "FILE_ERROR", error.what(), {}, {}};
  } catch (...) {
    result = {3, "CAPTURE_FAILED", "Unexpected capture failure", {}, {}};
  }
  std::cerr << result.code << " " << result.message << '\n';
  std::cout << session.report(result).dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
  return result.exit_code;
} catch (...) {
  // Even an allocation failure while formatting the diagnostic must remain machine-readable.
  std::puts(R"({"schema":1,"status":"error","code":"OUT_OF_MEMORY","exit_code":4,"file":"",)"
            R"("pointer":"","op_id":"","tick":0,"world_hash":"","elapsed_ms":0})");
  return 4;
}
} // namespace wind::capture
