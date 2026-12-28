#include "controls.hpp"
#include "view.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string_view>

namespace wind::editor {
namespace {
using Json = nlohmann::json;
using capture::Action;
using placement::PlacementCode;
using placement::Prop;
constexpr auto ink = IM_COL32(9, 31, 37, 240);
constexpr auto mint = IM_COL32(99, 255, 201, 255);
constexpr auto gold = IM_COL32(255, 185, 69, 255);
constexpr auto invalid = IM_COL32(255, 98, 69, 255);

std::string_view code(PlacementCode result) {
  switch (result) {
  case PlacementCode::OK:
    return "OK";
  case PlacementCode::UNDERWATER:
    return "UNDERWATER";
  case PlacementCode::TOO_STEEP:
    return "TOO_STEEP";
  case PlacementCode::OVERLAP:
    return "OVERLAP";
  case PlacementCode::NO_CROSSING:
    return "NO_CROSSING";
  case PlacementCode::INVALID_BANKS:
    return "INVALID_BANKS";
  case PlacementCode::CAPACITY:
    return "PLACEMENT_CAPACITY";
  default:
    return "OUT_OF_BOUNDS";
  }
}

Vec3 surface(const world::Snapshot& scene, Vec3 point) {
  for (const auto& lake : scene.lakes) {
    if (lake.center.z > point.z &&
        std::hypot(point.x - lake.center.x, point.y - lake.center.y) < lake.radius) {
      point.z = lake.center.z;
    }
  }
  return point;
}

// The pickable water surface is closer than the solid ray hit. Pick the visible plane
// and let the shared placement code project that XY back to the real bed.
Vec3 pick(const world::Snapshot& scene, const View& view, ImVec2 mouse, const world::Hit& hit) {
  const auto direction = unit(view.ray(mouse));
  auto nearest = hit.distance;
  auto point = hit.position;
  if (direction.z < -.0001F) {
    for (const auto& lake : scene.lakes) {
      const auto t = (lake.center.z - view.eye.z) / direction.z;
      if (t <= 0 || t >= nearest) {
        continue;
      }
      const auto water = view.eye + direction * t;
      if (std::hypot(water.x - lake.center.x, water.y - lake.center.y) < lake.radius) {
        nearest = t;
        point = water;
      }
    }
  }
  return point;
}

void pin(ImDrawList& pen, ImVec2 at, float scale, ImU32 color, bool selected) {
  const auto r = (selected ? 7.0F : 5.0F) * scale;
  pen.AddCircleFilled(at, r + 1.6F * scale, ink);
  pen.AddCircleFilled(at, r, color);
  pen.AddCircleFilled(at, r * .48F, ink);
}

void face(ImDrawList& pen, const View& view, Vec3 a, Vec3 b, Vec3 c, Vec3 d, ImU32 color,
          float scale) {
  const auto x = view.project(a), y = view.project(b), z = view.project(c), w = view.project(d);
  if (!x || !y || !z || !w) {
    return;
  }
  pen.AddQuadFilled(*x, *y, *z, *w, (color & 0x00ffffffU) | 0x55000000U);
  pen.AddQuad(*x, *y, *z, *w, color, scale);
}

void box(ImDrawList& pen, const View& view, const placement::ColliderBox& body, ImU32 color,
         float scale) {
  const auto point = [&](double x, double y, double z) {
    const auto& c = body.center_m;
    const auto& a = body.axis_x;
    const auto& h = body.half_extents_m;
    return Vec3{static_cast<float>(c.x + a.x * h.x * x - a.y * h.y * y),
                static_cast<float>(c.y + a.y * h.x * x + a.x * h.y * y),
                static_cast<float>(c.z + h.z * z)};
  };
  face(pen, view, point(-1, -1, 1), point(-1, 1, 1), point(1, 1, 1), point(1, -1, 1), color, scale);
  face(pen, view, point(-1, -1, -1), point(-1, -1, 1), point(1, -1, 1), point(1, -1, -1), color,
       scale);
}

std::array<int, 3> coordinates(Vec3 position) {
  return {mm(position.x), mm(position.y), mm(position.z)};
}
} // namespace

bool Controls::has_bridge() const noexcept {
  return std::ranges::any_of(state_.scene->placements,
                             [](const auto& item) { return item.prefab == "timber-bridge"; });
}

const world::Path* Controls::selected_path() const noexcept {
  const auto& paths = state_.scene->paths;
  const auto path = std::ranges::find(paths, route_, &world::Path::id);
  return path == paths.end() ? nullptr : &*path;
}

void Controls::path_command(Action action) {
  Json command{
      {"schema", 1}, {"id", id_}, {"op", "path"}, {"points_mm", trail_}, {"width_mm", width_mm_}};
  if (const auto* path = selected_path()) {
    command["replace_id"] = path->id;
  }
  pending_ = {action, 0, {}, command.dump(), base_->world_hash, base_->revision};
}

void Controls::path_handles(const View& view, ImVec2 mouse) {
  auto& pen = *ImGui::GetBackgroundDrawList();
  const auto& scene = *state_.scene;
  const bool over_ui = ImGui::GetIO().WantCaptureMouse && !base_;
  if (knots_scene_ != state_.scene) {
    knots_.clear();
    knots_scene_ = state_.scene;
    for (std::size_t i = 0; i < scene.paths.size(); ++i) {
      const auto& path = scene.paths[i];
      const auto samples = state_.layout->paths[i].samples();
      // Projected samples include every control. Cache only on a new revision.
      for (std::size_t j = 0; j < path.points.size(); ++j) {
        const auto [x, y] = path.points[j];
        const auto nearest = std::ranges::min_element(samples, {}, [&](const auto& sample) {
          const auto p = sample.position_m;
          return (p.x - x) * (p.x - x) + (p.y - y) * (p.y - y);
        });
        if (nearest != samples.end()) {
          knots_.push_back({i, j, surface(scene, nearest->position_m)});
        }
      }
    }
  }
  const Knot* picked = nullptr;
  auto best = 12 * scale_;
  for (const auto& knot : knots_) {
    const bool current = scene.paths[knot.path].id == route_;
    const bool moving = current && dragging_ == knot.index;
    const auto at = view.project(moving && cursor_m_ ? *cursor_m_ : knot.position);
    if (!at) {
      continue;
    }
    const auto distance = std::hypot(at->x - mouse.x, at->y - mouse.y);
    if (!over_ui && distance < best) {
      best = distance;
      picked = &knot;
    }
    pin(pen, *at, scale_, current ? mint : IM_COL32(240, 249, 242, 255),
        moving || (!over_ui && distance < 12 * scale_));
  }
  if (first_) {
    if (const auto start = view.project(*first_)) {
      if (cursor_m_ && !over_ui) {
        pen.AddLine(*start, mouse, ink, 4 * scale_);
        pen.AddLine(*start, mouse, mint, 1.8F * scale_);
      }
      pin(pen, *start, scale_, mint, true);
    }
  }
  if (over_ui) {
    return;
  }
  if (cursor_m_ && !picked && !base_) {
    pen.AddCircle(mouse, 6 * scale_, ink, 0, 3 * scale_);
    pen.AddCircle(mouse, 6 * scale_, mint, 0, 1.5F * scale_);
  }
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !base_) {
    id_ = state_.next_id;
    if (picked) {
      const auto& path = scene.paths[picked->path];
      route_ = path.id;
      width_mm_ = mm(path.width);
      first_.reset();
      dragging_ = picked->index;
    }
    if (!cursor_m_ && !picked) {
      return;
    }
    const auto* path = selected_path();
    const auto p = cursor_m_.value_or(Vec3{});
    const Point point{mm(p.x), mm(p.y)};
    trail_.clear();
    if (path) {
      for (const auto& knot : path->points) {
        trail_.push_back({mm(knot[0]), mm(knot[1])});
      }
    } else if (first_) {
      trail_.push_back({mm(first_->x), mm(first_->y)});
    } else {
      layout_.gesture = "path_start";
      first_ = p;
      return;
    }
    base_ = state_.scene;
    if (!picked) {
      trail_.push_back(point);
      path_command(Action::commit);
      if (!path) {
        route_ = id_;
      }
      first_.reset();
      base_.reset();
      trail_.clear();
    }
  }
  if (!dragging_ || !base_) {
    return;
  }
  const auto moving_index = *dragging_;
  auto& point = trail_.at(moving_index);
  if (cursor_m_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2 * scale_)) {
    const Point next{mm(cursor_m_->x), mm(cursor_m_->y)};
    if (next != point) {
      point = next;
      path_command(Action::preview);
    }
  }
  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    const auto* path = selected_path();
    if (!cursor_m_ || !path || base_ != state_.scene || ImGui::GetIO().WantCaptureMouse) {
      cancel();
      return;
    }
    const auto& old = path->points.at(moving_index);
    // The final position may be carried only by the release event.
    const auto delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 2 * scale_);
    point = {mm(cursor_m_->x), mm(cursor_m_->y)};
    if ((delta.x == 0 && delta.y == 0) || point == Point{mm(old[0]), mm(old[1])}) {
      cancel();
      return;
    }
    path_command(Action::commit);
    dragging_.reset();
    base_.reset();
    trail_.clear();
  }
}

void Controls::place(const View& view, ImVec2 mouse) {
  const auto& scene = *state_.scene;
  const bool bridge = prop_ == Prop::bridge;
  const bool ball = prop_ == Prop::ball;
  if (!cursor_m_) {
    return;
  }
  if (cursor_dirty_) {
    const auto prev = proposal_;
    proposal_ = state_.layout->preview(scene, prop_, *cursor_m_);
    if (bridge && proposal_.code != PlacementCode::NO_CROSSING &&
        (!ghost_valid_ || prev.foot_m != proposal_.foot_m || prev.end_m != proposal_.end_m)) {
      const auto a = proposal_.foot_m, b = proposal_.end_m;
      ghost_valid_ = static_cast<bool>(ghost_.reset(a, b, placement::timber_spec(a, b)));
    }
    if (!bridge || proposal_.code == PlacementCode::NO_CROSSING) {
      ghost_valid_ = false;
    }
  }
  const auto a = proposal_.foot_m;
  const auto b = proposal_.end_m;
  cursor_.result = code(proposal_.code);
  cursor_.foot_m = a;
  cursor_.end_m = b;
  cursor_.center_m = proposal_.center_m;
  if (placed_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    placed_ = false;
  }
  if (placed_) {
    return;
  }
  auto& pen = *ImGui::GetBackgroundDrawList();
  const auto color = proposal_ ? mint : invalid;
  const bool submerged = proposal_.code == PlacementCode::UNDERWATER && !bridge;
  if (submerged) {
    // The failed bed contact is hidden by the water plane.
    pen.AddCircle(mouse, 17 * scale_, color, 36, 2 * scale_);
  } else if (bridge && ghost_valid_) {
    for (const auto& block : ghost_.abutments()) {
      box(pen, view, block, color, scale_);
    }
    for (const auto& beam : ghost_.colliders()) {
      box(pen, view, beam.box, proposal_ && beam.plank == placement::weak_plank ? gold : color,
          scale_);
    }
    if (const auto end = view.project(b)) {
      pin(pen, *end, scale_, color, false);
    }
  } else if (ball) {
    const auto center = proposal_.center_m;
    if (const auto at = view.project(center)) {
      const auto radius =
          placement::ball_radius_m * view.focus / dot(center - view.eye, view.forward);
      pen.AddCircleFilled(*at, radius,
                          proposal_ ? IM_COL32(72, 235, 192, 105) : IM_COL32(253, 95, 61, 95));
      pen.AddCircle(*at, radius, color, 48, 1.75F * scale_);
      pen.AddEllipse(*at, {radius, radius * .32F}, color, .42F, 36, scale_);
    }
  } else if (!bridge) {
    const auto hull = placement::rock_points(a);
    for (std::size_t i = 0; i < 8; ++i) {
      const auto j = (i + 1) % 8;
      face(pen, view, hull[i], hull[j], hull[j + 8], hull[i + 8], color, scale_);
      face(pen, view, hull[8 + i], hull[8 + j], hull[16 + j], hull[16 + i], color, scale_);
    }
  }
  if (!submerged) {
    if (const auto foot = view.project(a)) {
      pin(pen, *foot, scale_, color, false);
    }
  }
  if (!proposal_) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      layout_.gesture = "rejected_placement";
    }
    const float r = 7 * scale_;
    pen.AddCircleFilled(mouse, r * 1.6F, ink);
    pen.AddLine({mouse.x - r, mouse.y - r}, {mouse.x + r, mouse.y + r}, color, 2.4F * scale_);
    pen.AddLine({mouse.x - r, mouse.y + r}, {mouse.x + r, mouse.y - r}, color, 2.4F * scale_);
    return;
  }
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    return;
  }
  Json command{{"schema", 1},
               {"op", "place"},
               {"id", state_.next_id},
               {"prefab", cursor_.tool},
               {"position_mm", coordinates(a)}};
  if (bridge) {
    command["end_mm"] = coordinates(b);
  }
  if (ball) {
    command["anchor"] = "ground";
    const auto it = std::ranges::find(scene.placements, "jolt-ball", &world::Placement::prefab);
    if (it != scene.placements.end()) {
      command["replace_id"] = it->id;
    }
  }
  pending_ = {Action::commit, 0, {}, command.dump(), scene.world_hash, scene.revision};
  placed_ = true;
  placed_at_ = scene.revision + 1;
}

void Controls::construct(const View& view, ImVec2 mouse) {
  if (cursor_dirty_) {
    cursor_m_.reset();
    if (hit_) {
      cursor_m_ = pick(*state_.scene, view, mouse, *hit_);
    }
  }
  if (panel_ == Panel::path) {
    path_handles(view, mouse);
  } else {
    place(view, mouse);
  }
  cursor_dirty_ = false;
}
} // namespace wind::editor
