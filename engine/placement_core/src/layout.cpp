#include "geometry.hpp"
#include "surface.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <string_view>
#include <utility>
#include <wind/placement/layout.hpp>

namespace wind::placement {
namespace {
using detail::wide;
using world::Placement;
using world::Snapshot;
using world::Vec3;
using Code = PlacementCode;

float mm(float m) {
  return std::round(m * 1000.0F) / 1000.0F;
}

Vec3 offset(Vec3 p, Vec3 n) {
  return {p.x + n.x * ball_radius_m, p.y + n.y * ball_radius_m, p.z + n.z * ball_radius_m};
}

float radius(std::string_view prefab) {
  if (prefab == "timber-bridge") {
    return deck_half_width_m;
  }
  if (prefab == "rock") {
    return rock_radius_m;
  }
  if (prefab == "rotor" || prefab == "boulder_01") {
    return 1.3F;
  }
  return ball_radius_m;
}

double side(detail::Point a, detail::Point b, detail::Point p) {
  return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

// A disk for a prop, a conservative swept disk for a bridge. A pivot-only
// spacing check would let a rock or a second crossing pass through the deck.
bool overlaps(const Snapshot& scene, Vec3 start, Vec3 finish, float clearance,
              const Placement* skip) {
  const auto a = wide(start), b = wide(finish);
  for (const auto& other : scene.placements) {
    if (&other == skip) {
      continue;
    }
    const auto c = wide(other.prefab == "jolt-ball" ? ball_center(scene, other) : other.position);
    const auto d = other.prefab == "timber-bridge" ? wide(other.end) : c;
    const auto r = static_cast<double>(clearance) + radius(other.prefab);
    if ((side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0) ||
        std::min({segment_distance_sq(a, b, c), segment_distance_sq(a, b, d),
                  segment_distance_sq(c, d, a), segment_distance_sq(c, d, b)}) < r * r) {
      return true;
    }
  }
  return false;
}

PlacementResult ground(const Snapshot& scene, Vec3 p, double degrees) {
  return PropPlacer::place(scene, {mm(p.x), mm(p.y), 64}, {.max_slope_deg = degrees});
}

Proposal object(const Snapshot& scene, Prop prop, Vec3 cursor, const Placement* skip) {
  const auto hit = ground(scene, cursor, prop == Prop::rock ? 38 : 32);
  const auto p = hit.code == Code::OUT_OF_BOUNDS ? cursor : hit.anchor.position;
  const auto center = prop == Prop::ball ? offset(p, hit.anchor.normal) : p;
  const auto r = prop == Prop::rock ? rock_radius_m : ball_radius_m;
  Proposal result{hit.code, p, {}, center};
  if (hit && overlaps(scene, center, center, r, skip)) {
    result.code = Code::OVERLAP;
  }
  return result;
}

Proposal bridge(const Snapshot& scene, Vec3 a, Vec3 b, const Placement* skip) {
  const auto first = ground(scene, a, 34);
  const auto last = ground(scene, b, 34);
  Proposal result{first ? last.code : first.code, first.anchor.position, last.anchor.position};
  if (!result) {
    return result;
  }
  const auto length = detail::length_xy(wide(b) - wide(a));
  if (length < 2 * landing_m + 0.6 || length > 2 * landing_m + 12.0 ||
      std::abs(result.foot_m.z - result.end_m.z) > .40F) {
    result.code = Code::INVALID_BANKS;
  } else if (overlaps(scene, a, b, deck_half_width_m, skip)) {
    result.code = Code::OVERLAP;
  }
  return result;
}

Proposal crossing(const Snapshot& scene, const PathSpline& path, const BridgeSpan& wet) {
  const auto a = wide(wet.begin_m), b = wide(wet.end_m);
  const double chord = length_xy(b - a);
  if (chord < .6 || wet.begin_mm <= 0 || wet.end_mm >= path.samples().back().arc_mm) {
    return {Code::INVALID_BANKS, wet.begin_m, wet.end_m};
  }
  // Leave the unsupported span over the water. Landings reach back to
  // the dry bank. Quantize before casting so the click reproduces the preview.
  const auto approach = (b - a) * ((landing_m - 0.12) / chord);
  return bridge(scene, (a - approach).narrow(), (b + approach).narrow(), nullptr);
}

world::Status rejected(Code code, const Placement& item) {
  const char* name = "INVALID_ANCHOR";
  switch (code) {
  case Code::UNDERWATER:
    name = "UNDERWATER";
    break;
  case Code::OVERLAP:
    name = "OVERLAP";
    break;
  case Code::TOO_STEEP:
    name = "TOO_STEEP";
    break;
  case Code::INVALID_BANKS:
    name = "INVALID_BANKS";
    break;
  default:
    break;
  }
  return {2, name, "Expected a supported, clear placement", "/position_mm", item.id};
}

bool matches(Vec3 saved, Vec3 projected) {
  return std::hypot(saved.x - projected.x, saved.y - projected.y, saved.z - projected.z) <= .001F;
}
} // namespace

Vec3 ball_center(const Snapshot& scene, const Placement& item) noexcept {
  if (item.grounded) {
    if (const auto hit = ground(scene, item.position, 32)) {
      return offset(hit.anchor.position, hit.anchor.normal);
    }
  }
  return item.position;
}

std::array<Vec3, 24> rock_points(Vec3 foot) noexcept {
  std::array<Vec3, 24> points{
      {{-.52F, -.26F, -.16F}, {-.19F, -.48F, -.16F}, {.28F, -.44F, -.16F}, {.57F, -.16F, -.16F},
       {.56F, .25F, -.16F},   {.20F, .46F, -.16F},   {-.33F, .43F, -.16F}, {-.54F, .13F, -.16F},
       {-.57F, -.34F, .30F},  {-.24F, -.53F, .43F},  {.32F, -.51F, .27F},  {.69F, -.23F, .17F},
       {.61F, .28F, .32F},    {.22F, .56F, .38F},    {-.30F, .53F, .48F},  {-.70F, .08F, .19F},
       {-.42F, -.18F, .68F},  {-.25F, -.34F, .76F},  {.13F, -.29F, .82F},  {.40F, -.16F, .66F},
       {.34F, .22F, .74F},    {.12F, .32F, .83F},    {-.21F, .30F, .86F},  {-.39F, .14F, .71F}}};
  for (auto& p : points) {
    p = (wide(p) + wide(foot)).narrow();
  }
  return points;
}

Proposal Layout::preview(const Snapshot& scene, Prop prop, Vec3 cursor_m) const noexcept {
  if (prop != Prop::bridge) {
    const auto ball = std::ranges::find(scene.placements, "jolt-ball", &Placement::prefab);
    const auto* skip = prop == Prop::ball && ball != scene.placements.end() ? &*ball : nullptr;
    if (!skip && bodies >= max_bodies) {
      return {Code::CAPACITY, cursor_m};
    }
    return object(scene, prop, cursor_m, skip);
  }
  Proposal result{Code::NO_CROSSING, cursor_m};
  double best = 0;
  for (const auto& item : crossings) {
    const auto& route = paths[item.path];
    const auto& span = route.crossings()[item.span];
    const auto d = segment_distance_sq(wide(span.begin_m), wide(span.end_m), wide(cursor_m));
    const double reach = std::max(1.6, route.samples().front().width_mm / 2000.0);
    if (d <= reach * reach && (result.code == Code::NO_CROSSING || d < best)) {
      best = d;
      result = item.bridge;
    }
  }
  return result;
}

world::Status Layout::build(const Snapshot& scene) noexcept try {
  Layout next;
  std::size_t bridges = 0;
  next.bodies = scene.chunks.size();
  bool ball = false;
  for (const auto& item : scene.placements) {
    const bool deck = item.prefab == "timber-bridge";
    const bool rock = item.prefab == "rock";
    if (item.prefab == "jolt-ball" && std::exchange(ball, true)) {
      return {2, "MULTIPLE_BALLS", "Only one rolling preview per scene", "/prefab", item.id};
    }
    next.bodies += deck ? 8U : (rock || item.prefab == "jolt-ball" ? 1U : 0U);
    if ((deck && ++bridges > max_bridges) || next.bodies > max_bodies) {
      return {2, "PLACEMENT_CAPACITY", "Rigid body capacity exhausted", "/prefab", item.id};
    }
  }
  // Validate a newly appended prop before the structure it would intersect.
  // This preserves the cursor's actual diagnosis, e.g. water under a bridge.
  for (const auto& item : scene.placements | std::views::reverse) {
    const bool deck = item.prefab == "timber-bridge";
    const bool rock = item.prefab == "rock";
    if (!deck && !rock && !item.grounded) {
      continue;
    }
    const auto proposal = deck
                              ? bridge(scene, item.position, item.end, &item)
                              : object(scene, rock ? Prop::rock : Prop::ball, item.position, &item);
    if (!proposal || !matches(item.position, proposal.foot_m) ||
        (deck && !matches(item.end, proposal.end_m))) {
      return rejected(proposal.code, item);
    }
  }
  next.paths.resize(scene.paths.size());
  for (std::size_t i = 0; i < next.paths.size(); ++i) {
    auto& path = next.paths[i];
    if (const auto status = path.build(scene, scene.paths[i]); !status) {
      return {2, "INVALID_STRIP", std::string(status.message), "/points_mm", scene.paths[i].id};
    }
    for (std::size_t j = 0; j < path.crossings().size(); ++j) {
      auto proposal = crossing(scene, path, path.crossings()[j]);
      if (bridges == max_bridges || next.bodies + 8 > max_bodies) {
        proposal.code = Code::CAPACITY;
      }
      next.crossings.push_back({i, j, proposal});
    }
  }
  *this = std::move(next);
  return {};
} catch (...) {
  return {4, "CPU_BUDGET", "Could not build placement layout", {}, {}};
}
} // namespace wind::placement
