#pragma once

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <numbers>
#include <optional>
#include <wind/render/renderer.hpp>

namespace wind::editor {
using world::Vec3;
inline Vec3 operator+(Vec3 a, Vec3 b) {
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(Vec3 a, float b) {
  return {a.x * b, a.y * b, a.z * b};
}
inline float dot(Vec3 a, Vec3 b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline float length(Vec3 v) {
  return std::sqrt(dot(v, v));
}
inline Vec3 unit(Vec3 v) {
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

  [[nodiscard]] std::optional<ImVec2> project(Vec3 position) const {
    const auto offset = position - eye;
    const auto z = dot(offset, forward);
    if (z <= render::near_m || z >= render::far_m) {
      return {};
    }
    return ImVec2{middle.x + dot(offset, right) * focus / z,
                  middle.y - dot(offset, up) * focus / z};
  }

  [[nodiscard]] Vec3 ray(ImVec2 point) const {
    return forward * focus + right * (point.x - middle.x) + up * (middle.y - point.y);
  }
};

inline int mm(float component) {
  return std::clamp(static_cast<int>(std::lround(component * 1000)), -32000, 32000);
}
} // namespace wind::editor
