#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>
#include <wind/world/world.hpp>

namespace wind::sim::detail {
inline world::Vec3 narrow(nature::Vec3 v) {
  return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

inline Box box(const placement::ColliderBox& p, bool releasable = false) {
  return {narrow(p.center_m), narrow(p.half_extents_m),
          static_cast<float>(std::atan2(p.axis_x.y, p.axis_x.x)), releasable};
}

struct Decks {
  static constexpr auto count = placement::BridgeAssembly::plank_count;
  std::array<placement::BridgeAssembly, placement::max_bridges> bridges;
  std::array<SupportContact, placement::max_bridges * count> contacts;
  std::array<PlankPose, placement::max_bridges * count> poses;
  std::vector<WaterPlane> water;
  std::unique_ptr<nature::LakeWaveField> waves;
  Status advance_water() {
    if (waves && !waves->step(nature::WindField{})) {
      return {Error::update, "Lake propagation failed"};
    }
    return {};
  }
  std::size_t size{};

  Status build(Simulation& sim, const world::Placement& item, float timber_kg_m3) {
    if (size == bridges.size()) {
      return {Error::capacity, "Too many bridges"};
    }
    auto& deck = bridges[size];
    const auto spec = placement::timber_spec(item.position, item.end);
    if (auto result = deck.reset(item.position, item.end, spec); !result) {
      return {Error::invalid_mesh, result.message};
    }
    for (const auto& bank : deck.abutments()) {
      if (auto body = sim.add_box(box(bank)); !body) {
        return body.status;
      }
    }
    for (const auto& beam : deck.colliders()) {
      auto wood = box(beam.box, beam.plank == spec.sacrificial);
      wood.density_kg_m3 = timber_kg_m3;
      auto body = sim.add_box(wood);
      if (!body) {
        return body.status;
      }
      contacts[size * count + beam.plank].body = std::move(body.value);
    }
    ++size;
    return {};
  }

  Status read(const Simulation& sim) {
    for (std::size_t i = 0; i < size * count; ++i) {
      auto& pose = poses[i];
      const auto body = sim.sample(contacts[i].body);
      const auto rotation = sim.rotation(contacts[i].body);
      if (!body || !rotation) {
        return {Error::stale_handle, "Lost plank during preview"};
      }
      pose.body = body.value;
      pose.rotation = rotation.value;
    }
    return {};
  }

  Status step(Simulation& sim, const BodyHandle& sphere, ContactImpulse* terrain = nullptr) {
    if (auto status = sim.step(sphere, std::span(contacts).first(size * count), water, terrain);
        !status) {
      return status;
    }
    if (auto status = advance_water(); !status) {
      return status;
    }
    return apply(sim);
  }

  Status apply(Simulation& sim) {
    for (std::size_t i = 0; i < size; ++i) {
      auto& deck = bridges[i];
      std::array<placement::MovingLoad, count> loads{};
      std::size_t active = 0;
      for (const auto& beam : deck.colliders()) {
        const auto& hit = contacts[i * count + beam.plank];
        if (hit.impulse_ns <= 0) {
          continue;
        }
        // Jolt's real contact selects the body. Project onto its nominal
        // top and clamp float roundoff at shared edges toward this beam.
        const auto& b = beam.box;
        const auto u = b.axis_x;
        const auto dx = hit.point_m.x - b.center_m.x;
        const auto dy = hit.point_m.y - b.center_m.y;
        const auto x = std::clamp(dx * u.x + dy * u.y, -b.half_extents_m.x, b.half_extents_m.x);
        const auto y = std::clamp(dy * u.x - dx * u.y, -b.half_extents_m.y, b.half_extents_m.y);
        loads[active++] = {{b.center_m.x + x * u.x - y * u.y, b.center_m.y + x * u.y + y * u.x,
                            b.center_m.z + b.half_extents_m.z},
                           0,
                           hit.impulse_ns};
      }
      if (auto result = deck.step(std::span(loads).first(active)); !result) {
        return {Error::update, result.message};
      }
      for (std::size_t j = 0; j < count; ++j) {
        auto& pose = poses[i * count + j];
        const auto& plank = deck.planks()[j];
        pose.deflection_m = plank.beam.midspan_deflection_m;
        pose.impulse_ns = contacts[i * count + j].impulse_ns;
        if (!plank.broken) {
          pose.stress_pa = plank.beam.peak_stress_pa;
        }
      }
      for (const auto& event : deck.events()) {
        const auto index = i * count + event.plank;
        if (auto status = sim.release_box(contacts[index]); !status) {
          return status;
        }
        auto& pose = poses[index];
        pose.fracture_tick = event.tick;
        pose.fracture_impulse_ns = contacts[index].impulse_ns;
        pose.stress_pa = event.at_failure.peak_stress_pa;
      }
    }
    return read(sim);
  }
};

// Rasterize the authored water triangles once. Never infer the wet mask
// from a terrain height array or extend a disk through a dry bank.
inline Status build_water(Decks& decks, const world::Snapshot& snapshot) {
  if (snapshot.lakes.empty()) {
    return {};
  }
  const auto& pond = snapshot.lakes.front();
  constexpr std::size_t n = 144;
  const double dx = std::max(.05, 2. * pond.radius / (n - 2));
  nature::LakeGrid grid{
      n, n, {pond.center.x - n * .5 * dx, pond.center.y - n * .5 * dx}, dx, pond.center.z};
  std::vector<double> depth(n * n);
  for (const auto& chunk : snapshot.chunks) {
    for (const auto& triangle : chunk->water) {
      const auto& [a, b, c] = triangle;
      if (a.position.z != pond.center.z) {
        continue;
      }
      const auto point = [&](world::Vec3 v) {
        return nature::Vec2{(v.x - grid.origin_m.x) / dx - .5, (v.y - grid.origin_m.y) / dx - .5};
      };
      const auto u = point(a.position), v = point(b.position), w = point(c.position);
      const auto edge = [](nature::Vec2 l, nature::Vec2 r, nature::Vec2 p) {
        return (r.x - l.x) * (p.y - l.y) - (r.y - l.y) * (p.x - l.x);
      };
      const auto area = edge(u, v, w);
      if (std::abs(area) < 1e-10) {
        continue;
      }
      const auto first = [](double x) {
        return static_cast<std::size_t>(std::max(0., std::ceil(x)));
      };
      for (auto y = first(std::min({u.y, v.y, w.y}));
           y < n && static_cast<double>(y) <= std::max({u.y, v.y, w.y}); ++y) {
        for (auto x = first(std::min({u.x, v.x, w.x}));
             x < n && static_cast<double>(x) <= std::max({u.x, v.x, w.x}); ++x) {
          const nature::Vec2 p{static_cast<double>(x), static_cast<double>(y)};
          const auto l = edge(v, w, p) / area, m = edge(w, u, p) / area, r = 1 - l - m;
          if (std::min({l, m, r}) >= -1e-8) {
            const auto d = l * a.depth_m + m * b.depth_m + r * c.depth_m;
            if (d > .003) {
              depth[y * n + x] = std::min(d, 100.);
            }
          }
        }
      }
    }
  }
  decks.waves = std::make_unique<nature::LakeWaveField>();
  if (!decks.waves->reset(grid, depth)) {
    return {Error::initialization, "Invalid pond"};
  }
  for (const auto& lake : snapshot.lakes) {
    decks.water.push_back({lake.center, lake.radius, &lake == &pond ? decks.waves.get() : nullptr});
  }
  return {};
}

inline Status build_scene(Simulation& sim, const world::Snapshot& snapshot, float timber_kg_m3,
                          std::array<BodyHandle, Simulation::terrain_capacity>& ground,
                          Decks* decks) {
  for (std::size_t i = 0; i < ground.size(); ++i) {
    if (!snapshot.chunks[i]) {
      return {Error::invalid_mesh, "Missing terrain chunk"};
    }
    auto collider = sim.add_terrain(*snapshot.chunks[i]);
    if (!collider) {
      return collider.status;
    }
    ground[i] = std::move(collider.value);
  }
  if (decks) {
    if (auto result = build_water(*decks, snapshot); !result) {
      return result;
    }
  }
  for (const auto& item : snapshot.placements) {
    if (item.prefab == "timber-bridge") {
      if (auto status = decks->build(sim, item, timber_kg_m3); !status) {
        return status;
      }
    } else if (item.prefab == "rock") {
      const auto hull = placement::rock_points(item.position);
      if (auto result = sim.add_hull(hull); !result) {
        return result.status;
      }
    }
  }
  if (decks) {
    if (auto status = decks->read(sim); !status) {
      return status;
    }
  }
  return {};
}
} // namespace wind::sim::detail
