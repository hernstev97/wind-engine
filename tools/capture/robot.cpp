#include "session.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <set>
#include <utility>

namespace wind::capture {
namespace {
constexpr float deg = std::numbers::pi_v<float> / 180.0F;

std::string read(const fs::path& path) {
  if (!fs::is_regular_file(path) || fs::file_size(path) > 1048576) {
    throw Failure{{2, "INVALID_INPUT", "Expected a regular movement file up to 1 MiB", {}, {}}};
  }
  std::ifstream file(path);
  return {std::istreambuf_iterator<char>(file), {}};
}

std::shared_ptr<const std::vector<sim::RobotInput>> route(const fs::path& file) {
  const auto invalid = []() {
    throw Failure{{2, "INVALID_INPUT", "Invalid robot route", {}, "unit-07"}};
  };
  const auto raw = read(file);
  std::vector<std::set<std::string>> fields;
  if (raw.find('\0') != std::string::npos) {
    invalid();
  }
  const auto doc = Json::parse(raw, [&](int depth, Json::parse_event_t token, const Json& value) {
    if (depth > 4) {
      invalid();
    }
    if (token == Json::parse_event_t::object_start) {
      fields.emplace_back();
    } else if (token == Json::parse_event_t::object_end) {
      fields.pop_back();
    } else if (token == Json::parse_event_t::key &&
               !fields.back().insert(value.get<std::string>()).second) {
      invalid();
    }
    return true;
  });
  const auto& segments = doc.at("segments");
  if (doc.size() != 2 || doc.at("schema") != 1 || !segments.is_array() || segments.empty()) {
    invalid();
  }
  auto tape = std::make_shared<std::vector<sim::RobotInput>>();
  for (const auto& segment : segments) {
    const auto& ticks = segment.at("ticks");
    if (segment.size() != 6 || !ticks.is_number_unsigned() || ticks < 1 ||
        ticks > 36000 - tape->size() || !segment.at("yaw_deg").is_number() ||
        !segment.at("forward").is_number() || !segment.at("left").is_number()) {
      invalid();
    }
    const auto angle = segment.at("yaw_deg").get<float>();
    sim::RobotInput input{segment.at("forward").get<float>(), segment.at("left").get<float>(),
                          angle * deg, segment.at("sprint").get<bool>(),
                          segment.at("jump").get<bool>()};
    if (std::abs(angle) > 360 || std::abs(input.forward) > 1 || std::abs(input.left) > 1) {
      invalid();
    }
    tape->insert(tape->end(), ticks.get<std::size_t>(), input);
  }
  return tape;
}
} // namespace

Status Session::configure_robot() try {
  auto rig_asset = std::make_shared<RobotModel>(
      load_robot("assets/characters/default-robot", "docs/agents/default-robot-spec.json"));
  if (!rig_asset->status) {
    return rig_asset->status;
  }
  if (!config.movement.empty()) {
    const auto tuning = sim::parse_movement(read(config.movement));
    if (!tuning) {
      return {2, "INVALID_INPUT", std::string(tuning.status.message), {}, "unit-07"};
    }
    config.materials.movement = tuning.value;
  }
  if (!config.route.empty()) {
    config.materials.route = route(config.route);
  }
  config.materials.robot = std::move(rig_asset);
  return {};
} catch (const Failure& error) {
  return error.status;
} catch (const std::exception&) {
  return {2, "INVALID_INPUT", "Could not read movement specification or route", {}, "unit-07"};
}

void Session::focus_robot() {
  prior_view = ViewState{cameras, presets, selected};
  const auto p = preview.origin();
  cameras[0] = {{p.x - 3.1F, p.y - .075F, p.z + 2.10F}, {p.x, p.y, p.z + .49F}, 35};
  selected = 0;
  presets[0] = cameras[0];
}

Status Session::select_character(bool robot) {
  if (brush || draft || world->snapshot()->playing || paused) {
    return {3, "PLAY_ACTIVE", "Stop before changing character", {}, {}};
  }
  if (robot == preview.robot()) {
    return {};
  }
  const auto previous = config.materials.robot;
  if (robot) {
    if (auto status = configure_robot(); !status) {
      return status;
    }
  } else {
    config.materials.robot.reset();
  }
  Playback next;
  if (auto status = next.load(*world->snapshot(), 0, config.terrain, config.materials); !status) {
    config.materials.robot = previous;
    return status;
  }
  preview = std::move(next);
  config.robot = robot;
  if (robot && !config.custom_views) {
    focus_robot();
  } else if (!robot && prior_view) {
    cameras = prior_view->cameras;
    presets = prior_view->presets;
    selected = prior_view->selected;
    prior_view.reset();
  }
  return {};
}

void Session::drive_character() {
  const auto& view = cameras[selected];
  const auto down = [&](DriveKey key) { return held.at(static_cast<std::size_t>(key)); };
  preview.drive.forward =
      static_cast<float>(down(DriveKey::forward)) - static_cast<float>(down(DriveKey::back));
  preview.drive.left =
      static_cast<float>(down(DriveKey::left)) - static_cast<float>(down(DriveKey::right));
  preview.drive.sprint = down(DriveKey::sprint) || down(DriveKey::sprint_right);
  auto angle = std::atan2(view.target.x - view.eye.x, view.eye.y - view.target.y);
  // From the front, an idle character acknowledges the orbiting viewer.
  // Never reverse the movement basis when a direction key is down.
  if (preview.drive.forward == 0 && preview.drive.left == 0 &&
      std::cos(angle - preview.robot_pose().yaw_rad) < 0) {
    angle = std::remainder(angle + std::numbers::pi_v<float>, 2 * std::numbers::pi_v<float>);
  }
  preview.drive.look_yaw_rad = angle;
}

void Session::follow(world::Vec3 before) {
  if (config.fixed_camera) {
    return;
  }
  const auto p = preview.pose.body.position;
  auto& camera = cameras[selected];
  for (auto* q : {&camera.eye, &camera.target}) {
    q->x += p.x - before.x;
    q->y += p.y - before.y;
    q->z += p.z - before.z;
  }
  // Sweep from the torso to the desired eye, including rocks and the deck.
  // A vertical terrain query alone can put a camera behind a ridge.
  const auto fraction = preview.sight_fraction(camera.eye);
  if (fraction < 1) {
    const auto chest = preview.robot_pose().joints[sim::RobotRig::chest].position_m;
    const auto clipped = std::max(0.0F, fraction - .001F);
    camera.eye = {std::lerp(chest.x, camera.eye.x, clipped),
                  std::lerp(chest.y, camera.eye.y, clipped),
                  std::lerp(chest.z, camera.eye.z, clipped)};
  }
}

// Exact per-tick controls, run-length encoded to preserve float round trips.
// Captures can be replayed on the CPU without SDL, Vulkan or a camera.
Json Session::robot_inputs() const {
  const auto& m = config.materials.movement;
  Json tape{{"schema", 1},
            {"ticks", preview.history().size()},
            {"controls", Json::array()},
            {"movement",
             {{"schema", 1},
              {"walk_m_s", m.walk_m_s},
              {"sprint_m_s", m.sprint_m_s},
              {"acceleration_m_s2", m.acceleration_m_s2},
              {"walk_steps_hz", m.walk_steps_hz},
              {"sprint_steps_hz", m.sprint_steps_hz},
              {"walk_lean_deg", m.walk_lean_deg},
              {"sprint_lean_deg", m.sprint_lean_deg},
              {"antenna_hz", m.antenna_hz}}}};
  auto inputs = preview.history();
  while (!inputs.empty()) {
    const auto& key = inputs.front();
    const auto end = std::ranges::find_if(inputs, [&](const auto& next) { return next != key; });
    const auto ticks = static_cast<std::size_t>(end - inputs.begin());
    tape["controls"].push_back({{"ticks", ticks},
                                {"forward", key.forward},
                                {"left", key.left},
                                {"yaw_rad", key.look_yaw_rad},
                                {"sprint", key.sprint},
                                {"jump", key.jump}});
    inputs = inputs.subspan(ticks);
  }
  return tape;
}

Json Session::robot_report() const {
  if (!preview.robot()) {
    return nullptr;
  }
  const auto& rig_asset = *preview.robot_frame().asset;
  const auto& actor = preview.robot_pose();
  const auto p = actor.body.position;
  Json row{{"id", preview.id},
           {"visible", config.effects.draw_robot},
           {"tick", actor.body.tick},
           {"position_m", {p.x, p.y, p.z}},
           {"mass_kg", sim::RobotRun::mass_kg},
           {"grounded", actor.grounded},
           {"speed_m_s", actor.speed_m_s},
           {"yaw_rad", actor.yaw_rad},
           {"head_rad", actor.head_rad},
           {"lean_rad", actor.lean_rad},
           {"antenna_rad", actor.antenna_rad},
           {"boom_rad", actor.boom_rad},
           {"elbow_rad", actor.elbow_rad},
           {"phase", actor.phase},
           {"step_m", actor.stride_m},
           {"bend_mm", preview.bend_mm},
           {"triangles", rig_asset.indices.size() / 3},
           {"parts", rig_asset.parts},
           {"pivots", rig_asset.joint_count},
           {"pivot_error_mm", rig_asset.max_pivot_error_mm},
           {"materials", rig_asset.materials},
           {"map_bytes", config.effects.robot_maps ? rig_asset.maps.size() : 0},
           {"emissive_triangles", config.effects.robot_lights ? rig_asset.emissive_triangles : 0},
           {"asset_sha256", rig_asset.mesh_hash},
           {"feet", Json::array()}};
  row["planks"] = Json::array();
  for (const auto& beam : preview.planks()) {
    const auto pos = beam.body.position;
    const auto q = beam.rotation;
    row["planks"].push_back({{"position_m", {pos.x, pos.y, pos.z}},
                             {"xyzw", {q.x, q.y, q.z, q.w}},
                             {"deflection_m", beam.deflection_m},
                             {"impulse_ns", beam.impulse_ns},
                             {"stress_pa", beam.stress_pa},
                             {"fracture_tick", beam.fracture_tick}});
  }
  for (const auto& foot : actor.feet) {
    const auto hit = foot.load.point_m;
    row["feet"].push_back({{"planted", foot.planted},
                           {"terrain", foot.terrain},
                           {"plank", foot.plank},
                           {"impulse_ns", foot.load.impulse_ns},
                           {"point_m", {hit.x, hit.y, hit.z}}});
  }
  for (std::size_t i = 0; i < actor.joints.size(); ++i) {
    const auto pos = actor.joints[i].position_m;
    const auto q = actor.joints[i].rotation;
    row["joints"][sim::RobotRig::names[i]] = {{"position_m", {pos.x, pos.y, pos.z}},
                                              {"xyzw", {q.x, q.y, q.z, q.w}}};
  }
  return row;
}
} // namespace wind::capture
