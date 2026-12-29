#include "scan.hpp"
#include "script.hpp"
#include "session.hpp"

#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <set>
#include <sys/file.h>
#include <unistd.h>

namespace wind::capture {
namespace {

Status conflict() {
  return {2, "REVISION_CONFLICT", "The draft or scene has changed", "/revision", {}};
}

Status running() {
  return {3, "PLAY_ACTIVE", "Stop the preview before editing the draft", {}, {}};
}

Status invalid_request() {
  return {2, "IPC_PROTOCOL", "Expected one status query or revision-guarded command", {}, {}};
}

struct Directory {
  int fd;
  ~Directory() {
    if (fd >= 0) {
      close(fd);
    }
  }
};

Json camera_file(const Cameras& views) {
  Json data = {{"schema", 1}, {"metric_grid", views.front().metric_grid}, {"views", Json::array()}};
  const auto point = [](world::Vec3 p) {
    return Json::array({std::lround(1000 * p.x), std::lround(1000 * p.y), std::lround(1000 * p.z)});
  };
  for (const auto& view : views) {
    data["views"].push_back({{"eye_mm", point(view.eye)},
                             {"target_mm", point(view.target)},
                             {"vertical_fov_deg", std::lround(view.vertical_fov_deg)}});
  }
  return data;
}

} // namespace

std::shared_ptr<const world::Snapshot> Session::visible_scene() const {
  if (reach) {
    return {reach, &reach->scene};
  }
  return world->snapshot();
}

std::shared_ptr<const world::Snapshot> Session::design() const {
  if (reach) {
    return visible_scene();
  }
  return (draft ? draft : world)->snapshot();
}

void Session::reserve_id() {
  do {
    next_id = "editor-" + std::to_string(++sequence);
  } while (world->has_command(next_id));
}

Status Session::load_scene() {
  auto candidate = std::make_unique<world::World>(*world);
  if (auto result = candidate->load_file(config.scene); !result) {
    return result;
  }
  if (config.preset == Scene::underwater) {
    if (auto result = candidate->apply_file("examples/water/submerged.json"); !result) {
      return result;
    }
  }
  std::string source;
  if (editor) {
    require(candidate->serialize(source));
    if (source == file_state && !invalid_source) {
      // inotify also reports our own atomic save. Do not lose an open
      // gesture, the last command, or the simulation on a semantic no-op.
      return {};
    }
    if (draft || brush || dirty) {
      return conflict();
    }
  }
  if (config.tick) {
    auto replay = config.inputs.empty()
                      ? candidate->replay(R"({"schema":1,"events":[]})", *config.tick)
                      : candidate->replay_file(config.inputs, *config.tick);
    if (!replay) {
      return replay;
    }
  }
  auto scene = candidate->snapshot();
  if (reach) {
    // The scenario owns the command history. Project its supports onto the
    // hydraulic mesh before publishing the shared physics and render scene.
    auto& terrain = reach->scene;
    terrain.playing = config.bench;
    terrain.placements = scene->placements;
    terrain.world_hash += "-" + scene->world_hash;
    for (auto& item : terrain.placements) {
      if (item.prefab == "timber-bridge") {
        for (auto* p : {&item.position, &item.end}) {
          const auto hit = terrain.surface_below({p->x, p->y, 64}, 128);
          if (!hit) {
            return {2, "INVALID_BANKS", "Missing bridge landing", {}, item.id};
          }
          *p = hit->position;
        }
      }
    }
    if (config.terrain.grass) {
      auto bank = std::make_shared<world::Snapshot>(terrain);
      for (std::size_t i = 0; i < 3; ++i) {
        bank->chunks[i].reset();
      }
      config.materials.grass_surface = std::move(bank);
    }
    scene = visible_scene();
  }
  if (auto result = render::validate_placements(*scene, model.get()); !result) {
    return result;
  }
  if (config.watch && render::has_scan(*scene) &&
      (invalid_source || (world->snapshot() && !render::has_scan(*world->snapshot())))) {
    if (auto status = assets::verify(config.gpu.asset_root); !status) {
      return status;
    }
  }
  Playback next;
  const auto seek = config.freeze ? 0 : scene->playing_ticks;
  if (auto status = next.load(*scene, seek, config.terrain, config.materials); !status) {
    return status;
  }
  if (editor && !file_state.empty() && scene->revision <= world->snapshot()->revision) {
    // A replacement history can reuse a previously observed command count.
    // Invalidate all IPC compare-and-set tokens from the earlier history.
    ++generation;
  }
  preview = std::move(next);
  motion_tick = seek;
  world.swap(candidate);
  file_state = std::move(source);
  last_command.clear();
  if (editor) {
    reserve_id();
  }
  return {};
}

Status Session::save() {
  if (draft || brush) {
    return conflict();
  }
  if (config.preset != Scene::custom && config.preset != Scene::editor) {
    return {2, "READ_ONLY", "Select the meadow to edit terrain", {}, {}};
  }
  // Serialize against the same directory lock as worldctl, including the
  // source check. A same-count external rewrite is a conflict too.
  const fs::path destination =
      config.preset == Scene::editor ? "runs/editor/scene.json" : config.scene;
  const auto parent = destination.has_parent_path() ? destination.parent_path() : ".";
  if (config.preset == Scene::editor) {
    fs::create_directories(parent);
  }
  const Directory directory{open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (directory.fd < 0 || flock(directory.fd, LOCK_EX | LOCK_NB) != 0) {
    return {5, "WRITE_BUSY", "Cannot lock scene directory", {}, {}};
  }
  world::World current;
  std::string found, bytes;
  if ((destination != config.scene && fs::exists(destination)) ||
      !current.load_file(config.scene) || !current.serialize(found) || found != file_state) {
    return conflict();
  }
  if (auto status = world->serialize(bytes); !status) {
    return status;
  }
  if (auto status = world::save_atomic(destination, bytes); !status) {
    return status;
  }
  config.scene = destination;
  file_state = std::move(bytes);
  dirty = false;
  notice = "Gespeichert";
  return {};
}

Status Session::save_view(std::size_t index) {
  if (config.preset != Scene::custom) {
    return {2, "READ_ONLY", "Gallery views are fixed", {}, {}};
  }
  if (draft) {
    return running();
  }
  auto next = presets;
  next.at(index) = cameras.at(selected);
  if (auto result = world::save_atomic(config.presets, camera_file(next).dump(2) + "\n"); !result) {
    return result;
  }
  presets = cameras = next;
  config.custom_views = true;
  prior_view.reset();
  selected = index;
  notice = "Kamera gespeichert";
  return {};
}

Status Session::apply(std::string_view command, bool temporary) {
  // Parsing, ID reservation, history movement and mesh rebuilding are exactly
  // the same transaction used by the CLI. Never publish an invalid prefab.
  auto candidate = std::make_unique<world::World>(*world);
  auto status = candidate->apply(command);
  if (!status) {
    return status;
  }
  const auto decoded = Json::parse(command);
  const auto& op = decoded.at("op");
  if (config.preset != Scene::custom && config.preset != Scene::editor &&
      (config.preset == Scene::rapids || (op != "play" && op != "stop"))) {
    return {2, "READ_ONLY", "Select the meadow to edit terrain", {}, {}};
  }
  if (draft) {
    if (op != "stop") {
      return running();
    }
    world = std::move(draft);
    preview = std::move(draft_preview);
    cameras = draft_cameras;
    selected = draft_view;
    if (!reach) {
      motion_tick = draft_tick;
    }
    held.fill(false);
    ++transitions;
    reserve_id();
    return status;
  }
  auto snapshot = candidate->snapshot();
  if (reach) {
    auto playing = std::make_shared<world::Snapshot>(reach->scene);
    playing->playing = snapshot->playing;
    snapshot = std::move(playing);
  }
  if (auto result = render::validate_placements(*snapshot, model.get()); !result) {
    return result;
  }
  if (temporary) {
    Playback next;
    if (auto result = next.load(*snapshot, 0, config.terrain, config.materials); !result) {
      return result;
    }
    brush_preview = std::move(next);
    brush = std::move(snapshot);
    return status;
  }
  if (render::has_scan(*snapshot) && !render::has_scan(*world->snapshot())) {
    if (auto result = assets::verify(config.gpu.asset_root); !result) {
      return result;
    }
  }
  Playback next;
  const auto seek = config.freeze || op == "play" ? 0 : snapshot->playing_ticks;
  if (auto result = next.load(*snapshot, seek, config.terrain, config.materials); !result) {
    return result;
  }
  if (op == "play") {
    if (candidate->history_full()) {
      return {4, "HISTORY_BUDGET", "Preview needs room for Play and Stop", {}, status.op_id};
    }
    // A runtime start never consumes a draft history entry or its redo tail.
    draft = std::move(world);
    draft_preview = std::move(preview);
    draft_cameras = cameras;
    draft_view = selected;
    draft_tick = motion_tick;
    if (!reach) {
      motion_tick = 0;
    }
    if (config.preset != Scene::custom && next.robot() && !config.fixed_camera) {
      const auto p = next.origin();
      const world::Vec3 eye = reach ? world::Vec3{p.x + 2.45F, p.y - .48F, p.z + 1.6F}
                                    : world::Vec3{p.x, p.y + 2.8F, p.z + 1.65F};
      cameras[selected] = {eye, {p.x, p.y, p.z + .56F}, 54};
    }
  } else {
    last_command = decoded.dump();
    dirty = true;
    if (op == "undo" || op == "redo") {
      notice = op == "undo" ? "Rückgängig gemacht" : "Wiederhergestellt";
    }
  }
  world = std::move(candidate);
  preview = std::move(next);
  reserve_id();
  return status;
}

Status Session::input(const Input& event) {
  const auto control = [&](const char* op) {
    brush.reset();
    return apply(Json{{"schema", 1}, {"op", op}, {"id", next_id}}.dump());
  };
  switch (event.action) {
  case Action::set_sun:
    config.effects.sun_elevation_deg = std::clamp(event.sun_elevation_deg, 1.F, 89.F);
    break;
  case Action::toggle_volume_shadows:
    config.effects.volume_shadows = !config.effects.volume_shadows;
    break;
  case Action::toggle_pcss:
    config.effects.pcss = !config.effects.pcss;
    break;
  case Action::toggle_spray_light:
    config.effects.spray_light = !config.effects.spray_light;
    break;
  case Action::toggle_foam:
    config.rapids.foam = !config.rapids.foam;
    motion_tick = 0;
    break;
  case Action::toggle_falls:
    config.rapids.falls = !config.rapids.falls;
    motion_tick = 0;
    break;
  case Action::select_ball:
  case Action::select_robot:
    return select_character(event.action == Action::select_robot);
  case Action::drive:
    if (event.key == DriveKey::reset) {
      held.fill(false);
      preview.drive = {};
    } else {
      held.at(static_cast<std::size_t>(event.key)) = event.pressed;
    }
    break;
  case Action::jump:
    preview.drive.jump = true;
    break;
  case Action::play_stop:
    return control(world->snapshot()->playing ? "stop" : "play");
  case Action::undo:
    return control("undo");
  case Action::redo:
    return control("redo");
  case Action::next_view:
  case Action::set_view:
    selected = event.action == Action::next_view ? (selected + 1) % cameras.size() : event.view;
    cameras.at(selected) = presets.at(selected);
    if (preview.robot() && world->snapshot()->playing) {
      follow(preview.origin());
    }
    break;
  case Action::save_view:
    return save_view(event.view);
  case Action::camera:
    cameras.at(selected) = event.camera;
    break;
  case Action::toggle_shadows:
    config.shadows = !config.shadows;
    break;
  case Action::toggle_csm:
    config.effects.csm = !config.effects.csm;
    break;
  case Action::toggle_contacts:
    config.effects.contacts = !config.effects.contacts;
    break;
  case Action::toggle_fog:
    config.effects.fog = !config.effects.fog;
    break;
  case Action::toggle_clouds:
    config.effects.clouds = !config.effects.clouds;
    break;
  case Action::toggle_bloom:
    config.effects.bloom = !config.effects.bloom;
    break;
  case Action::toggle_auto_exposure:
    config.effects.auto_exposure = !config.effects.auto_exposure;
    break;
  case Action::toggle_meshlets:
    config.effects.meshlets = !config.effects.meshlets;
    break;
  case Action::toggle_hiz:
    config.effects.hiz = !config.effects.hiz;
    break;
  case Action::toggle_meshlet_debug:
    config.effects.meshlet_debug = !config.effects.meshlet_debug;
    break;
  case Action::toggle_gi:
    config.effects.gi = !config.effects.gi;
    break;
  case Action::toggle_gtao:
    config.effects.gtao = !config.effects.gtao;
    break;
  case Action::toggle_grass: {
    if (brush || draft || world->snapshot()->playing) {
      return conflict();
    }
    auto options = config.terrain;
    options.grass = !options.grass;
    Playback next;
    if (auto status =
            next.load(*visible_scene(), reach ? 0 : motion_tick, options, config.materials);
        !status) {
      return status;
    }
    preview = std::move(next);
    config.terrain = options;
    break;
  }
  case Action::repro:
    return repro();
  case Action::save:
    return save();
  case Action::cancel:
    brush.reset();
    break;
  case Action::preview:
  case Action::commit:
    brush.reset();
    if (event.revision != design()->revision || event.base_hash != design()->world_hash) {
      return conflict();
    }
    return apply(event.command, event.action == Action::preview);
  default:
    break;
  }
  return {};
}

Status Session::request(std::string_view packet) try {
  if (packet.empty() || packet.find('\0') != std::string_view::npos) {
    return invalid_request();
  }
  std::vector<std::set<std::string>> keys;
  const auto data =
      Json::parse(packet, [&](int depth, Json::parse_event_t event, const Json& value) {
        if (depth > 20) {
          throw Failure{invalid_request()};
        }
        if (event == Json::parse_event_t::object_start) {
          keys.emplace_back();
        } else if (event == Json::parse_event_t::object_end) {
          keys.pop_back();
        } else if (event == Json::parse_event_t::key &&
                   !keys.back().insert(value.get<std::string>()).second) {
          throw Failure{invalid_request()};
        }
        return true;
      });
  if (!data.is_object() || !data.at("schema").is_number_unsigned() || data.at("schema") != 1) {
    return invalid_request();
  }
  if (data.size() == 2 && data.value("query", "") == "status") {
    return {};
  }
  const bool guarded = data.contains("if_generation");
  if (data.size() != (guarded ? 4U : 3U) || !data.at("if_revision").is_number_unsigned() ||
      (guarded && !data.at("if_generation").is_number_unsigned()) ||
      data.contains("command") == data.contains("command_json")) {
    return invalid_request();
  }
  if (data.at("if_revision") != design()->revision || brush || closing ||
      (guarded ? data.at("if_generation") != generation : generation != 0)) {
    ++ipc_conflicts;
    return conflict();
  }
  const auto command = data.contains("command") ? data.at("command").dump()
                                                : data.at("command_json").get<std::string>();
  auto status = apply(command);
  if (status) {
    ++ipc_changes;
    notice = "IPC  " + status.op_id;
  }
  feedback(status);
  return status;
} catch (const Json::exception&) {
  return invalid_request();
} catch (const Failure& error) {
  return error.status;
}

void Session::poll_channel(Script* script) {
  // Bound edits per frame. The precondition is checked immediately before
  // every transaction, even if several packets were queued simultaneously.
  for (int i = 0; i < 4; ++i) {
    const auto packet = channel.receive();
    if (!packet) {
      break;
    }
    const auto count = ipc_changes;
    auto status = request(*packet);
    auto response = report(status);
    if (script && (!status || count != ipc_changes)) {
      script->ipc(response);
    }
    response["message"] = status.message;
    response.erase("object_ids");
    channel.reply(response.dump(-1, ' ', false, Json::error_handler_t::replace));
  }
}

void Session::feedback(const Status& status, Issue issue) {
  auto& error = errors.at(static_cast<std::size_t>(issue));
  error = status ? "" : status.code;
  diagnostic = error;
  if (status) {
    for (const auto& other : errors) {
      if (!other.empty()) {
        diagnostic = other;
        break;
      }
    }
  }
  if (!status) {
    notice.clear();
    std::cerr << status.code << " " << status.message << '\n';
  }
}

void Session::sync_ui() {
  const auto& active = brush ? brush_preview : preview;
  const auto* meadow = active.meadow();
  const auto depth = active.grass ? active.grass->read().depth_m : std::span<const float>{};
  editor->set_state({design(),
                     cameras[selected],
                     diagnostic,
                     notice,
                     next_id,
                     selected,
                     preview.pose.body.tick,
                     world->snapshot()->playing,
                     config.shadows,
                     config.effects,
                     paused,
                     draft != nullptr,
                     !config.ipc.empty(),
                     dirty,
                     preview.has_ball(),
                     !config.headless && !preview.has_ball() && design()->paths.empty() &&
                         (config.frames || !config.output.empty()),
                     closing,
                     preview.layout.get(),
                     preview.fractures,
                     preview.bend_mm,
                     config.terrain.grass,
                     meadow ? meadow->instances().size() : 0U,
                     depth.empty() ? 0.0F : 1000.0F * std::ranges::max(depth),
                     preview.robot(),
                     config.valley,
                     config.preset,
                     config.rapids});
}
} // namespace wind::capture
