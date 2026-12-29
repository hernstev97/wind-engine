#include "script.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace wind::capture {
namespace {

std::string_view action_name(Action action) {
  constexpr std::array names{"none",
                             "close",
                             "cancel_close",
                             "save_close",
                             "discard_close",
                             "play_stop",
                             "undo",
                             "redo",
                             "next_view",
                             "set_view",
                             "save_view",
                             "camera",
                             "toggle_shadows",
                             "toggle_gtao",
                             "toggle_gi",
                             "toggle_csm",
                             "toggle_contacts",
                             "toggle_fog",
                             "toggle_clouds",
                             "toggle_bloom",
                             "toggle_auto_exposure",
                             "toggle_meshlets",
                             "toggle_hiz",
                             "toggle_meshlet_debug",
                             "toggle_grass",
                             "toggle_gpu",
                             "preview",
                             "commit",
                             "cancel",
                             "save",
                             "repro",
                             "select_ball",
                             "select_robot",
                             "drive",
                             "jump",
                             "switch_scene",
                             "set_sun",
                             "toggle_pcss",
                             "toggle_spray_light",
                             "toggle_foam",
                             "toggle_falls",
                             "toggle_volume_shadows"};
  static_assert(names.size() == static_cast<unsigned>(Action::toggle_volume_shadows) + 1);
  return names.at(static_cast<unsigned>(action));
}

Json layout_frame(const Layout& layout, std::uint64_t frame, std::uint32_t clipped) {
  Json panels = Json::array();
  for (const auto& panel : layout.panels) {
    Json widgets = Json::array();
    for (const auto& w : panel.widgets) {
      widgets.push_back({{"id", w.id},
                         {"type", w.type},
                         {"label", w.label},
                         {"rect", w.rect},
                         {"text_rect", w.text ? Json(*w.text) : Json(nullptr)},
                         {"hovered", w.hovered},
                         {"activated", w.activated},
                         {"disabled", w.disabled},
                         {"clipped", w.clipped}});
    }
    panels.push_back({{"id", panel.id},
                      {"label", panel.label},
                      {"rect", panel.rect},
                      {"clip_rect", panel.clip},
                      {"widgets", std::move(widgets)}});
  }
  return {{"frame", frame}, {"panels", std::move(panels)}, {"clipped", clipped}};
}

void snapshot(const fs::path& folder, std::uint64_t frame, std::span<const std::uint32_t> pixels) {
  // A concurrent observer opens either the old or the new file, never a
  // half-written frame. Live tests use a private tmpfs directory.
  const auto pending = folder / ".frame";
  std::ofstream file(pending, std::ios::binary);
  file.write(reinterpret_cast<const char*>(&frame), sizeof(frame));
  file.write(reinterpret_cast<const char*>(pixels.data()),
             static_cast<std::streamsize>(pixels.size_bytes()));
  file.close();
  if (!file) {
    throw Failure{{5, "WRITE_FAILED", "Live frame", {}, {}}};
  }
  fs::rename(pending, folder / "frame.rgba");
}
} // namespace

void Script::start() {
  directory_.emplace(config_.output);
  if (live_) {
    directory_.value().publish(config_.output);
  }
  folder_ = live_ ? config_.output : directory_->path();
  if (!config_.video.empty()) {
    const auto path = fs::absolute(config_.video).lexically_normal();
    const auto root = fs::absolute(config_.output).lexically_normal();
    if (path.parent_path() != root) {
      external_video_.emplace(path);
    }
    const auto& parent = external_video_ ? external_video_->path() : folder_;
    video_.open(parent / path.filename(), config_.gpu.image_height,
                config_.preset == Scene::custom ? 30U : 60U);
  }
  events_.open(folder_ / "events.jsonl");
  layouts_.open(folder_ / "layout.json");
  const auto rows = config_.gpu.image_height;
  layouts_ << R"({"schema":1,"width":)" << rows * 16 / 9 << R"(,"height":)" << rows
           << R"(,"frames":[)";
}

void Script::fail(std::string code, std::string why) {
  if (status_) {
    status_ = {
        3, std::move(code), std::move(why), "/events/" + std::to_string(next_ ? next_ - 1 : 0), {}};
  }
}

void Script::ipc(const Json& response) {
  ipc_events_.push_back({{"event", "ipc"},
                         {"widget", "ipc"},
                         {"action", response.at("code") == "OK" ? "apply" : "reject"},
                         {"revision", response.at("revision")},
                         {"world_hash", response.at("world_hash")},
                         {"code", response.at("code")},
                         {"op_id", response.at("op_id")},
                         {"ipc_changes", response.at("ipc_changes")},
                         {"gpu_paused", response.at("gpu_paused")},
                         {"frame", frame_}});
}

void Script::observe(const Input& event, const Status& result, const Layout& layout) {
  if (!active_) {
    return;
  }
  const auto& step = *active_;
  const auto& input = step.input;
  const auto& name = input.at("event");
  if (name == "key" || name == "key_down" || name == "key_up") {
    widget_ = "keyboard";
  } else if (step.changes) {
    widget_ = "ipc";
    action_ = "await_ipc";
  } else if (!step.samples.empty() && name != "focus") {
    if (widget_.empty() && layout.viewport) {
      widget_ = "viewport";
    }
    for (const auto& panel : layout.panels) {
      for (const auto& widget : panel.widgets) {
        if (widget.activated || (widget.hovered && action_.empty())) {
          widget_ = widget.label;
          widget_id_ = widget.id;
          if (widget.activated) {
            action_ = "activate";
            action_frame_ = frame_;
          }
        }
      }
    }
  }
  if (!layout.gesture.empty()) {
    action_ = layout.gesture;
    action_frame_ = frame_;
  }
  if (event.action != Action::none) {
    action_ = action_name(event.action);
    action_frame_ = frame_;
    command_ = event.command;
    outcome_ = result;
  }
}

Json Script::receipt(const Step& step, const Session& session, const world::Snapshot& visible,
                     const render::Readback* scene) {
  const auto& input = step.input;
  const auto& name = input.at("event");
  const auto cursor = session.editor->cursor();
  if (name == "click" && (action_.empty() || (!step.widget.empty() && widget_ != step.widget))) {
    fail("MISSED_CLICK", "Click did not activate its target");
    action_ = "miss";
  } else if ((name == "wheel" || name == "drag") && action_.empty()) {
    fail("MISSED_GESTURE", "Gesture did not activate its target");
  }
  if (action_.empty()) {
    action_ =
        name == "key" || name == "drag" || name == "wheel" ? "unhandled" : name.get<std::string>();
  }
  const auto draft = session.design();
  Json row{{"step", next_ - 1},
           {"event", name},
           {"input", input},
           {"widget", widget_},
           {"widget_id", widget_id_},
           {"action", action_},
           {"action_code", outcome_.code},
           {"op_id", outcome_.op_id},
           {"action_frame", action_frame_ ? action_frame_ : frame_},
           {"revision", draft->revision},
           {"world_hash", draft->world_hash},
           {"frame", frame_},
           {"motion_tick", session.motion_tick},
           {"visible_revision", visible.revision},
           {"visible_world_hash", visible.world_hash},
           {"playing", session.world->snapshot()->playing},
           {"gpu_paused", session.paused},
           {"fog", config_.effects.fog},
           {"clouds", config_.effects.fog && config_.effects.clouds},
           {"bloom", config_.effects.bloom},
           {"auto_exposure", config_.effects.auto_exposure},
           {"tool", cursor.tool},
           {"cursor_result", cursor.result},
           {"fractures", session.preview.fractures},
           {"ipc_changes", session.ipc_changes},
           {"diagnostic", session.diagnostic},
           {"camera_pose", pose(session.cameras[session.selected], config_.far_clip())}};
  if (config_.preset != Scene::custom) {
    row["scene_name"] = scene_names.at(static_cast<unsigned>(config_.preset));
    row["generation"] = session.generation;
    row["allocation_bytes"] = session.metrics.allocation_bytes;
    row["vram_used_bytes"] = session.metrics.vram_used_bytes;
    row["sun_elevation_deg"] = config_.effects.sun_elevation_deg;
    row["shadows"] = config_.shadows;
    row["csm"] = config_.effects.csm;
    row["contact_shadows"] = config_.effects.contacts;
    row["volume_shadows"] = config_.effects.volume_shadows;
    row["spray_light"] = config_.effects.spray_light;
    row["gtao"] = config_.effects.gtao;
    row["grass_enabled"] = config_.terrain.grass;
    row["gi"] = config_.effects.gi;
    row["pcss"] = config_.effects.pcss;
    row["falls"] = config_.rapids.falls;
    row["foam"] = config_.rapids.foam;
    if (scene) {
      row["gi_pixels"] = scene->gi_pixels;
      row["particles"] = scene->columns.size() / 5;
      if (scene->water_level_m) {
        row["water_level_m"] = *scene->water_level_m;
      }
      std::size_t foam = 0, transmitted = 0, reflected = 0, refracted_falls = 0;
      for (std::size_t i = 0; i < scene->ids.size(); ++i) {
        if (scene->ids[i] != render::water_id) {
          continue;
        }
        if (session.reach && (scene->albedo_roughness.at(i) & 255U)) {
          ++foam;
        }
        if (!scene->water_optics.empty()) {
          const auto bits = scene->water_optics.at(i);
          if (bits & (1U << 26U)) {
            if (bits & (1U << 27U)) {
              ++transmitted;
              refracted_falls += (bits >> 24U) & 1U;
            } else if ((bits >> 31U) && ((bits >> 8U) & 255U) == 255U) {
              ++reflected;
            }
          }
        }
      }
      row["foam_pixels"] = foam;
      row["transmitted_pixels"] = transmitted;
      row["tir_hit_pixels"] = reflected;
      row["refracted_falls_pixels"] = refracted_falls;
      row["falls_pixels"] = std::ranges::count(scene->ids, 9U);
      row["spray_pixels"] = std::ranges::count(scene->ids, 10U);
    }
  }
  row["character"] = session.preview.robot() ? "robot" : "ball";
  if (config_.valley) {
    row["meshlets_enabled"] = config_.effects.meshlets;
    row["hiz_enabled"] = config_.effects.meshlets && config_.effects.hiz;
    row["meshlet_debug"] = config_.effects.meshlet_debug;
    row["meshlets"] = meshlet_counts(session.metrics.meshlets);
  }
  if (session.preview.robot()) {
    row["robot"] = session.robot_report();
  }
  if (session.config.terrain.grass) {
    const auto& active = session.brush ? session.brush_preview : session.preview;
    const auto p = active.pose.body.position;
    const auto hit = active.ground.point_m;
    row["grass"] = grass_counts(session.metrics.grass);
    if (active.grass) {
      const auto view = active.grass->read();
      row["meadow"] = {{"columns", view.grid.columns},
                       {"rows", view.grid.rows},
                       {"origin_m", {view.grid.origin_m.x, view.grid.origin_m.y}},
                       {"cell_m", view.grid.cell_m},
                       {"tick", view.tick}};
    }
    row[active.robot() ? "robot_position_m" : "ball_position_m"] = {p.x, p.y, p.z};
    row["contact_m"] = {hit.x, hit.y, hit.z};
    row["impulse_ns"] = active.ground.impulse_ns;
  }
  row["fracture_ticks"] = Json::array();
  for (const auto& beam : session.preview.planks()) {
    if (beam.fracture_tick) {
      row["fracture_ticks"].push_back(beam.fracture_tick);
      if (session.config.terrain.water_probe) {
        const auto p = beam.body.position;
        const auto q = beam.rotation;
        row["released_planks"].push_back(
            {{"position_m", {p.x, p.y, p.z}}, {"rotation_xyzw", {q.x, q.y, q.z, q.w}}});
      }
    }
  }
  if (!command_.empty()) {
    row["command"] = command_;
  }
  if (scene) {
    add_optics(row, *scene);
  }
  if (input.contains("expect")) {
    for (const auto& [key, expected] : input.at("expect").items()) {
      if (!row.contains(key) || row.at(key) != expected) {
        fail("EVENT_MISMATCH", "Failed assertion: " + key);
      }
    }
  }
  row["code"] = status_.code;
  return row;
}

void Script::record(const Session& session, const world::Snapshot& visible,
                    const render::Readback* scene, bool last) {
  const auto pixels = session.editor->offscreen_pixels();
  const auto& layout = session.editor->layout();
  const auto cursor = session.editor->cursor();
  if (live_) {
    snapshot(folder_, frame_, pixels);
  }
  const auto& active = session.brush ? session.brush_preview : session.preview;
  const auto depth = active.grass ? active.grass->read().depth_m : std::span<const float>{};
  video_.frame(pixels);
  auto frame = layout_frame(layout, frame_, cursor.clipped);
  if (session.preview.robot()) {
    const auto& camera = session.cameras[session.selected];
    frame["robot_camera"] = {{"camera_pose", pose(camera, config_.far_clip())},
                             {"tick", session.motion_tick},
                             {"clearance_m", sim::RobotRun::clearance_m},
                             {"free_fraction", session.preview.sight_fraction(camera.eye)}};
  }
  layouts_ << (frame_ ? ",\n" : "") << frame.dump();
  clipped_ += cursor.clipped;
  if (cursor.clipped) {
    fail("LAYOUT_CLIPPED", "Clipped editor label or control at frame " + std::to_string(frame_));
  }
  if (last && !live_ && next_ < steps_.size()) {
    fail("SCRIPT_INCOMPLETE", "Editor closed before all events were processed");
  }
  for (const auto& row : ipc_events_) {
    events_ << row.dump() << '\n';
  }
  ipc_events_.clear();
  if (active_ && (end_step() || last || !status_)) {
    const auto& step = *active_;
    auto row = receipt(step, session, visible, scene);
    if (!step.capture.empty()) {
      const auto dir = folder_ / step.capture;
      fs::create_directory(dir);
      row["hashes"] = write_editor_frame(dir, config_.gpu.image_height, pixels, scene, depth);
      if (session.preview.robot() && planes_ && session.motion_tick > 0) {
        row["robot_inputs"] = session.robot_inputs();
      }
      const auto data = row.dump() + "\n";
      require(world::save_atomic(dir / "report.json", data));
    }
    events_ << row.dump() << '\n' << std::flush;
    active_.reset();
  }
  if (!layouts_ || !events_) {
    throw Failure{{5, "WRITE_FAILED", "Script evidence", {}, {}}};
  }
  if (last || !status_) {
    visible_revision_ = visible.revision;
    visible_hash_ = visible.world_hash;
    hashes_ = write_editor_frame(folder_, config_.gpu.image_height, pixels, scene, depth);
  }
  ++frame_;
}

void Script::publish(Json& report) {
  video_.finish();
  layouts_ << R"(],"clipped":)" << clipped_ << R"(,"status":")" << (clipped_ ? "FAIL" : "PASS")
           << "\"}\n";
  layouts_.close();
  events_.close();
  if (!layouts_ || !events_) {
    throw Failure{{5, "WRITE_FAILED", "Script evidence", {}, {}}};
  }
  report["output"] = config_.output.string();
  report["width"] = config_.gpu.image_height * 16 / 9;
  report["height"] = config_.gpu.image_height;
  report["hashes"] = hashes_;
  report["hashes"]["binary"] = binary_hash();
  report["editor_frames"] = frame_;
  report["visible_revision"] = visible_revision_;
  report["visible_world_hash"] = visible_hash_;
  report["script_steps"] = next_;
  report["clipped"] = clipped_;
  require(world::save_atomic(folder_ / "report.json", report.dump(2) + "\n"));
  if (external_video_) {
    // Both paths share a filesystem. Never overwrite another writer's output.
    fs::create_hard_link(external_video_->path() / config_.video.filename(), config_.video);
  }
  if (!live_) {
    if (!directory_) {
      throw Failure{{5, "WRITE_FAILED", "Missing script staging directory", {}, {}}};
    }
    directory_->publish(config_.output);
  }
}
} // namespace wind::capture
