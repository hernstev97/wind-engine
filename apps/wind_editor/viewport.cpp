#include "controls.hpp"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <numbers>

namespace wind::editor {
namespace {
using capture::Action;
using world::Vec3;
using Json = nlohmann::json;

Vec3 operator+(Vec3 a, Vec3 b) {
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec3 operator-(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec3 operator*(Vec3 a, float b) {
  return {a.x * b, a.y * b, a.z * b};
}
float dot(Vec3 a, Vec3 b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
float length(Vec3 v) {
  return std::sqrt(dot(v, v));
}
Vec3 unit(Vec3 v) {
  return v * (1.0F / length(v));
}

struct View {
  Vec3 eye, forward, right, up;
  float focus;
  ImVec2 middle;
  View(const render::Camera& camera, ImVec2 size)
      : eye(camera.eye), forward(unit(camera.target - eye)),
        right(unit({forward.y, -forward.x, 0})),
        up{right.y * forward.z, -right.x * forward.z, right.x * forward.y - right.y * forward.x},
        focus(0.5F * size.y / std::tan(camera.vertical_fov_deg * std::numbers::pi_v<float> / 360)),
        middle(size.x / 2, size.y / 2) {}

  [[nodiscard]] Vec3 ray(ImVec2 point) const {
    return forward * focus + right * (point.x - middle.x) + up * (middle.y - point.y);
  }
  [[nodiscard]] std::optional<ImVec2> project(Vec3 p) const {
    const auto offset = p - eye;
    const auto z = dot(offset, forward);
    if (z <= render::near_m) {
      return {};
    }
    const auto k = focus / z;
    return ImVec2{middle.x + dot(offset, right) * k, middle.y - dot(offset, up) * k};
  }
};

render::Camera navigate(const capture::State& state, const View& view, ImVec2 delta, float wheel,
                        bool pan) {
  auto camera = state.camera;
  const auto ray = camera.eye - camera.target;
  const auto distance = length(ray);
  const auto limit = [](float p) { return std::clamp(p, -99.0F, 99.0F); };
  if (pan) {
    const auto target =
        camera.target + (view.up * delta.y - view.right * delta.x) * (distance / view.focus);
    camera.target = {limit(target.x), limit(target.y), limit(target.z)};
    camera.eye = camera.target + ray;
  } else {
    const auto azimuth = std::atan2(ray.y, ray.x) - delta.x * 3 / view.focus;
    const auto elevation = std::clamp(
        std::atan2(ray.z, std::hypot(ray.x, ray.y)) + delta.y * 3 / view.focus, -1.47F, 1.47F);
    const auto next = std::clamp(distance * std::exp(-0.15F * wheel), 0.5F, 86.0F);
    const auto radius = next * std::cos(elevation);
    camera.eye = camera.target + Vec3{radius * std::cos(azimuth), radius * std::sin(azimuth),
                                      next * std::sin(elevation)};
  }
  const auto p = camera.eye;
  if (std::abs(p.x) > 99 || std::abs(p.y) > 99 || std::abs(p.z) > 99) {
    return state.camera;
  }
  if (const auto ground = state.scene->surface_below({p.x, p.y, 100}, 200)) {
    camera.eye.z = std::max(p.z, ground->position.z + 0.201F);
  }
  return camera.eye.z <= 99 ? camera : state.camera;
}

void outline(const View& view, const world::Hit& hit, float radius, ImU32 color) {
  auto* painter = ImGui::GetBackgroundDrawList();
  const auto n = hit.normal;
  const auto p = hit.position;
  std::optional<ImVec2> previous;
  for (int i = 0; i <= 64; ++i) {
    const float a = static_cast<float>(i) * std::numbers::pi_v<float> / 32;
    const float x = radius * std::cos(a);
    const float y = radius * std::sin(a);
    const float z = std::abs(n.z) > .2F ? -(n.x * x + n.y * y) / n.z : 0;
    const auto next = view.project(p + Vec3{x, y, z});
    if (previous && next) {
      painter->AddLine(*previous, *next, IM_COL32(0, 20, 20, 175), 4);
      painter->AddLine(*previous, *next, color, 2);
    }
    previous = next;
  }
  if (const auto center = view.project(p)) {
    painter->AddCircleFilled(*center, 5, IM_COL32(0, 20, 20, 220));
    painter->AddCircleFilled(*center, 3, color);
  }
}

int mm(float component) {
  return std::clamp(static_cast<int>(std::lround(component * 1000)), -32000, 32000);
}
} // namespace

void Controls::sample(world::Vec3 p) {
  const Point next{mm(p.x), mm(p.y)};
  if (trail_.empty()) {
    trail_.push_back(next);
    if (lake_ && level_) {
      // Prefer the last placed basin at this point, even when it is dry.
      for (const auto& candidate : state_.scene->lakes) {
        if (std::hypot(candidate.center.x - p.x, candidate.center.y - p.y) <= candidate.radius) {
          lake_id_ = candidate.id;
        }
      }
    }
    return;
  }
  if (lake_ || std::hypot(next[0] - trail_.back()[0], next[1] - trail_.back()[1]) < 150) {
    return;
  }
  if (trail_.size() == 128) {
    // Preserve both endpoints of long strokes and keep the JSON bounded.
    for (std::size_t i = 1; i < 64; ++i) {
      trail_[i] = trail_[i * 2];
    }
    trail_.resize(64);
    if (next == trail_.back()) {
      return;
    }
  }
  trail_.push_back(next);
}

void Controls::stroke(Action action) {
  Json command{{"schema", 1}, {"id", id_}};
  if (lake_ && level_) {
    command["op"] = "lake.level";
    command["lake_id"] = lake_id_;
    command["water_level_mm"] = water_;
  } else {
    command["center_mm"] = trail_.front();
    command["radius_mm"] = radius_;
    command["falloff"] = "smooth";
    if (lake_) {
      command["op"] = "lake";
      command["water_level_mm"] = water_;
      command["depth_mm"] = depth_;
    } else {
      command["op"] = "terrain.stroke";
      command["delta_mm"] = lower_ ? -strength_ : strength_;
      if (trail_.size() > 1) {
        command["trail_mm"] = Json::array();
        for (std::size_t i = 1; i < trail_.size(); ++i) {
          command["trail_mm"].push_back(trail_[i]);
        }
      }
    }
  }
  pending_ = {action, 0, {}, command.dump(), base_->world_hash, base_->revision};
}

void Controls::viewport() {
  const auto& io = ImGui::GetIO();
  if (state_.paused || (io.WantCaptureMouse && !base_)) {
    return;
  }
  const View view(state_.camera, io.DisplaySize);
  const auto mouse = io.MousePos;
  const bool right = ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0);
  const bool middle = ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0);
  if (!base_ && io.MouseWheel != 0 && (io.KeyCtrl || io.KeyShift) && panel_ == Panel::brush) {
    const auto steps = static_cast<int>(std::lround(io.MouseWheel * 100));
    if (io.KeyCtrl) {
      radius_ = std::clamp(radius_ + steps * 2, 1000, 12000);
    } else if (lake_) {
      water_ = std::clamp(water_ + steps, -16000, 0);
    } else {
      strength_ = std::clamp(strength_ + steps, 50, 4000);
    }
  } else if (!base_ && (right || middle || io.MouseWheel != 0)) {
    const auto delta = right || middle ? io.MouseDelta : ImVec2{};
    if (delta.x != 0 || delta.y != 0 || io.MouseWheel != 0) {
      send(Action::camera);
      pending_.camera =
          navigate(state_, view, delta, io.MouseWheel, middle || (right && io.KeyShift));
    }
    return;
  }
  if (state_.playing || panel_ != Panel::brush) {
    return;
  }
  if (mouse.x != picked_mouse_.x || mouse.y != picked_mouse_.y || picked_ != state_.scene ||
      picked_camera_.eye != state_.camera.eye || picked_camera_.target != state_.camera.target ||
      picked_camera_.vertical_fov_deg != state_.camera.vertical_fov_deg) {
    picked_ = state_.scene;
    picked_mouse_ = mouse;
    picked_camera_ = state_.camera;
    hit_.reset();
    if (mouse.x >= 0 && mouse.y >= 0 && mouse.x < io.DisplaySize.x && mouse.y < io.DisplaySize.y) {
      hit_ = picked_->raycast(view.eye, view.ray(mouse), render::far_m);
    }
  }
  if (hit_) {
    const auto color = lake_    ? IM_COL32(112, 210, 255, 255)
                       : lower_ ? IM_COL32(255, 178, 99, 255)
                                : IM_COL32(140, 255, 222, 255);
    outline(view, *hit_, lake_ && level_ ? .45F : static_cast<float>(radius_) * .001F, color);
    if (!base_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      base_ = state_.scene;
      id_ = state_.next_id;
      lake_id_.clear();
      trail_.clear();
    }
    if (base_) {
      const auto count = trail_.size();
      sample(hit_->position);
      if (count != trail_.size()) {
        stroke(Action::preview);
      }
    }
  }
  if (base_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    stroke(Action::commit);
    base_.reset();
    trail_.clear();
  }
}
} // namespace wind::editor
