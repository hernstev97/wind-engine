#include "benchmark.hpp"

#include "failure.hpp"
#include "playback.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace wind::capture {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t lap = 300;
constexpr std::size_t runs = 6;
using Series = std::array<double, lap * runs>;

double percentile(Series values, std::size_t rank) {
  std::ranges::sort(values);
  return values[values.size() * rank / 100 - 1];
}

double ms(Clock::time_point begin) {
  return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
}

void checked(world::Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}

float distance(world::Vec3 a, world::Vec3 b) {
  return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

// Conservative horizontal clearance from the entire strip supporting the deck.
// Only a route that stays outside this strip can claim an unloaded bridge.
float clearance(const world::Placement& deck, world::Vec3 center) {
  const auto dx = deck.end.x - deck.position.x, dy = deck.end.y - deck.position.y;
  const auto distance =
      std::abs((center.x - deck.position.x) * dy - (center.y - deck.position.y) * dx) /
      std::hypot(dx, dy);
  return distance - placement::deck_half_width_m - placement::ball_radius_m;
}

void active(bool condition, const char* message = "Expected a visible moving actor at 1080p") {
  if (!condition) {
    throw Failure{{3, "INACTIVE_MOTION", message, {}, {}}};
  }
}

// Keep the actor on the bank, in the same fixed view as the waterfall.
// The controller normalizes walking input. One turn per two seconds gives
// a radius of 33 cm at the default walking speed.
sim::RobotInput bank_walk(std::uint64_t tick) {
  const float angle = static_cast<float>(tick % 120) * std::numbers::pi_v<float> / 60;
  return {-std::sin(angle), std::cos(angle), 0};
}

void river_activity(Json& result, const render::Readback& first, const render::Readback& last) {
  const auto particles = last.columns.size() / 5;
  active(particles == 250000 && first.columns.size() == last.columns.size(),
         "Missing particle readback");
  std::size_t changed = 0, foam = 0;
  for (std::size_t i = 0; i < last.ids.size(); ++i) {
    if ((first.ids[i] == 10U) != (last.ids[i] == 10U) && first.rgba[i] != last.rgba[i]) {
      ++changed;
    }
    if (last.ids[i] == render::water_id && (last.albedo_roughness[i] & 255U)) {
      ++foam;
    }
  }
  result["particles"] = particles;
  result["active_bands"] = std::ranges::count(last.ids, 9U);
  result["active_spray"] = std::ranges::count(last.ids, 10U);
  result["changed_spray_pixels"] = changed;
  result["foam_pixels"] = foam;
  result["foam_cells"] = std::ranges::count_if(last.whitewater, [](auto c) { return c[0] > .25F; });
}
} // namespace

Json benchmark(render::Renderer& renderer, render::Metrics& metrics, render::Frame frame,
               bool validation, AllocationCounter counter, const PreviewMaterials& materials,
               bool return_trip, const render::Camera& destination) {
  active(frame.snapshot.playing);
  const bool showcase = frame.overwash != nullptr;
  if (showcase) {
    active(materials.robot && !materials.route && frame.terrain.grass && !frame.cliffs.empty() &&
               frame.water_tier == render::WaterTier::k250 && frame.rapids.foam &&
               frame.rapids.falls,
           "Showcase needs the robot, meadow, cliffs and 250k rapids");
    // Retire SPH timestamps every frame. Only the two warmup probes copy particle data.
    frame.water_audit = true;
  }
  const bool valley = !frame.cliffs.empty();
  const bool grass_ring = materials.grass_ring.has_value();
  const auto from = frame.camera;
  const auto initial_calls = counter ? counter() : 0U;
  std::size_t setup_calls = 0, allocated = 0, sampled = 0;
  // The meadow needs a full 600 ticks per run for the downhill pass and
  // the return. Keep 300 warmup frames and 1,800 measured frames for both
  // workloads. Prepare colliders up front so no lap seeks or recooks a mesh.
  // The explicit switch gives the bare A/B control the same route as grass.
  const bool meadow = frame.terrain.grass || return_trip;
  const bool robot = bool(materials.robot);
  const std::size_t route = showcase ? lap * runs : (meadow || robot ? 2 * lap : lap);
  const std::size_t segments = validation ? 1 : 1 + lap * runs / route;
  std::array<Playback, runs + 1> previews;
  // Showcase uses one continuous controller and solver through warmup and timing.
  for (auto& preview : std::span(previews).first(showcase ? 1 : segments)) {
    checked(preview.load(frame.snapshot, 0, frame.terrain, materials));
    active(preview.has_actor());
  }
  const auto id = previews[0].id;
  const auto origin = previews[0].pose.body.position;
  render::Readback first, last;
  std::array<float, 2> probe_z{};
  Series gpu{}, simulation{}, host{}, prepare{}, water{}, main_view{}, post{};
  Series grass_cull{}, grass_draw{}, grass{};
  Series opaque{}, snapshot{}, surface{}, resolve{}, resolve_display{}, bounce{}, contacts{}, fog{},
      upload{};
  Series ball_x{}, ball_y{}, ground_impulse{}, sph_force{};
  std::array<std::uint32_t, lap * runs> drawn{};
  std::vector<render::MeshletMetrics> clusters(valley && !validation ? gpu.size() : 0U);
  std::array<Series, render::Metrics::pass_count> passes{};
  unsigned moved = 0, spikes = 0;
  const auto deck =
      std::ranges::find(frame.snapshot.placements, "timber-bridge", &world::Placement::prefab);
  const bool bridge = deck != frame.snapshot.placements.end();
  float min_clearance = std::numeric_limits<float>::max();
  std::array<std::uint64_t, runs + 1> fractures{};
  std::array<double, runs + 1> sag{}, drop{}, support{};
  const auto initial_z =
      bridge ? previews[0].planks()[placement::weak_plank].body.position.z : 0.0F;
  std::size_t recorded = 0;
  auto completed = metrics.completed_frames;
  const auto record_gpu = [&] {
    active(metrics.completed_frames == completed + 1 && recorded < gpu.size() &&
           metrics.ball_visible);
    completed = metrics.completed_frames;
    const auto i = recorded++;
    if (showcase) {
      active(metrics.flow_tick == lap + i + 1 && metrics.flow_revision == frame.snapshot.revision &&
                 metrics.sph_ms[3] > 0,
             "Particle tick gap or missing integration time");
      sph_force[i] = metrics.sph_ms[3];
    }
    gpu[i] = metrics.gpu_ms;
    for (std::size_t pass = 0; pass < passes.size(); ++pass) {
      passes[pass][i] = metrics.pass_ms[pass];
    }
    upload[i] = metrics.field_upload_ms;
    water[i] = metrics.pass_ms[2] + metrics.pass_ms[3] + upload[i];
    opaque[i] = metrics.opaque_ms;
    snapshot[i] = metrics.snapshot_ms;
    surface[i] = metrics.surface_ms;
    resolve[i] = metrics.resolve_ms;
    bounce[i] = metrics.gi_ms;
    contacts[i] = metrics.contact_ms;
    fog[i] = metrics.fog_ms;
    resolve_display[i] = metrics.resolve_display_ms;
    main_view[i] = metrics.pass_ms[3] + metrics.pass_ms[4];
    post[i] = metrics.pass_ms[5] + metrics.pass_ms[6];
    grass_cull[i] = metrics.grass_cull_ms;
    grass_draw[i] = metrics.grass_draw_ms;
    grass[i] = grass_cull[i] + grass_draw[i];
    drawn[i] = metrics.grass.drawn;
    if (valley) {
      clusters[i] = metrics.meshlets;
    }
  };
  auto started = Clock::now();
  std::uint64_t headroom = ~std::uint64_t{};
  std::uint64_t vram_min = ~std::uint64_t{}, vram_max = 0;
  std::uint64_t alloc_min = ~std::uint64_t{}, alloc_max = 0;
  for (std::size_t r = 0; r < segments; ++r) {
    auto& preview = previews[showcase ? 0 : r];
    if (r == 1) {
      completed = metrics.completed_frames;
      started = Clock::now();
    }
    const auto ticks = r == 0 && (!validation || showcase) ? lap : route;
    for (std::size_t tick = 0; tick < ticks; ++tick) {
      const auto before = counter ? counter() : 0U;
      const auto begin = Clock::now();
      const auto previous = preview.pose.body.position;
      if (showcase) {
        preview.drive = bank_walk(preview.pose.body.tick);
      }
      checked(preview.advance(1));
      const auto sim_ms = ms(begin);
      frame.ball = preview.transform();
      frame.robot = preview.robot_frame();
      frame.layout = preview.layout.get();
      frame.planks = preview.deck();
      frame.waves = showcase ? nullptr : preview.waves();
      frame.meadow = preview.meadow();
      frame.motion_tick = showcase ? preview.pose.body.tick : tick + 1;
      if ((valley || grass_ring) && !showcase) {
        const auto f = static_cast<float>(tick) / static_cast<float>(ticks - 1);
        const float u = grass_ring ? (1.0F - std::abs(2.0F * f - 1.0F)) : f;
        const auto lerp = [u](world::Vec3 a, world::Vec3 b) {
          return world::Vec3{std::lerp(a.x, b.x, u), std::lerp(a.y, b.y, u),
                             std::lerp(a.z, b.z, u)};
        };
        frame.camera.eye = lerp(from.eye, destination.eye);
        frame.camera.target = lerp(from.target, destination.target);
      }
      if (grass_ring) {
        checked(preview.update_grass_camera(frame.camera.eye));
      }
      if (bridge) {
        min_clearance = std::min(min_clearance, clearance(*deck, frame.ball.center));
        const auto& beam = preview.planks()[placement::weak_plank];
        if (robot) {
          sag[r] = std::max(sag[r], preview.bend_mm);
          for (const auto& foot : preview.robot_pose().feet) {
            if (foot.plank >= 0) {
              support[r] += foot.load.impulse_ns;
            }
          }
        } else {
          sag[r] = std::max(sag[r], beam.deflection_m * 1000);
        }
        drop[r] = std::max(drop[r], static_cast<double>(initial_z - beam.body.position.z));
      }
      render::Readback* probe = nullptr;
      if (r == 0) {
        probe = tick == 0 ? &first : (tick + 1 == ticks ? &last : nullptr);
        if (probe) {
          probe_z[tick == 0 ? 0U : 1U] = frame.ball.center.z;
        }
      }
      // Prime the second set of persistent uploads during setup, before the
      // first diagnostic fence. All subsequent frames count toward the heap gate.
      if (probe == &first) {
        checked(renderer.draw(frame));
      }
      checked(renderer.draw(frame, probe));
      if (counter) {
        // Exclude the two diagnostic readbacks with owned output planes.
        // Include all simulation, row interpolation, upload and GPU work.
        if (r == 0 && tick == 0) {
          setup_calls = counter() - initial_calls;
        } else if (!probe) {
          allocated += counter() - before;
          ++sampled;
        }
      }
      active(metrics.ball_visible && preview.pose.body.active);
      headroom = std::min(headroom, metrics.vram_budget_bytes - metrics.vram_used_bytes);
      if (r > 0) {
        vram_min = std::min(vram_min, metrics.vram_used_bytes);
        vram_max = std::max(vram_max, metrics.vram_used_bytes);
        alloc_min = std::min(alloc_min, metrics.allocation_bytes);
        alloc_max = std::max(alloc_max, metrics.allocation_bytes);
        const auto i = (r - 1) * route + tick;
        if (metrics.completed_frames != completed) {
          record_gpu();
        }
        ball_x[i] = frame.ball.center.x;
        ball_y[i] = frame.ball.center.y;
        ground_impulse[i] = preview.ground.impulse_ns;
        prepare[i] = metrics.prepare_ms;
        simulation[i] = sim_ms;
        host[i] = ms(begin);
        spikes += host[i] > 33.33 ? 1U : 0U;
        moved += distance(previous, frame.ball.center) > 0 ? 1U : 0U;
      }
    }
    active(distance(frame.ball.center, origin) >= (showcase ? .2F : 1.F),
           "Insufficient physical displacement");
    if (bridge) {
      fractures[r] = preview.planks()[placement::weak_plank].fracture_tick;
      if (robot) {
        active(preview.fractures == 0 && fractures[r] == 0 && drop[r] == 0);
        if (ticks == route && !showcase) {
          active(support[r] > 100 && sag[r] > 0 && frame.ball.center.x > deck->end.x);
          if (r > 1) {
            active(sag[r] == sag[1] && support[r] == support[1]);
          }
        }
      } else if (meadow && min_clearance > 0) {
        // The meadow lane runs parallel to the bridge. Its six boards
        // remain unloaded throughout both passes.
        active(preview.fractures == 0 && fractures[r] == 0 && sag[r] == 0 && drop[r] == 0);
      } else {
        active(preview.fractures == 1 && fractures[r] > 0 && sag[r] > 0 && drop[r] > .5);
      }
      if (!robot) {
        active(fractures[r] == fractures.front() && sag[r] == sag.front() &&
               drop[r] == drop.front());
      }
    }
  }
  // Include the tail in throughput and consume each timestamp set exactly once.
  const auto before_drain = counter ? counter() : 0U;
  while (!validation && recorded < gpu.size()) {
    checked(renderer.collect());
    record_gpu();
  }
  const auto elapsed = ms(started);
  if (counter) {
    allocated += counter() - before_drain;
  }
  active(first.ids.size() == std::size_t{1920} * 1080 && last.ids.size() == first.ids.size());
  const auto visible = std::ranges::count(first.ids, id);
  const auto final_visible = std::ranges::count(last.ids, id);
  active(visible > 100 && final_visible > 100, "Actor hidden during motion probes");
  std::size_t changed = 0;
  for (std::size_t i = 0; i < first.ids.size(); ++i) {
    if ((first.ids[i] == id || last.ids[i] == id) && first.ids[i] != last.ids[i] &&
        first.rgba[i] != last.rgba[i]) {
      ++changed;
    }
  }
  active(changed > 200 && metrics.memory_budget_ext);
  Json result{{"width", 1920},
              {"height", 1080},
              {"binary", binary_hash()},
              {"warmup", lap},
              {robot ? "robot_pixels" : "ball_pixels", {visible, final_visible}},
              {robot ? "changed_robot_pixels" : "changed_ball_pixels", changed},
              {"displacement_m", distance(frame.ball.center, origin)},
              {"min_headroom_bytes", headroom},
              {"frames", validation ? 0U : gpu.size()}};
  add_optics(result, last);
  if (showcase) {
    river_activity(result, first, last);
    result["last_particle_tick"] = metrics.flow_tick;
    result["spray_light"] = frame.effects.spray_light;
    result["hiz"] = frame.effects.meshlets && frame.effects.hiz;
    if (!validation) {
      result["sph_force_ms"] = sph_force;
    }
  }
  if (!robot && first.water_level_m && last.water_level_m) {
    result["probe_ball_z_m"] = probe_z;
    result["probe_water_level_m"] = {*first.water_level_m, *last.water_level_m};
  }
  if (valley) {
    result["camera_from"] = pose(from, first.far_clip);
    result["camera_to"] = pose(frame.camera, last.far_clip);
    result["rock_pixels"] = {std::ranges::count(first.ids, render::rock_id),
                             std::ranges::count(last.ids, render::rock_id)};
    result["gi_pixels"] = {first.gi_pixels, last.gi_pixels};
    auto& rows = result["meshlets"] = Json::array();
    for (const auto& stats : clusters) {
      rows.push_back(meshlet_counts(stats));
    }
  }
  if (counter) {
    result["heap"] = {
        {"setup_calls", setup_calls}, {"steady_calls", allocated}, {"frames", sampled}};
  }
  if (frame.terrain.grass) {
    active(first.grass.sampled > 0 && last.grass.sampled > 0 && last.grass.untouched > 0 &&
               last.grass.deflected * 10U >= last.grass.untouched * 9U &&
               (showcase || last.grass.pressed > 0),
           "Missing grass movement in the rendered view");
    result["grass_first"] = grass_counts(first.grass);
    result["grass_last"] = grass_counts(last.grass);
    if (grass_ring) {
      std::uint64_t total_shifts = 0, total_built = 0, total_reused = 0;
      const auto& last_preview = previews[showcase ? 0 : segments - 1];
      const auto final_ring = last_preview.grass_ring_stats();
      for (const auto& p : std::span(previews).first(showcase ? 1 : segments)) {
        if (const auto s = p.grass_ring_stats()) {
          total_shifts += s->ring_shifts;
          total_built += s->tiles_built;
          total_reused += s->tiles_reused;
        }
      }
      if (final_ring) {
        result["meadow_ring"] = {
            {"tiles_per_axis", final_ring->tiles_per_axis},
            {"max_instances", final_ring->max_instances},
            {"active_instances", final_ring->active_instances},
            {"ring_shifts", total_shifts},
            {"tiles_built", total_built},
            {"tiles_reused", total_reused},
            {"fixed_cpu_bytes", final_ring->fixed_cpu_bytes},
            {"fixed_gpu_instance_bytes", final_ring->fixed_gpu_instance_bytes},
            {"vram_drift_bytes", vram_max >= vram_min ? vram_max - vram_min : 0U},
            {"allocation_drift_bytes", alloc_max >= alloc_min ? alloc_max - alloc_min : 0U},
        };
      }
    }
  }
  if (meadow) {
    result["route_ticks"] = showcase ? frame.motion_tick : route;
    result["probe_ticks"] = {1, validation && !showcase ? route : lap};
  }
  result["water_pixels"] = {std::ranges::count(first.ids, render::water_id),
                            std::ranges::count(last.ids, render::water_id)};
  if (bridge) {
    Json proof{{"fracture_ticks", Json::array()},
               {"sag_mm", Json::array()},
               {"drop_m", Json::array()},
               {"plank_pixels", Json::array()},
               {"path_pixels", std::ranges::count(first.ids, render::path_id)},
               {"crossing_pixels", std::ranges::count(first.ids, render::crossing_id)}};
    for (std::size_t i = 0; i < segments; ++i) {
      proof["fracture_ticks"].push_back(fractures[i]);
      proof["sag_mm"].push_back(sag[i]);
      proof["drop_m"].push_back(drop[i]);
      if (robot) {
        proof["foot_impulse_ns"].push_back(support[i]);
      }
    }
    for (std::size_t i = 0; i < placement::BridgeAssembly::plank_count; ++i) {
      const auto stable_id = render::plank_id(*deck, i);
      const auto final_id = fractures.front() && i == placement::weak_plank
                                ? stable_id | render::moving_bit
                                : stable_id;
      const auto before = std::ranges::count(first.ids, stable_id);
      const auto after = std::ranges::count(last.ids, final_id);
      // The bank route frames the falls and robot, not a deck crossing.
      if (!showcase) {
        active(before > 100 && after > 100);
      }
      proof["plank_pixels"].push_back({before, after});
    }
    proof["min_clearance_m"] = min_clearance;
    result["bridge"] = std::move(proof);
  }
  if (!validation) {
    active(moved == gpu.size());
    constexpr std::array labels{"cull",  "shadows", "reflection", "water",
                                "scene", "gtao",    "composite"};
    static_assert(labels.size() == render::Metrics::pass_count);
    for (std::size_t pass = 0; pass < labels.size(); ++pass) {
      result["passes_p95_ms"][labels[pass]] = percentile(passes[pass], 95);
      result["passes_ms"][labels[pass]] = passes[pass];
    }
    if (frame.terrain.grass) {
      active(std::ranges::min(drawn) > 0);
      result["passes_ms"]["grass_cull"] = grass_cull;
      result["passes_ms"]["grass_draw"] = grass_draw;
      result["passes_p95_ms"]["grass_cull"] = percentile(grass_cull, 95);
      result["passes_p95_ms"]["grass_draw"] = percentile(grass_draw, 95);
      result["grass_ms"] = grass;
      result["grass_p95_ms"] = percentile(grass, 95);
      result["grass_instances"] = drawn;
      result["ground_impulse_ns"] = ground_impulse;
    }
    if (meadow || valley) {
      result[robot ? "robot_x_m" : "ball_x_m"] = ball_x;
      result[robot ? "robot_y_m" : "ball_y_m"] = ball_y;
    }
    result["gi_ms"] = bounce;
    result["contact_ms"] = contacts;
    result["fog_ms"] = fog;
    result["fog_p95_ms"] = percentile(fog, 95);
    result["gi_p95_ms"] = percentile(bounce, 95);
    if (frame.effects.taa) {
      // Subinterval of composite (includes the display transform), never add twice.
      result["taa_display_ms"] = resolve_display;
      result["taa_display_p95_ms"] = percentile(resolve_display, 95);
    }
    // Nested within the cull timestamp, hence no extra full-frame pass.
    result["field_upload_ms"] = upload;
    result["scene_intervals_ms"] = {
        {"opaque", opaque}, {"snapshot", snapshot}, {"surface", surface}, {"resolve", resolve}};
    const auto fps = 1000.0 * static_cast<double>(gpu.size()) / elapsed;
    result.update({{"fps", fps},
                   {"moving_frames", moved},
                   {"gpu_p95_ms", percentile(gpu, 95)},
                   {"water_p95_ms", percentile(water, 95)},
                   {"main_view_p95_ms", percentile(main_view, 95)},
                   {"post_p95_ms", percentile(post, 95)},
                   {"frame_p99_ms", percentile(host, 99)},
                   {"over_33_ms", spikes},
                   {"sim_p95_ms", percentile(simulation, 95)},
                   {"prepare_p95_ms", percentile(prepare, 95)},
                   {"frame_ms", host},
                   {"gpu_ms", gpu},
                   {"post_ms", post},
                   {"sim_ms", simulation},
                   {"prepare_ms", prepare}});
  }
  return result;
}
} // namespace wind::capture
