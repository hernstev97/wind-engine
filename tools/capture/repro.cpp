#include "session.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <system_error>
#include <vector>

namespace wind::capture {
namespace {

Json sample(const sim::BallPose& pose, std::span<const sim::PlankPose> planks) {
  const auto p = pose.body.position;
  const auto q = pose.rotation;
  Json entry{{"tick", pose.body.tick},
             {"position_m", {p.x, p.y, p.z}},
             {"rotation_xyzw", {q.x, q.y, q.z, q.w}},
             {"contact", pose.contact}};
  for (const auto& plank : planks) {
    const auto position = plank.body.position;
    const auto rotation = plank.rotation;
    entry["planks"].push_back({{"position_m", {position.x, position.y, position.z}},
                               {"rotation_xyzw", {rotation.x, rotation.y, rotation.z, rotation.w}},
                               {"deflection_m", plank.deflection_m},
                               {"impulse_ns", plank.impulse_ns},
                               {"fracture_tick", plank.fracture_tick}});
  }
  return entry;
}
} // namespace

Status Session::repro() {
  std::string source;
  if (auto status = world->serialize(source); !status) {
    return status;
  }
  const auto scene = world->snapshot();
  Json data{{"schema", 1},
            {"runtime", Json::parse(source)},
            {"draft_hash", design()->world_hash},
            {"world_hash", scene->world_hash},
            {"motion_tick", motion_tick},
            {"ball_mass_kg_override", config.materials.ball_mass_kg},
            {"timber_kg_m3", config.materials.timber_kg_m3},
            {"selected", selected},
            {"cameras", Json::array()},
            {"samples", Json::array()},
            {"last_input", last_command},
            {"diagnostic", diagnostic}};
  for (const auto& camera : cameras) {
    data["cameras"].push_back(pose(camera));
  }
  if (preview.has_ball()) {
    if (motion_tick > 36000) {
      return {4, "SIMULATION_BUDGET", "Cannot seek beyond ten minutes", {}, {}};
    }
    const auto item = std::ranges::find(scene->placements, "jolt-ball", &world::Placement::prefab);
    const auto begin = static_cast<std::uint32_t>(motion_tick > 30 ? motion_tick - 30 : 0);
    sim::BallRun run;
    if (item == scene->placements.end() ||
        !run.start(*scene, placement::ball_center(*scene, *item), {config.materials.ball_mass_kg},
                   config.materials.timber_kg_m3) ||
        !run.advance(begin)) {
      return {3, "REPRO_FAILED", "Could not reproduce launch", {}, {}};
    }
    std::vector<sim::BallPose> track;
    for (auto tick = begin; tick <= motion_tick + 30; ++tick) {
      if (tick != begin && !run.advance(1)) {
        return {3, "REPRO_FAILED", "Could not reproduce tick", {}, {}};
      }
      const auto point = run.sample();
      if (!point) {
        return {3, "REPRO_FAILED", "No pose", {}, {}};
      }
      track.push_back(point.value);
      data["samples"].push_back(sample(point.value, run.planks()));
    }
    const auto report = sim::diagnose_contacts(*scene, track);
    if (!report) {
      return {3, "REPRO_FAILED", "Cannot measure contacts", {}, {}};
    }
    data["displayed"] =
        sample(preview.pose, preview.planks().empty() ? run.planks() : preview.planks());
    data["contacts"] = report.value.count;
    data["peak_mm"] = report.value.peak_mm;
    data["peak_tick"] = report.value.peak_tick;
  }
  std::error_code ec;
  fs::create_directories("runs", ec);
  if (ec) {
    return {5, "WRITE_FAILED", "Cannot create runs directory", {}, {}};
  }
  const auto file =
      "runs/repro-" + std::to_string(Clock::now().time_since_epoch().count()) + ".json";
  if (auto saved = world::save_atomic(file, data.dump(2) + "\n"); !saved) {
    return saved;
  }
  repro_path = file;
  notice = file;
  return {};
}
} // namespace wind::capture
