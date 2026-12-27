#include "wind/replay/camera_sync.hpp"

#include "codec.hpp"

#include <cmath>

namespace wind::replay {
namespace {

using namespace detail;
constexpr auto hz = sim::Simulation::ticks_per_second;
static_assert(hz == 60);

Json millimeters(world::Vec3 p) {
  const auto mm = [](float meters) { return std::lround(static_cast<double>(meters) * 1000.0); };
  return {mm(p.x), mm(p.y), mm(p.z)};
}

Json view(const CameraPose& pose) {
  return {{"eye_mm", millimeters(pose.eye_m)},
          {"target_mm", millimeters(pose.target_m)},
          {"vertical_fov_deg", pose.vertical_fov_deg}};
}

Json views(const CameraFrame& frame) {
  return {{"schema", 1},
          {"views", Json::array({view(frame.player), view(frame.observer), view(frame.overview)})}};
}

} // namespace

Status CameraRigSync::advance(const sim::BodyState& body) noexcept {
  if (body.tick > max_tick || (frame_ && body.tick != frame_->sim_tick + 1)) {
    return {Error::invalid_timeline, "Expected the next simulation tick"};
  }
  auto target = body.position;
  if (!(std::abs(target.x) <= 32 && std::abs(target.y) <= 32 && std::abs(target.z) <= 32)) {
    return {Error::invalid_camera, "Target outside the phase-zero action volume"};
  }
  if (frame_) {
    const auto previous = frame_->player.target_m;
    const auto follow = [](float from, float to) { return from + (to - from) * 0.25F; };
    target = {follow(previous.x, target.x), follow(previous.y, target.y),
              follow(previous.z, target.z)};
  }
  // Compute from absolute completed ticks. Even the maximum world tick
  // times 10^9 fits in 64 bits. Never accumulate rounded frame durations.
  const auto time_ns = body.tick * 1'000'000'000ULL / hz;
  frame_ = CameraFrame{body.tick,
                       time_ns,
                       {{target.x, target.y + 5, target.z + 2}, target, 55},
                       {{target.x + 7, target.y, target.z + 1}, target, 48},
                       {{0, 18, 55}, {0, 0, 0}, 106}};
  return {};
}

Status CameraRigSync::manifest(std::string& text) const noexcept {
  if (!frame_) {
    return {Error::invalid_camera, "No synchronized frame"};
  }
  return attempt([&] {
    auto root = views(*frame_);
    root["sim_tick"] = frame_->sim_tick;
    root["sim_time_ns"] = frame_->sim_time_ns;
    root["ticks_per_second"] = hz;
    root["up_axis"] = "Z";
    root["views"][0]["name"] = "player";
    root["views"][1]["name"] = "observer";
    root["views"][2]["name"] = "overview";
    text = root.dump() + '\n';
  });
}

Status CameraRigSync::capture_views(std::string& text) const noexcept {
  if (!frame_) {
    return {Error::invalid_camera, "No synchronized frame"};
  }
  return attempt([&] { text = views(*frame_).dump() + '\n'; });
}

} // namespace wind::replay
