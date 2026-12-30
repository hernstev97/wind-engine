#include "error.hpp"
#include "geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>

namespace wind::render::detail {
namespace {
constexpr Vec3 up{0, 0, 1};
constexpr Surface gravel{{.44F, .31F, .166F}, .91F};
constexpr Surface amber{{1.0F, .40F, .016F}, .56F, .85F};
constexpr Surface chalk{{1.0F, .87F, .44F}, .63F, .45F};
constexpr Surface granite{{.24F, .245F, .225F}, .79F};

Vec3 narrow(nature::Vec3 p) {
  return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
}

struct Part {
  Geometry& scene;
  std::uint32_t id;
  std::uint32_t start{static_cast<std::uint32_t>(scene.vertices.size())};

  void finish(std::uint32_t transform = 0) const {
    const auto vertices = std::span(scene.vertices).subspan(start);
    if (vertices.empty()) {
      return;
    }
    Vec3 lo = vertices.front().position;
    Vec3 hi = lo;
    for (const auto& v : vertices) {
      const auto p = v.position;
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const auto half = (hi - lo) * .5F;
    const auto radius = std::sqrt(dot(half, half)) + (transform ? .2F : 0.0F);
    scene.draws.push_back(
        {lo + half, radius, start, static_cast<std::uint32_t>(vertices.size()), transform, 0});
  }

  void triangle(Vec3 a, Vec3 b, Vec3 c, Surface surface, float material) const {
    const auto n = unit(cross(b - a, c - a));
    for (const auto p : {a, b, c}) {
      scene.vertices.push_back({p, n, surface, id, {}, 0, {}, {0, 0, 0, material}});
    }
  }

  void marker(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Surface surface) const {
    for (const auto p : {a, b, c, a, c, d}) {
      scene.vertices.push_back({p, up, surface, id, {}, 0});
    }
  }
};

// Follow the actual sampled arc, including turns. Fragments outside the wet
// polygon are occluded by the dry terrain. No vertex is lifted above the lake.
void crossing(const Part& part, const world::Snapshot& snapshot, const placement::PathSpline& path,
              const placement::BridgeSpan& wet) {
  const auto samples = path.samples();
  const auto first =
      std::ranges::upper_bound(samples, wet.begin_mm, {}, &placement::PathSample::arc_mm);
  for (auto it = first; it != samples.end() && (it - 1)->arc_mm < wet.end_mm; ++it) {
    const auto& a = *(it - 1);
    const auto& b = *it;
    const auto delta = b.position_m - a.position_m;
    const auto side = unit(cross(up, delta));
    const float half = static_cast<float>(a.width_mm) * .0005F;
    const auto mid = a.position_m + delta * .5F;
    std::optional<float> level;
    for (const auto& lake : snapshot.lakes) {
      if (std::hypot(mid.x - lake.center.x, mid.y - lake.center.y) <= lake.radius + half &&
          (!level || *level < lake.center.z)) {
        level = lake.center.z;
      }
    }
    if (!level) {
      continue;
    }
    const auto from = std::max(a.arc_mm, wet.begin_mm);
    const auto to = std::min(b.arc_mm, wet.end_mm);
    const auto point = [&](double s, float offset) {
      auto p = a.position_m + delta * static_cast<float>((s - a.arc_mm) / (b.arc_mm - a.arc_mm)) +
               side * offset;
      p.z = *level;
      return p;
    };
    // Two dashed margins remain visible from above after construction.
    constexpr double pitch = 650;
    const auto edge = std::max(half, placement::deck_half_width_m + .26F);
    const auto first_dash = static_cast<std::size_t>((from - wet.begin_mm) / pitch);
    const auto end_dash = static_cast<std::size_t>(std::ceil((to - wet.begin_mm) / pitch));
    for (auto dash = first_dash; dash < end_dash; ++dash) {
      const auto s = wet.begin_mm + pitch * static_cast<double>(dash);
      const auto lo = std::max(from, s), hi = std::min(to, s + 435);
      if (hi <= lo) {
        continue;
      }
      for (float y : {-edge, edge}) {
        part.marker(point(lo, y - .084F), point(hi, y - .084F), point(hi, y + .084F),
                    point(lo, y + .084F), amber);
      }
    }
  }
  // Keep the side markings, but retire the central direction signs once
  // a deck spans this crossing. The space below a released beam stays clear.
  for (const auto& item : snapshot.placements) {
    if (item.prefab != "timber-bridge") {
      continue;
    }
    const auto near_bank = [](Vec3 a, Vec3 b) {
      return std::hypot(a.x - b.x, a.y - b.y) <= placement::landing_m + .1F;
    };
    if ((near_bank(item.position, wet.begin_m) && near_bank(item.end, wet.end_m)) ||
        (near_bank(item.position, wet.end_m) && near_bank(item.end, wet.begin_m))) {
      return;
    }
  }
  for (std::size_t i = 0;; ++i) {
    const auto s = wet.begin_mm + 410 + 925 * static_cast<double>(i);
    if (s + 175 >= wet.end_mm) {
      break;
    }
    const auto it = std::ranges::lower_bound(samples, s, {}, &placement::PathSample::arc_mm);
    if (it == samples.begin() || it == samples.end()) {
      continue;
    }
    const auto& a = *(it - 1);
    const auto d = it->position_m - a.position_m;
    auto p = a.position_m + d * static_cast<float>((s - a.arc_mm) / (it->arc_mm - a.arc_mm));
    for (const auto& lake : snapshot.lakes) {
      if (std::hypot(p.x - lake.center.x, p.y - lake.center.y) >= lake.radius) {
        continue;
      }
      p.z = lake.center.z;
      const auto y = unit(cross(up, d));
      const auto x = cross(y, up);
      const auto left = p - y * .61F;
      const auto tip = p + x * .29F;
      const auto right = p + y * .61F;
      const auto offset = x * .155F;
      part.marker(left, left + offset, tip + offset, tip, chalk);
      part.marker(tip, tip + offset, right + offset, right, chalk);
      break;
    }
  }
}

// Eight edges give each beam its own bevel highlights. Subdivision keeps
// the two supported ends fixed while the intermediate sections deflect.
void board(const Part& part, const placement::PlankCollider& plank) {
  const auto& box = plank.box;
  const auto half = narrow(box.half_extents_m);
  const auto angle = static_cast<float>(std::atan2(box.axis_x.y, box.axis_x.x)) * .5F;
  part.scene.rest.push_back({narrow(box.center_m), 0, {0, 0, std::sin(angle), std::cos(angle)}});
  const auto slot = static_cast<std::uint32_t>(part.scene.rest.size());
  const bool weak = plank.plank == placement::weak_plank;
  constexpr std::array<Vec3, 6> wood{{{.66F, .158F, .041F},
                                      {.39F, .195F, .072F},
                                      {.51F, .291F, .119F},
                                      {.31F, .142F, .056F},
                                      {.48F, .238F, .075F},
                                      {.40F, .206F, .087F}}};
  const Surface timber{wood[plank.plank], .61F};
  const auto face = [&](Vec3 a, Vec3 b, Vec3 c) {
    const auto n = unit(cross(b - a, c - a));
    for (const auto p : {a, b, c}) {
      part.scene.vertices.push_back(
          {p,
           n,
           timber,
           part.id,
           {half.x, 0, 0},
           -2.0F - static_cast<float>(slot),
           {p.x, p.y},
           {half.x, static_cast<float>(plank.plank), weak ? 1.0F : 0.0F, -3.0F}});
    }
  };
  const auto ring = [half](float x) {
    constexpr float cut = .012F;
    const auto w = half.y, h = half.z;
    return std::array<Vec3, 8>{{{x, -w + cut, -h},
                                {x, w - cut, -h},
                                {x, w, -h + cut},
                                {x, w, h - cut},
                                {x, w - cut, h},
                                {x, -w + cut, h},
                                {x, -w, h - cut},
                                {x, -w, -h + cut}}};
  };
  auto from = ring(-half.x);
  constexpr unsigned divisions = 24;
  for (unsigned i = 1; i <= divisions; ++i) {
    const auto to = ring(std::lerp(-half.x, half.x, static_cast<float>(i) / divisions));
    for (std::size_t j = 0; j < from.size(); ++j) {
      const auto k = (j + 1) % from.size();
      face(from[j], from[k], to[k]);
      face(from[j], to[k], to[j]);
      if (i == 1) {
        face({-half.x, 0, 0}, from[k], from[j]);
      }
      if (i == divisions) {
        face({half.x, 0, 0}, to[j], to[k]);
      }
    }
    from = to;
  }
  part.finish(slot + 1);
}

// The two bearing pads are fixed, jointed stone. Their top and inside
// edges coincide with the Jolt boxes; the open gap is free of crossbars.
void landing(const Part& part, const placement::ColliderBox& box) {
  const auto along = narrow(box.axis_x), across = cross(up, along);
  const auto half = narrow(box.half_extents_m);
  const auto center = narrow(box.center_m);
  const auto block = [&](float x0, float x1, float y0, float y1, float value) {
    const Surface stone{{.22F * value, .208F * value, .179F * value}, .88F};
    const auto point = [&](float x, float y, float z) {
      return center + along * x + across * y + up * z;
    };
    const auto ring = [&](float z, float bevel) {
      return std::array{point(x0 + bevel, y0 + bevel, z), point(x1 - bevel, y0 + bevel, z),
                        point(x1 - bevel, y1 - bevel, z), point(x0 + bevel, y1 - bevel, z)};
    };
    const auto bottom = ring(-half.z - .15F, 0);
    const auto shoulder = ring(half.z - .022F, 0);
    const auto top = ring(half.z, .019F);
    const auto join = [&](const auto& low, const auto& high) {
      for (std::size_t j = 0; j < 4; ++j) {
        const auto k = (j + 1) % 4;
        part.triangle(low[j], low[k], high[k], stone, -4);
        part.triangle(low[j], high[k], high[j], stone, -4);
      }
    };
    join(bottom, shoulder);
    join(shoulder, top);
    part.triangle(top[0], top[1], top[2], stone, -4);
    part.triangle(top[0], top[2], top[3], stone, -4);
  };
  for (unsigned row = 0; row < 3; ++row) {
    const auto start = half.x * (-1 + static_cast<float>(row) * 2 / 3);
    const auto end = start + 2 * half.x / 3;
    const auto mid = row == 1 ? .40F : -.24F;
    block(start, end, -half.y, mid, row == 1 ? .82F : 1.12F);
    block(start, end, mid, half.y, row == 1 ? 1.05F : .92F);
  }
}
} // namespace

void add_routes(Geometry& scene, const Frame& frame) {
  if (frame.snapshot.paths.empty()) {
    return;
  }
  if (!frame.layout || frame.layout->paths.size() != frame.snapshot.paths.size()) {
    fail(3, "MISSING_LAYOUT", "A path needs a projected strip");
  }
  const auto shore_wetness = [&](Vec3 p) -> float {
    float wet = 0.0F;
    for (const auto& lake : frame.snapshot.lakes) {
      const float band = std::max(0.05F, static_cast<float>(lake.wet_band_mm) * 0.001F);
      const float dist = std::hypot(p.x - lake.center.x, p.y - lake.center.y);
      if (dist > lake.radius + band + 0.5F) {
        continue;
      }
      const float t = std::clamp((lake.center.z + band - p.z) / band, 0.0F, 1.0F);
      wet = std::max(wet, t);
    }
    return wet;
  };
  const auto joins_bridge = [&](Vec3 end_m) -> bool {
    for (const auto& placement : frame.snapshot.placements) {
      if (placement.prefab != "timber-bridge") {
        continue;
      }
      if (std::hypot(end_m.x - placement.position.x, end_m.y - placement.position.y) < 1.25F ||
          std::hypot(end_m.x - placement.end.x, end_m.y - placement.end.y) < 1.25F) {
        return true;
      }
    }
    return false;
  };
  for (const auto& route : frame.layout->paths) {
    if (frame.terrain.paths) {
      const Part strip{scene, path_id};
      const auto& mesh = route.strip();
      const auto samples = route.samples();
      const bool start_open = !samples.empty() && !joins_bridge(samples.front().position_m);
      const bool end_open = !samples.empty() && !joins_bridge(samples.back().position_m);
      const float total_arc_m =
          samples.empty() ? 0.0F : static_cast<float>(samples.back().arc_mm * 0.001);
      const auto path_uv = [&](Vec3 p) -> std::array<float, 2> {
        if (samples.size() < 2) {
          return {0.0F, 0.0F};
        }
        float best_d2 = std::numeric_limits<float>::max();
        float best_u = 0.0F;
        float best_s = 0.0F;
        float best_half_w = 0.5F;
        for (std::size_t i = 1; i < samples.size(); ++i) {
          const auto a = samples[i - 1].position_m;
          const auto b = samples[i].position_m;
          const float dx = b.x - a.x, dy = b.y - a.y;
          const float len2 = dx * dx + dy * dy;
          if (!(len2 > 1e-8F)) {
            continue;
          }
          const float t = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0F, 1.0F);
          const float px = a.x + t * dx, py = a.y + t * dy;
          const float rx = p.x - px, ry = p.y - py;
          const float d2 = rx * rx + ry * ry;
          if (d2 < best_d2) {
            best_d2 = d2;
            const float inv_len = 1.0F / std::sqrt(len2);
            const float cross_m = (rx * (-dy) + ry * dx) * inv_len;
            best_half_w = std::max(0.1F, static_cast<float>(samples[i - 1].width_mm) * 0.0005F);
            best_u = std::clamp(cross_m / best_half_w, -1.0F, 1.0F);
            best_s = static_cast<float>(
                std::lerp(samples[i - 1].arc_mm, samples[i].arc_mm, static_cast<double>(t)) *
                0.001);
          }
        }
        // Smoothly round-feather free meadow path endpoints so no straight rectangular mesh cap
        // shows, while keeping bridge-abutment joins full-width all the way under the stone
        // landing.
        const float cap_fade_m = std::max(0.55F, best_half_w * 0.95F);
        float cap_u = 0.0F;
        if (start_open) {
          cap_u = std::max(cap_u, std::clamp(1.0F - best_s / cap_fade_m, 0.0F, 1.0F));
        }
        if (end_open) {
          cap_u =
              std::max(cap_u, std::clamp(1.0F - (total_arc_m - best_s) / cap_fade_m, 0.0F, 1.0F));
        }
        const float radial_u = std::clamp(std::hypot(best_u, cap_u), 0.0F, 1.0F);
        return {std::copysign(radial_u, best_u), best_s};
      };
      for (const auto& tri : mesh.triangles) {
        for (auto index : tri) {
          const auto p = mesh.positions_m[index];
          scene.vertices.push_back({p,
                                    mesh.normals[index],
                                    gravel,
                                    path_id,
                                    {},
                                    0,
                                    path_uv(p),
                                    {},
                                    0.0F,
                                    shore_wetness(p)});
        }
      }
      strip.finish();
    }
    if (frame.terrain.crossings && frame.terrain.water) {
      const Part marks{scene, crossing_id};
      for (const auto& wet : route.crossings()) {
        crossing(marks, frame.snapshot, route, wet);
      }
      marks.finish();
    }
  }
}

void add_bridge(Geometry& scene, const world::Placement& item) {
  placement::BridgeAssembly deck;
  if (!deck.reset(item.position, item.end, placement::timber_spec(item.position, item.end))) {
    fail(3, "INVALID_BANKS", "Could not resolve bridge anchors");
  }
  const Part bearings{scene, object_id(item)};
  for (const auto& box : deck.abutments()) {
    landing(bearings, box);
  }
  bearings.finish();
  for (const auto& plank : deck.colliders()) {
    board({scene, plank_id(item, plank.plank)}, plank);
  }
}

void add_stone(Geometry& scene, const world::Placement& item) {
  const Part stone{scene, object_id(item)};
  const auto p = placement::rock_points(item.position);
  for (std::size_t i = 0; i < 8; ++i) {
    const auto j = (i + 1) % 8;
    for (std::size_t row : {0U, 8U}) {
      stone.triangle(p[row + i], p[row + j], p[row + j + 8], granite, -4);
      stone.triangle(p[row + i], p[row + j + 8], p[row + i + 8], granite, -4);
    }
    stone.triangle(item.position + up * .82F, p[16 + i], p[16 + j], granite, -4);
    stone.triangle(item.position - up * .16F, p[j], p[i], granite, -4);
  }
  stone.finish();
}
} // namespace wind::render::detail
