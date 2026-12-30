#include "benchmark.hpp"
#include "failure.hpp"
#include "fingerprint.hpp"
#include "output.hpp"
#include "playback.hpp"
#include "reload.hpp"
#include "scan.hpp"
#include "script.hpp"
#include "session.hpp"
#include "staging.hpp"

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
[[noreturn]] void invalid(std::string context) {
  throw Failure{{2, "INVALID_INPUT", std::move(context), {}, {}}};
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

Json ring_json(const placement::MeadowRingStats& stats) {
  return {{"origin_tx", stats.origin_tx},
          {"origin_ty", stats.origin_ty},
          {"tiles_per_axis", stats.tiles_per_axis},
          {"max_instances", stats.max_instances},
          {"active_instances", stats.active_instances},
          {"tiles_built", stats.tiles_built},
          {"tiles_reused", stats.tiles_reused},
          {"ring_shifts", stats.ring_shifts},
          {"fixed_cpu_bytes", stats.fixed_cpu_bytes},
          {"fixed_gpu_instance_bytes", stats.fixed_gpu_instance_bytes}};
}

void apply_preset(Arguments& config, Scene name) {
  config.preset = name;
  config.robot = name != Scene::rapids;
  config.valley = name == Scene::valley || name == Scene::showcase;
  config.terrain.grass = config.robot;
  config.effects.horizon = name != Scene::editor;
  config.gpu.single_sample = true;
  switch (name) {
  case Scene::showcase:
    config.scene = "examples/showcase/scene.json";
    config.rapids = river::falls;
    break;
  case Scene::rapids:
    config.scene = "examples/world/empty.json";
    config.rapids = river::falls;
    break;
  case Scene::valley:
    config.scene = "examples/valley/scene.json";
    config.views = "examples/valley/views.json";
    break;
  case Scene::underwater:
    config.scene = "examples/robot/scene.json";
    config.views = "examples/water/dive.json";
    break;
  case Scene::editor:
    config.scene = fs::exists("runs/editor/scene.json") ? "runs/editor/scene.json"
                                                        : "examples/robot/scene.json";
    config.views = "examples/showcase/meadow.json";
    break;
  default:
    invalid("Unknown editor scene");
  }
}

void parse(Arguments& config, std::span<char*> args, bool editor) {
  std::size_t cursor = 0;
  if (!editor && !args.empty() && std::string_view(args.front()) == "capture") {
    ++cursor;
  }
  const bool explicit_scene =
      cursor < args.size() && !std::string_view(args[cursor]).starts_with("--");
  if (explicit_scene) {
    config.scene = args[cursor++];
  }
  std::set<std::string_view> seen;
  std::optional<std::uint64_t> ring_fade_end_cm;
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
    if (key == "--scene" || key == "--showcase" || (editor && key == "--rapids")) {
      if (explicit_scene || config.preset != Scene::custom) {
        invalid("Choose one scene name or one file");
      }
      const auto name = key == "--scene" ? value() : key.substr(2);
      const auto match = std::ranges::find(scene_names, name);
      if (match == scene_names.end() || match == scene_names.begin() ||
          (!editor && name != "showcase")) {
        invalid("Unknown scene preset");
      }
      config.preset = static_cast<Scene>(match - scene_names.begin());
    } else if (key == "--out") {
      config.output = value();
    } else if (key == "--quality") {
      const auto name = value();
      if (name == "fast") {
        config.gpu.quality = render::Quality::fast;
      } else if (name == "native") {
        config.gpu.quality = render::Quality::native;
      } else if (name == "4k") {
        config.gpu.quality = render::Quality::ultra_hd;
      } else {
        invalid("Expected --quality fast, native or 4k");
      }
      // Unqualified rendercheck retains the three-view calibration preset.
      if (!editor) {
        config.gpu.image_height = 1080;
      }
    } else if (key == "--character") {
      const auto name = value();
      if (name != "robot" && name != "ball") {
        invalid("Expected --character robot or ball");
      }
      config.robot = name == "robot";
    } else if (key == "--movement-spec") {
      config.movement = value();
    } else if (key == "--robot-route" && !editor) {
      config.route = value();
    } else if (key == "--fixed-camera" && editor) {
      config.fixed_camera = true;
    } else if (key == "--hide-robot" && !editor) {
      config.effects.draw_robot = false;
    } else if (key == "--no-robot-lights") {
      config.effects.robot_lights = false;
    } else if (key == "--no-robot-maps") {
      config.effects.robot_maps = false;
    } else if (key == "--views") {
      config.views = value();
    } else if (key == "--inputs") {
      config.inputs = value();
    } else if (key == "--tick") {
      config.tick = number(value(), 4'294'967'295ULL);
    } else if (key == "--sequence" && !editor) {
      config.sequence = number(value(), 600);
      if (config.sequence < 2) {
        invalid("Expected 2..600 sequence frames");
      }
    } else if (key == "--benchmark" && !editor) {
      config.bench = true;
      config.gpu.image_height = 1080;
    } else if (key == "--return-trip" && !editor) {
      config.return_trip = true;
    } else if (key == "--validate") {
      config.gpu.validation = true;
    } else if (key == "--test-sync-hazard" && !editor) {
      config.gpu.test_sync_hazard = true;
    } else if (key == "--max-vram-mb") {
      config.gpu.cap_bytes = number(value(), 4096) * render::mib;
      if (config.gpu.cap_bytes == 0) {
        invalid("VRAM cap must be in [1, 4096] MiB");
      }
    } else if (key == "--ball-mass-kg" || key == "--timber-kg-m3") {
      const bool ball = key == "--ball-mass-kg";
      const auto amount = number(value(), ball ? 1'000'000 : 20'000);
      if (!amount) {
        invalid("Expected a positive mass or density");
      }
      (ball ? config.materials.ball_mass_kg : config.materials.timber_kg_m3) =
          static_cast<float>(amount);
    } else if (key == "--no-taa") {
      config.effects.taa = false;
    } else if (key == "--no-pcss") {
      config.effects.pcss = false;
    } else if (key == "--no-csm") {
      config.effects.csm = false;
    } else if (key == "--no-contact-shadows") {
      config.effects.contacts = false;
    } else if (key == "--horizon") {
      config.effects.horizon = true;
    } else if (key == "--valley") {
      config.valley = true;
      config.effects.horizon = true;
    } else if (key == "--no-hiz") {
      config.effects.hiz = false;
    } else if (key == "--no-meshlets") {
      config.effects.meshlets = false;
    } else if (key == "--meshlet-debug") {
      config.effects.meshlet_debug = true;
    } else if (key == "--film" && !editor) {
      config.film = true;
    } else if (key == "--dive" && !editor) {
      config.dive = true;
    } else if (key == "--no-fog") {
      config.effects.fog = false;
    } else if (key == "--no-clouds") {
      config.effects.clouds = false;
    } else if (key == "--no-bloom") {
      config.effects.bloom = false;
    } else if (key == "--no-auto-exposure") {
      config.effects.auto_exposure = false;
    } else if (key == "--no-gi") {
      config.effects.gi = false;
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
    } else if (key == "--sun-deg" || (!editor && key == "--orbit-sun-to")) {
      const auto degrees = number(value(), 89);
      if (degrees == 0) {
        invalid("Expected solar elevation of 1..89 degrees");
      }
      if (key == "--orbit-sun-to") {
        config.orbit_sun = static_cast<float>(degrees);
      } else {
        config.effects.sun_elevation_deg = static_cast<float>(degrees);
      }
    } else if (key == "--live-asset") {
      config.asset = value();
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
    } else if (key == "--no-refraction") {
      config.terrain.refraction = false;
    } else if (key == "--no-absorption") {
      config.terrain.absorption = false;
    } else if (key == "--no-caustics") {
      config.terrain.caustics = false;
    } else if (key == "--no-meniscus") {
      config.terrain.meniscus = false;
    } else if (key == "--single-sample" && !editor) {
      config.gpu.single_sample = true;
    } else if (key == "--water-probe") {
      config.terrain.water_probe = true;
    } else if (key == "--no-water") {
      config.terrain.water = false;
    } else if (key == "--no-path") {
      config.terrain.paths = false;
    } else if (key == "--no-crossings") {
      config.terrain.crossings = false;
    } else if (key == "--no-bridge") {
      config.terrain.bridges = false;
    } else if (key == "--no-bending") {
      config.terrain.bending = false;
    } else if (key == "--grass" || key == "--direct-grass" || key == "--grass-ring") {
      if (config.terrain.grass) {
        invalid("Select only one grass draw path");
      }
      config.terrain.grass = true;
      config.terrain.direct_grass = key == "--direct-grass";
      if (key == "--grass-ring") {
        config.materials.grass_ring = placement::MeadowRingConfig{
            .tile_size_m = 4.0F,
            .tiles_per_axis = 8,
            .strata_per_tile = 21,
            .hysteresis_m = 0.5F,
            .fade_start_m = 9.5F,
            .fade_end_m = 13.0F,
            .scatter = {.path_margin_mm = 290},
        };
      }
    } else if (key == "--grass-ring-fade-end-cm" && !editor) {
      ring_fade_end_cm = number(value(), 65535);
    } else if (key == "--no-contact-waves") {
      config.contact_waves = false;
    } else if (key == "--no-wind") {
      config.terrain.wind = false;
    } else if (key == "--no-wind-shelter") {
      config.terrain.wind_shelter = false;
    } else if (key == "--wind-probes" && !editor) {
      config.wind_probes_file = value();
    } else if (key == "--no-tracks") {
      config.terrain.tracks = false;
    } else if (key == "--no-transmission") {
      config.terrain.transmission = false;
    } else if (key == "--verify-motion" && !editor) {
      config.verify_motion = true;
    } else if (key == "--no-motion") {
      config.freeze = true;
    } else if (key == "--headless") {
      config.headless = editor; // rendercheck is always offscreen.
    } else if (key == "--script" && editor) {
      config.script = value();
    } else if (key == "--video" && editor) {
      config.video = value();
    } else if (key == "--ipc" && editor) {
      config.ipc = value();
    } else if (key == "--height" && editor) {
      const auto rows = number(value(), 1080);
      if (rows != 540 && rows != 720 && rows != 1080) {
        invalid("Expected 540, 720 or 1080 rows");
      }
      config.gpu.image_height = static_cast<std::uint32_t>(rows);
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
  if (ring_fade_end_cm) {
    if (!config.materials.grass_ring) {
      invalid("--grass-ring-fade-end-cm requires --grass-ring");
    }
    config.materials.grass_ring->fade_end_m = static_cast<float>(*ring_fade_end_cm) * 0.01F;
  }
  if (config.headless) {
    if (config.script.empty() || config.output.empty() || config.frames || !config.inputs.empty()) {
      invalid("Use --headless --script FILE --out DIR without --frames or --inputs");
    }
    if (!explicit_scene) {
      config.scene = "examples/editor/scene.json";
    }
    if (!config.video.empty()) {
      const auto root = fs::absolute(config.output).lexically_normal();
      const auto video = fs::absolute(config.video).lexically_normal();
      const auto relative = video.lexically_relative(root);
      if (video.extension() != ".mp4" || fs::exists(video) || video == root ||
          (relative.has_parent_path() && *relative.begin() != "..")) {
        invalid("Use a fresh .mp4 directly in the output directory or outside it");
      }
    }
  } else if (!config.script.empty() || !config.video.empty()) {
    invalid("--script and --video require --headless");
  }
  if (editor && config.frames == 0 && config.output.empty() && config.inputs.empty()) {
    config.watch = true;
    // Keep the documented calibration default for script-driven frame captures.
    if (!explicit_scene) {
      config.scene = "examples/editor/scene.json";
      if (!seen.contains("--height")) {
        config.gpu.image_height = 720;
      }
    }
  }
  if (config.robot && !explicit_scene) {
    config.scene = "examples/robot/scene.json";
  }
  if (config.valley) {
    if (!explicit_scene) {
      config.scene = "examples/valley/scene.json";
    }
    if (!editor && config.views.empty()) {
      config.views = config.film ? "examples/valley/film.json" : "examples/valley/views.json";
    }
    if ((config.bench || config.verify_motion) && config.inputs.empty() && !explicit_scene) {
      config.tick = config.tick.value_or(0);
      config.inputs = "examples/valley/play.json";
    }
  } else if (config.preset != Scene::showcase && config.preset != Scene::valley &&
             (!config.effects.hiz || !config.effects.meshlets || config.effects.meshlet_debug)) {
    invalid("Meshlet diagnostics require --valley");
  }
  if (editor && !explicit_scene && !config.valley && config.preset == Scene::custom &&
      !seen.contains("--character") && !config.frames && config.inputs.empty() &&
      (config.headless || config.output.empty())) {
    config.preset = Scene::showcase;
  }
  if (config.preset != Scene::custom) {
    if (config.valley || !config.inputs.empty() || !config.route.empty() || config.sequence ||
        config.verify_motion || !config.shader.empty() || !config.asset.empty() ||
        seen.contains("--watch") || seen.contains("--character") || config.return_trip) {
      invalid("Use either a gallery preset or a custom scene configuration");
    }
    const auto views = config.views;
    config.watch = false;
    if (config.preset == Scene::rapids && config.terrain.grass) {
      invalid("Select Showcase for a river with grass");
    }
    apply_preset(config, config.preset);
    config.effects.horizon |= seen.contains("--horizon");
    if (!views.empty()) {
      config.views = views;
    }
    if (!seen.contains("--height")) {
      config.gpu.image_height = 1080;
    }
  }
  if (config.preset != Scene::custom && config.tick.value_or(0) > 36000) {
    invalid("Preset tick exceeds ten minutes");
  }
  if (config.dive) {
    if (config.valley || config.sequence != 480 || config.orbit_sun) {
      invalid("Dive requires --sequence 480 without a valley or solar orbit");
    }
    if (config.views.empty()) {
      config.views = "examples/water/dive.json";
    }
  } else if (config.film && (!config.valley || !config.sequence || config.orbit_sun)) {
    invalid("Film requires --valley or --dive and --sequence without a solar orbit");
  }
  if ((!config.effects.draw_robot && (config.bench || config.verify_motion)) ||
      (!config.robot && (!config.effects.robot_maps || !config.effects.robot_lights ||
                         !config.effects.draw_robot))) {
    invalid("Robot controls require a matching visible workload");
  }
  if (!config.robot && (!config.route.empty() || !config.movement.empty())) {
    invalid("Movement inputs require --character robot");
  }
  if (config.robot && (config.materials.ball_mass_kg > 0 || (config.bench && config.route.empty() &&
                                                             config.preset != Scene::showcase))) {
    invalid("Robot benchmarks need --robot-route and use the character mass");
  }
  if (!config.shader.empty() && !config.watch) {
    invalid("Shader reload requires --watch");
  }
  if (!config.inputs.empty() && (!config.tick || config.watch)) {
    invalid("Replay requires --tick and a fixed scene");
  }
  if (editor && !config.headless && !config.watch && !config.output.empty() && config.frames == 0) {
    config.frames = 1;
  }
  if (config.bench && config.gpu.quality != render::Quality::native) {
    invalid("Benchmark requires native quality");
  }
  if (config.orbit_sun && !config.sequence) {
    invalid("Solar orbit requires --sequence");
  }
  if (config.sequence && (config.bench || config.verify_motion || config.views.empty() ||
                          config.terrain.water_probe || config.freeze)) {
    invalid("Sequence requires --views without benchmark, probes or motion overrides");
  }
  if (!editor && !config.sequence && !config.bench) {
    config.effects.taa = false; // Independent stills, including the motion control.
  }
  if (config.return_trip && !config.bench) {
    invalid("Return trip requires a benchmark");
  }
  if (config.bench &&
      (!config.contact_waves || seen.contains("--single-sample") || config.terrain.water_probe)) {
    invalid("Probe readback and forced single sampling are capture controls");
  }
  // Both Hi-Z and its unculled control read the same single-sample depth.
  config.gpu.single_sample |= config.valley;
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

Json read_config(const fs::path& path, const char* missing) {
  if (!fs::is_regular_file(path)) {
    throw Failure{{5, missing, "Cannot read capture configuration", {}, {}}};
  }
  const auto size = fs::file_size(path);
  if (size > 65536) {
    invalid("Oversized capture configuration");
  }
  std::ifstream input(path, std::ios::binary);
  std::string bytes(static_cast<std::size_t>(size), '\0');
  if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) ||
      input.peek() != std::char_traits<char>::eof() || input.bad()) {
    throw Failure{{5, missing, "Unreadable or changing capture configuration", {}, {}}};
  }
  if (bytes.find('\0') != std::string::npos) {
    invalid("Unexpected NUL in capture configuration");
  }
  std::vector<std::set<std::string>> keys;
  const auto check_keys = [&](int depth, Json::parse_event_t event, const Json& value) {
    if (depth > 8) {
      invalid("Excessive capture configuration nesting");
    }
    if (event == Json::parse_event_t::object_start) {
      keys.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      keys.pop_back();
    } else if (event == Json::parse_event_t::key &&
               !keys.back().insert(value.get<std::string>()).second) {
      invalid("Duplicate capture configuration field");
    }
    return true;
  };
  return Json::parse(bytes, check_keys);
}

std::vector<render::RiverRock> load_cliffs(const fs::path& path) {
  const auto data = read_config(path, "MISSING_CLIFFS");
  const auto& rows = data.at("cliffs");
  if (data.size() != 2 || camera_integer(data.at("schema"), 1, 1) != 1 || !rows.is_array() ||
      rows.empty() || rows.size() > 256) {
    invalid("Expected 1..256 valley scans");
  }
  std::vector<render::RiverRock> cliffs;
  const auto scans = std::span(render::river_materials).first<6>();
  for (const auto& row : rows) {
    const auto id = row.at("scan").get<std::string>();
    auto it = std::ranges::find(scans, id);
    const auto& finishes = render::cliff_finishes;
    const auto finish = std::ranges::find(finishes, row.at("finish").get<std::string>());
    if (it == scans.end() || finish == finishes.end() || row.size() != 5) {
      invalid("Unknown valley scan or field");
    }
    const auto scale = camera_integer(row.at("scale_milli"), 1, 100000);
    const auto yaw = camera_integer(row.at("yaw_deg"), -360, 360);
    cliffs.push_back({static_cast<unsigned>(it - scans.begin()), 0, vector_mm(row.at("center_mm")),
                      static_cast<float>(scale) * .001F,
                      static_cast<float>(yaw) * (std::numbers::pi_v<float> / 180.F),
                      static_cast<unsigned>(finish - finishes.begin())});
  }
  return cliffs;
}

Cameras load_cameras(const fs::path& path) {
  const auto data = read_config(path, "MISSING_VIEWS");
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

// Three calibrated poses. Keep the same renderer and 60 Hz simulation through
// both crossings. The shorter film pause leaves more time for the ascent.
render::Camera dive_camera(const Cameras& poses, std::uint64_t frame, bool film) {
  constexpr std::array<unsigned, 7> path{0, 1, 1, 2, 2, 1, 0};
  const auto times = film ? std::array{0U, 102U, 137U, 265U, 287U, 397U, 479U}
                          : std::array{0U, 60U, 299U, 367U, 381U, 438U, 479U};
  std::size_t k = 0;
  while (frame > times[k + 1]) {
    ++k;
  }
  const float t =
      static_cast<float>(frame - times[k]) / static_cast<float>(times[k + 1] - times[k]);
  const auto mix = [f = t * t * (3 - 2 * t)](world::Vec3 a, world::Vec3 b) {
    return world::Vec3{std::lerp(a.x, b.x, f), std::lerp(a.y, b.y, f), std::lerp(a.z, b.z, f)};
  };
  const auto& a = poses[path[k]];
  const auto& b = poses[path[k + 1]];
  return {mix(a.eye, b.eye), mix(a.target, b.target), a.vertical_fov_deg, a.metric_grid};
}

void dive_sample(Json& row, const render::Readback& image, bool taa) {
  const auto pixels = std::span(image.rgba);
  row["rgba_sha256"] =
      assets::digest({reinterpret_cast<const char*>(pixels.data()), pixels.size_bytes()});
  row["water_pixels"] = std::ranges::count(image.ids, render::water_id);
  if (!image.water_level_m || (taa && image.taa_classes.size() != pixels.size())) {
    throw Failure{{3, "MISSING_DIVE_DATA", "Missing local water level or TAA classes", {}, {}}};
  }
  if (!taa) {
    return;
  }
  // Count every GPU decision before reducing the image. With no camera roll
  // a planar interface predicts the same medium for every column of a row.
  std::vector<unsigned> wet(image.rows);
  unsigned accepted = 0, guarded = 0, submerged = 0;
  for (std::size_t y = 0; y < image.rows; ++y) {
    for (const auto tags : std::span(image.taa_classes).subspan(y * image.cols, image.cols)) {
      accepted += (tags >> 6U) & 1U;
      wet[y] += (tags >> 7U) & 1U;
      guarded += (tags >> 8U) & 1U;
      submerged += (tags >> 9U) & 1U;
    }
  }
  row["wet_per_row"] = std::move(wet);
  row["accepted_pixels"] = accepted;
  row["guarded_pixels"] = guarded;
  row["submerged_pixels"] = submerged;
}

} // namespace

void Session::prepare_scene() {
  if (config.valley) {
    cliffs = load_cliffs(config.preset == Scene::showcase ? "examples/showcase/cliffs.json"
                                                          : "examples/valley/cliffs.json");
  }
  if (config.rapids.falls) {
    reach = std::make_shared<Reach>(true, true, false, 0, false, false, true,
                                    config.preset == Scene::showcase);
  }
  // Populate compact rock wind-shelter obstacles matching verified RockProxy bounds.
  config.materials.wind_obstacles.clear();
  constexpr std::array<std::array<float, 2>, 6> rock_extents{{
      {0.78F, 0.50F},  // boulder_01
      {1.37F, 0.74F},  // namaqualand_boulder_03
      {1.26F, 0.95F},  // namaqualand_boulder_04
      {0.47F, 0.33F},  // namaqualand_boulder_06
      {0.12F, 0.072F}, // rock_07
      {0.055F, 0.017F} // rock_09
  }};
  const auto append_obstacles = [&](std::span<const render::RiverRock> list) {
    for (const auto& rock : list) {
      if (rock.layer < rock_extents.size()) {
        const auto ext = rock_extents[rock.layer];
        config.materials.wind_obstacles.push_back(
            {rock.center, ext[0] * rock.scale, ext[1] * rock.scale});
      }
    }
  };
  append_obstacles(cliffs);
  if (reach) {
    append_obstacles(reach->scans);
  }
  if (!config.wind_probes_file.empty()) {
    const auto data = read_config(config.wind_probes_file, "MISSING_WIND_PROBES");
    const auto& pts = data.at("probes");
    if (data.size() != 2 || camera_integer(data.at("schema"), 1, 1) != 1 || !pts.is_array() ||
        pts.empty() || pts.size() > 16) {
      invalid("Expected 1..16 wind probe points");
    }
    wind_probes.clear();
    wind_probes.reserve(pts.size());
    for (const auto& pt : pts) {
      wind_probes.push_back(vector_mm(pt));
    }
  }
  if (config.robot) {
    require(configure_robot());
  }
  require(load_scene());
  if (reach && config.views.empty()) {
    cameras =
        config.preset == Scene::showcase
            ? Cameras{render::Camera{{6.18F, .72F, .45F}, {.1F, .49F, -.8F}, 65}, river::travel(0),
                      render::Camera{{2.56F, .12F, -4.11F}, {2.33F, .12F, -1.2F}, 110}}
            : Cameras{river::vista, river::travel(0),
                      render::Camera{{2.12F, .12F, -3.18F}, {1.61F, .12F, -.6F}, 108}};
    presets = cameras;
    config.custom_views = true;
    return;
  }
  if (editor) {
    config.presets = config.scene.string() + ".views.json";
    if (config.views.empty() && fs::is_regular_file(config.presets)) {
      config.views = config.presets;
    }
    if (config.views.empty() && config.valley) {
      config.views = "examples/valley/views.json";
    }
  }
  config.custom_views = !config.views.empty();
  if (config.views.empty()) {
    const auto terrain = std::ranges::any_of(world->snapshot()->chunks, [](const auto& mesh) {
      return !mesh->water.empty() ||
             std::ranges::any_of(mesh->positions, [](world::Vec3 p) { return p.z != 0; });
    });
    if (std::ranges::any_of(world->snapshot()->placements,
                            [](const auto& p) { return p.prefab == "timber-bridge"; })) {
      config.views = "examples/bridge/views.json";
    } else if (preview.has_actor()) {
      config.views = "examples/editor/views.json";
    } else if (terrain) {
      config.views = "examples/terrain/views.json";
    } else {
      config.views = render::has_scan(*world->snapshot()) ? "examples/pbr/views.json"
                                                          : "examples/calibration/views.json";
    }
  }
  cameras = load_cameras(config.views);
  if (config.bench && config.valley &&
      cameras.front().vertical_fov_deg != cameras[1].vertical_fov_deg) {
    invalid("Valley benchmark endpoints must use the same field of view");
  }
  presets = cameras;
  if (preview.robot() && !config.custom_views) {
    focus_robot();
  }
  if (config.materials.grass_ring) {
    config.materials.grass_ring_eye = cameras[0].eye;
    require(preview.update_grass_camera(cameras[0].eye));
  }
}

Status Session::switch_scene(Scene name) try {
  if (dirty || paused || brush || config.preset == Scene::custom || name == Scene::custom) {
    return {2, "SCENE_BUSY", "Finish editing and save before changing scenes", {}, {}};
  }
  // Stage all fallible input, mesh, placement and simulation work before
  // releasing the previous document. Keep the editor, script and IPC endpoint.
  Session next(editor);
  next.config.gpu = config.gpu;
  apply_preset(next.config, name);
  next.prepare_scene();
  config.scene = std::move(next.config.scene);
  config.views = std::move(next.config.views);
  config.presets = std::move(next.config.presets);
  config.custom_views = next.config.custom_views;
  config.valley = next.config.valley;
  config.preset = name;
  config.robot = next.config.robot;
  config.materials = std::move(next.config.materials);
  config.effects = next.config.effects;
  config.shadows = next.config.shadows;
  config.terrain = next.config.terrain;
  config.rapids = next.config.rapids;
  config.contact_waves = next.config.contact_waves;
  world = std::move(next.world);
  preview = std::move(next.preview);
  reach = std::move(next.reach);
  cliffs = std::move(next.cliffs);
  cameras = presets = next.cameras;
  selected = 0;
  draft.reset();
  prior_view.reset();
  draft_preview = {};
  brush_preview = {};
  held.fill(false);
  errors.fill({});
  motion_tick = 0;
  last_command.clear();
  file_state = std::move(next.file_state);
  next_id = std::move(next.next_id);
  sequence = next.sequence;
  ++generation;
  return {};
} catch (const Failure& error) {
  return error.status;
} catch (const Json::exception&) {
  return {2, "INVALID_INPUT", "Malformed gallery scene", {}, {}};
}

void Session::capture(render::Renderer& renderer, std::size_t view, Capture mode,
                      float exposure_dt_s) {
  const auto snapshot = brush ? brush : visible_scene();
  const bool display = mode == Capture::display || mode == Capture::warmup;
  // A frozen background or rendercheck shot excludes the cursor. A scripted
  // editor frame keeps it even when the script also requests depth and IDs.
  const bool show_tool = mode == Capture::editor_planes || mode == Capture::display;
  const auto tool =
      editor && show_tool && !snapshot->playing ? editor->footprint() : render::Footprint{};
  auto& active = brush ? brush_preview : preview;
  if (active.grass_ring_stats()) {
    require(active.update_grass_camera(cameras[view].eye));
  }
  render::Frame frame{*snapshot,           cameras[view],  motion_tick,
                      config.shadows,      config.effects, config.terrain,
                      active.transform(),  model,          tool,
                      active.layout.get(), active.deck(),  active.meadow(),
                      active.robot_frame()};
  frame.waves = config.contact_waves && (config.preset == Scene::custom || snapshot->playing)
                    ? active.waves()
                    : nullptr;
  frame.cliffs = cliffs;
  frame.wind_probes = wind_probes;
  const auto seed = reach ? reach->water.read() : nature::OverwashView{};
  if (reach && config.terrain.water) {
    reach->bind(frame, seed, config.rapids);
    frame.water_audit = !display;
  }
  if (config.preset != Scene::custom && !display) {
    frame.terrain.water_probe = true;
  }
  frame.exposure_dt_s = exposure_dt_s;
  frame.warmup = mode == Capture::warmup;
  frame.effects.taa &=
      config.sequence || ((show_tool || frame.warmup) && !config.freeze && !config.tick);
  brush_visible = tool.tool != render::BrushTool::off;
  if (display) {
    require(renderer.draw(frame));
    return;
  }
  auto& shot = shots.emplace_back();
  shot.camera = frame.camera;
  // The software pause compositor consumes a fixed-size source even after resize.
  frame.freeze_at_preset = mode == Capture::freeze;
  require(renderer.draw(frame, &shot.image, !config.output.empty()));
  shot.frame_ms = metrics.frame_ms;
  shot.gpu_ms = metrics.gpu_ms;
  shot.visible_draws = metrics.visible_draws;
  shot.meshlets = metrics.meshlets;
}

void Session::prime_river(render::Renderer& renderer, std::uint64_t ticks) {
  for (motion_tick = 0; motion_tick < ticks; ++motion_tick) {
    capture(renderer, 0, editor ? Capture::warmup : Capture::display, 1.F / 60);
  }
}

void Session::offscreen(render::Renderer& renderer) {
  if (reach && config.terrain.water) {
    prime_river(renderer, config.tick.value_or(120));
  }
  shots.reserve(cameras.size());
  for (std::size_t i = 0; i < cameras.size(); ++i) {
    capture(renderer, i, Capture::scene, 0.F);
  }
  if (config.verify_motion) {
    const auto snapshot = world->snapshot();
    const std::uint64_t interval = preview.has_actor() ? 30 : 3;
    const auto advanced = motion_tick + (snapshot->playing && !config.freeze ? interval : 0);
    Playback moved;
    require(moved.load(*snapshot, advanced, config.terrain, config.materials));
    render::Readback next;
    render::Frame next_frame{*snapshot,          cameras.front(), advanced,
                             config.shadows,     config.effects,  config.terrain,
                             moved.transform(),  model,           {},
                             moved.layout.get(), moved.deck(),    moved.meadow(),
                             moved.robot_frame()};
    next_frame.waves = config.contact_waves ? moved.waves() : nullptr;
    next_frame.cliffs = cliffs;
    next_frame.exposure_dt_s = 0.F;
    require(renderer.draw(next_frame, &next));
    const auto ticks = advanced - motion_tick;
    const auto a = preview.pose.body.position;
    const auto b = moved.pose.body.position;
    const auto displacement =
        preview.has_actor() ? std::hypot(b.x - a.x, b.y - a.y, b.z - a.z)
        : render::has_scan(*snapshot)
            ? std::abs(render::sphere_travel(advanced) - render::sphere_travel(motion_tick))
            : 2.0F * render::blade_radius *
                  std::abs(std::sin(std::numbers::pi_v<float> * static_cast<float>(ticks) /
                                    static_cast<float>(render::revolution_ticks)));
    motion = compare(shots.front().image, next, ticks, displacement, preview.id);
  }
}

Json Session::report(const Status& status) const {
  const auto snapshot = design();
  const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
  const auto cursor = editor ? editor->cursor() : Cursor{};
  const auto coordinates = [](world::Vec3 v) { return Json::array({v.x, v.y, v.z}); };
  Json objects = Json::object();
  Json bridges = Json::array();
  if (snapshot) {
    for (const auto& item : snapshot->placements) {
      objects[item.id] =
          preview.robot() && item.prefab == "jolt-ball" ? preview.id : render::object_id(item);
      if (item.prefab == "timber-bridge") {
        Json deck{
            {"id", item.id}, {"weak_index", placement::weak_plank}, {"planks", Json::array()}};
        constexpr auto count = placement::BridgeAssembly::plank_count;
        for (std::size_t i = 0; i < count; ++i) {
          auto id = render::plank_id(item, i);
          Json beam;
          if (!preview.planks().empty()) {
            const auto& plank = preview.planks()[bridges.size() * count + i];
            const auto p = plank.body.position;
            const auto q = plank.rotation;
            if (plank.fracture_tick != 0) {
              id |= render::moving_bit;
            }
            beam = {{"position_m", {p.x, p.y, p.z}},
                    {"rotation_xyzw", {q.x, q.y, q.z, q.w}},
                    {"deflection_m", plank.deflection_m},
                    {"stress_pa", plank.stress_pa},
                    {"impulse_ns", plank.impulse_ns},
                    {"fracture_tick", plank.fracture_tick},
                    {"fracture_impulse_ns", plank.fracture_impulse_ns}};
          }
          beam["id"] = id;
          deck["planks"].push_back(std::move(beam));
        }
        bridges.push_back(std::move(deck));
      }
    }
  }
  Json waypoint;
  if (preview.at_300) {
    const auto& p = preview.at_300->body.position;
    waypoint = Json::array({p.x, p.y, p.z});
  }
  Json usage = Json::array();
  for (std::size_t i = 0; i < reload_count && i < reload_usage.size(); ++i) {
    usage.push_back(reload_usage[i]);
  }
  Json result{
      {"schema", 1},
      {"status", status ? "ok" : "error"},
      {"code", status.code},
      {"exit_code", status.exit_code},
      {"file", config.scene.string()},
      {"pointer", status.pointer},
      {"op_id", status.op_id},
      {"tick", snapshot ? snapshot->tick : 0},
      {"world_hash", snapshot ? snapshot->world_hash : ""},
      {"ball_mass_kg_override", config.materials.ball_mass_kg},
      {"timber_kg_m3", config.materials.timber_kg_m3},
      {"revision", snapshot ? snapshot->revision : 0U},
      {"generation", generation},
      {"playing", world->snapshot() && (world->snapshot()->playing || (reach && config.bench))},
      {"gpu_paused", paused},
      {"gpu_pauses", pause_count},
      {"gpu_resumes", resume_count},
      {"busy_resumes", busy_resumes},
      {"preview_cycles", transitions},
      {"ipc_changes", ipc_changes},
      {"ipc_conflicts", ipc_conflicts},
      {"last_command", last_command},
      {"repro", repro_path},
      {"brush_preview", brush != nullptr},
      {"brush_visible", brush_visible},
      {"cursor",
       {{"tool", cursor.tool},
        {"result", cursor.result},
        {"foot_m", coordinates(cursor.foot_m)},
        {"end_m", coordinates(cursor.end_m)},
        {"center_m", coordinates(cursor.center_m)},
        {"clipped", cursor.clipped}}},
      {"path_id", render::path_id},
      {"crossing_id", render::crossing_id},
      {"path_count", preview.layout ? preview.layout->paths.size() : 0},
      {"crossing_count", preview.layout ? preview.layout->crossings.size() : 0},
      {"bridges", std::move(bridges)},
      {"fractures", preview.fractures},
      {"bend_mm", preview.bend_mm},
      {"ball_at_300_m", waypoint},
      {"diagnostic", diagnostic},
      {"dirty", dirty},
      {"close_pending", closing},
      {"elapsed_ms", elapsed.count()},
      {"camera_pose", pose(cameras[selected], config.far_clip())},
      {"hashes", Json::object()},
      {"object_ids", objects},
      {"character", preview.robot() ? "robot" : "ball"},
      {"robot", robot_report()},
      {"ball_id", preview.has_ball() ? preview.id : 0U},
      {"ball_tick", preview.robot() ? 0 : preview.pose.body.tick},
      {"ball_position_m",
       preview.robot() ? Json(nullptr) : coordinates(preview.pose.body.position)},
      {"ball_rotation_xyzw", preview.robot() ? Json(nullptr) : Json(preview.transform().rotation)},
      {"ball_contact", preview.has_ball() && preview.pose.contact},
      {"device", metrics.device},
      {"quality", config.gpu.quality == render::Quality::fast     ? "fast"
                  : config.gpu.quality == render::Quality::native ? "native"
                                                                  : "4k"},
      {"render_width", metrics.render_width},
      {"render_height", metrics.render_height},
      {"peak_in_flight", metrics.peak_in_flight},
      {"completed_frames", metrics.completed_frames},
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
      {"shadow_edge", metrics.shadow_edge},
      {"validation_errors", metrics.validation_errors},
      {"validation_warnings", metrics.validation_warnings},
      {"sync_errors", metrics.sync_errors},
      {"validate_sync", metrics.validate_sync},
      {"validation_message_id", metrics.validation_message},
      {"presented_frames", metrics.presented_frames},
      {"render_target", !editor           ? "scene"
                        : config.headless ? "offscreen"
                                          : "swapchain"},
      {"scene_reloads", reload_count},
      {"reload_vram_bytes", std::move(usage)},
      {"rejected_reloads", rejected_reloads},
      {"shader_reloads", shader_reloads},
      {"shader_rejections", shader_rejections},
      {"asset_rejections", asset_rejections},
      {"asset_reloads", asset_reloads},
      {"asset_sha256", model ? model->manifest_hash : ""},
      {"model_sha256", model ? model->mesh_hash : ""},
      {"texture_sha256", model ? model->texture_hash : ""},
      {"model_corners", model ? model->vertices.size() : 0U},
      {"shadows", config.shadows},
      {"gtao", config.effects.gtao},
      {"gi", config.effects.gi},
      {"horizon", config.effects.horizon},
      {"fog", config.effects.fog},
      {"clouds", config.effects.fog && config.effects.clouds},
      {"bloom", config.effects.bloom},
      {"auto_exposure", config.effects.auto_exposure},
      {"shadow_cascades", config.shadows ? (config.effects.csm ? 3 : 1) : 0},
      {"contact_shadows", config.shadows && config.effects.contacts},
      {"pcss", config.shadows && config.effects.csm && config.effects.pcss},
      {"taa", config.effects.taa},
      {"taa_frames", metrics.taa_frames},
      {"taa_resets", metrics.taa_resets},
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
      {"refraction", config.terrain.refraction},
      {"absorption", config.terrain.absorption},
      {"caustics", config.terrain.caustics},
      {"meniscus", config.terrain.meniscus},
      {"water_probe", config.terrain.water_probe},
      {"contact_waves", config.contact_waves},
      {"paths", config.terrain.paths},
      {"crossings", config.terrain.crossings},
      {"draw_bridges", config.terrain.bridges},
      {"bending", config.terrain.bending},
      {"grass", grass_counts(metrics.grass)},
      {"grass_id", render::grass_id},
      {"grass_path", !config.terrain.grass         ? "off"
                     : config.terrain.direct_grass ? "direct"
                     : preview.grass_ring_stats()  ? "ring"
                                                   : "indirect"},
      {"wind", config.terrain.wind},
      {"wind_shelter", config.terrain.wind_shelter},
      {"tracks", config.terrain.tracks},
      {"transmission", config.terrain.transmission},
      {"motion_tick", motion_tick},
      {"benchmark", performance},
      {"changed_moving_pixels", motion.changed_pixels},
      {"motion_sample_ticks", motion.interval_ticks},
      {"tip_displacement_m", snapshot && (preview.has_actor() || render::has_scan(*snapshot))
                                 ? 0.0F
                                 : motion.tip_displacement_m}};
  if (const auto ring = preview.grass_ring_stats()) {
    result["meadow_ring"] = ring_json(*ring);
  }
  if (config.preset != Scene::custom) {
    result["scene_name"] = scene_names.at(static_cast<unsigned>(config.preset));
    if (counter && editor) {
      result["editor_heap"] = {{"frames", steady_frames}, {"calls", steady_calls}};
    }
  }
  if (config.valley) {
    result["meshlets_enabled"] = config.effects.meshlets;
    result["hiz_enabled"] = config.effects.meshlets && config.effects.hiz;
    result["meshlet_debug"] = config.effects.meshlet_debug;
    result["meshlets"] = meshlet_counts(metrics.meshlets);
    auto& instances = result["cliffs"] = Json::array();
    for (const auto& rock : cliffs) {
      instances.push_back({{"asset_id", render::river_materials[rock.layer]},
                           {"center_m", coordinates(rock.center)},
                           {"scale", rock.scale},
                           {"finish", render::cliff_finishes.at(rock.finish)},
                           {"yaw_rad", rock.yaw}});
    }
  }
  return result;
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
  std::optional<Script> script;
  if (config.headless) {
    script.emplace(config);
  }
  std::optional<PendingDirectory> series;
  Json samples = Json::array();
  Fingerprint film_hash;
  {
    std::optional<platform::GpuLock> lock(std::in_place);
    if (!lock->held()) {
      throw Failure{
          {5, lock->busy() ? "GPU_BUSY" : "LOCK_ERROR", "Cannot acquire GPU lock", {}, {}}};
    }
    reloads.start(*this);
    if (!config.asset.empty()) {
      auto initial = load_asset(config.asset);
      require(initial.status);
      model = std::move(initial.model);
    }
    prepare_scene();
    const WindowLifetime window{editor};
    if (editor) {
      if (!config.ipc.empty() && !channel.listen(config.ipc)) {
        throw Failure{
            {5, "IPC_BIND", "Use an unused local socket in an existing directory", {}, {}}};
      }
      require(editor->open(config.gpu.image_height, script ? &script->panel_size() : nullptr));
    }
    render::Renderer renderer;
    require(renderer.start(*lock, config.gpu, metrics, editor ? &editor->target() : nullptr));
    if (editor) {
      if (script) {
        script->start();
      }
      window_loop(renderer, lock, script ? &*script : nullptr);
    } else if (config.sequence) {
      series.emplace(config.output);
      const auto from = cameras[0], to = cameras[1];
      const float sun = config.effects.sun_elevation_deg;
      if (from.vertical_fov_deg != to.vertical_fov_deg ||
          (config.dive && cameras[2].vertical_fov_deg != from.vertical_fov_deg)) {
        invalid("Sequence endpoints must use the same field of view");
      }
      std::ofstream film;
      const bool record = config.film || config.dive;
      if (record) {
        film.open(series->path() / "frames.rgba", std::ios::binary);
      }
      for (std::uint64_t i = 0; i < config.sequence; ++i) {
        const auto interpolate = [&](world::Vec3 a, world::Vec3 b) {
          const auto f = static_cast<float>(i) / static_cast<float>(config.sequence - 1);
          return world::Vec3{std::lerp(a.x, b.x, f), std::lerp(a.y, b.y, f),
                             std::lerp(a.z, b.z, f)};
        };
        cameras[0].eye = interpolate(from.eye, to.eye);
        cameras[0].target = interpolate(from.target, to.target);
        if (config.dive) {
          cameras[0] = dive_camera(presets, i, config.film);
        } else if (config.film) {
          // A quadratic dolly around the promontory. View 3 supplies the control point.
          const auto arc = [&](world::Vec3 a, world::Vec3 b, world::Vec3 control) {
            return interpolate(interpolate(a, control), interpolate(control, b));
          };
          cameras[0].eye = arc(from.eye, to.eye, cameras[2].eye);
          cameras[0].target = arc(from.target, to.target, cameras[2].target);
        }
        if (config.orbit_sun) {
          const auto f = static_cast<float>(i) / static_cast<float>(config.sequence - 1);
          const world::Vec3 a{from.eye.x - from.target.x, from.eye.y - from.target.y, 0};
          const world::Vec3 b{to.eye.x - to.target.x, to.eye.y - to.target.y, 0};
          const float angle =
              std::atan2(a.y, a.x) + f * std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y);
          const float radius = std::lerp(std::hypot(a.x, a.y), std::hypot(b.x, b.y), f);
          cameras[0].eye.x = cameras[0].target.x + std::cos(angle) * radius;
          cameras[0].eye.y = cameras[0].target.y + std::sin(angle) * radius;
          config.effects.sun_elevation_deg = std::lerp(sun, *config.orbit_sun, f);
        }
        if (i && world->snapshot()->playing) {
          require(preview.advance(1));
          ++motion_tick;
        }
        std::size_t ring_allocs = 0;
        if (preview.grass_ring_stats()) {
          const auto before_ring = counter ? counter() : 0U;
          require(preview.update_grass_camera(cameras[0].eye));
          ring_allocs = counter ? counter() - before_ring : 0U;
        }
        // A camera move over a paused world still advances the 60 Hz exposure clock.
        capture(renderer, 0, Capture::scene, i ? 1.F / 60.F : 0.F);
        if (record) {
          const auto bytes = std::as_bytes(std::span(shots.back().image.rgba));
          if (!film.write(reinterpret_cast<const char*>(bytes.data()),
                          static_cast<std::streamsize>(bytes.size()))) {
            throw Failure{{5, "WRITE_FAILED", "Film frame", {}, {}}};
          }
          film_hash.update(bytes);
          samples.push_back(film_sample(shots.back(), motion_tick));
          if (config.dive) {
            dive_sample(samples.back(), shots.back().image, config.effects.taa);
          }
        } else {
          const auto folder = series->path() / ("view-" + std::to_string(i));
          samples.push_back(write_sample(folder, shots.back(), motion_tick));
        }
        samples.back()["sun_elevation_deg"] = config.effects.sun_elevation_deg;
        if (const auto ring = preview.grass_ring_stats()) {
          auto info = ring_json(*ring);
          info["update_heap_calls"] = ring_allocs;
          info["vram_used_bytes"] = metrics.vram_used_bytes;
          info["allocation_bytes"] = metrics.allocation_bytes;
          samples.back()["meadow_ring"] = std::move(info);
        }
        shots.clear();
      }
      if (record) {
        film.close();
        if (!film) {
          throw Failure{{5, "WRITE_FAILED", "Film close", {}, {}}};
        }
      }
    } else if (config.bench) {
      const auto snapshot = visible_scene();
      render::Frame frame{*snapshot,      cameras.front(), 0,  config.shadows,
                          config.effects, config.terrain,  {}, model};
      frame.cliffs = cliffs;
      const auto seed = reach ? reach->water.read() : nature::OverwashView{};
      if (reach) {
        reach->bind(frame, seed, config.rapids);
      }
      performance = benchmark(renderer, metrics, frame, config.gpu.validation, counter,
                              config.materials, config.return_trip, cameras[1]);
    } else {
      offscreen(renderer);
    }
    require(renderer.shutdown());
  }
  if (script) {
    auto data = report(script->status());
    script->publish(data);
    if (!script->status()) {
      std::cerr << script->status().code << ' ' << script->status().message << '\n';
    }
    return data;
  }
  if (series) {
    auto data = report({});
    data["views"] = std::move(samples);
    data["hashes"]["binary"] = binary_hash();
    if (config.film || config.dive) {
      data["hashes"]["frames.rgba"] = film_hash.result();
      data["film_fps"] = 60;
    }
    write_report(series->path(), data);
    series->publish(config.output);
    return data;
  }
  if (shots.empty()) {
    return report({});
  }
  return write_capture(config.output, shots, report({}), start);
}

int run(std::span<char*> args, Editor* editor, AllocationCounter counter) noexcept try {
  Session session(editor);
  session.counter = counter;
  Status result;
  try {
    const auto data = session.execute(args);
    std::cout << data.dump() << '\n';
    return data.at("exit_code").get<int>();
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
