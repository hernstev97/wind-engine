#include "benchmark.hpp"

#include "failure.hpp"
#include "playback.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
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

void active(bool condition) {
  if (!condition) {
    throw Failure{{3, "INACTIVE_MOTION", "Expected a visible rolling body at 1080p", {}, {}}};
  }
}
} // namespace

Json benchmark(render::Renderer& renderer, render::Metrics& metrics, render::Frame frame,
               bool validation) {
  active(frame.snapshot.playing);
  // One warmup lap, then six complete downhill runs. Build colliders up front
  // so the loop never seeks, samples a tape or recooks a mesh between laps.
  std::array<Playback, runs + 1> previews;
  for (auto& preview : previews) {
    checked(preview.load(frame.snapshot, 0));
    active(preview.has_ball());
  }
  const auto id = previews[0].id;
  const auto origin = previews[0].pose.body.position;
  render::Readback first, last;
  Series gpu{}, simulation{}, host{}, prepare{}, water{}, main_view{}, post{};
  std::array<Series, render::Metrics::pass_count> passes{};
  unsigned moved = 0, spikes = 0;
  const auto deck =
      std::ranges::find(frame.snapshot.placements, "timber-bridge", &world::Placement::prefab);
  const bool bridge = deck != frame.snapshot.placements.end();
  std::array<std::uint64_t, runs + 1> fractures{};
  std::array<double, runs + 1> sag{}, drop{};
  const auto initial_z =
      bridge ? previews[0].planks()[placement::weak_plank].body.position.z : 0.0F;
  auto started = Clock::now();
  std::uint64_t headroom = ~std::uint64_t{};
  for (std::size_t r = 0; r < previews.size(); ++r) {
    auto& preview = previews[r];
    if (r == 1) {
      started = Clock::now();
    }
    for (std::size_t tick = 0; tick < lap; ++tick) {
      const auto begin = Clock::now();
      const auto previous = preview.pose.body.position;
      checked(preview.advance(1));
      const auto sim_ms = ms(begin);
      frame.ball = preview.transform();
      frame.layout = preview.layout.get();
      frame.planks = preview.deck();
      frame.motion_tick = tick + 1;
      if (bridge) {
        const auto& beam = preview.planks()[placement::weak_plank];
        sag[r] = std::max(sag[r], beam.deflection_m * 1000);
        drop[r] = std::max(drop[r], static_cast<double>(initial_z - beam.body.position.z));
      }
      render::Readback* probe = nullptr;
      if (r == 0) {
        probe = tick == 0 ? &first : (tick + 1 == lap ? &last : nullptr);
      }
      checked(renderer.draw(frame, probe));
      active(metrics.ball_visible && preview.pose.body.active);
      headroom = std::min(headroom, metrics.vram_budget_bytes - metrics.vram_used_bytes);
      if (r > 0) {
        const auto i = (r - 1) * lap + tick;
        gpu[i] = metrics.gpu_ms;
        for (std::size_t pass = 0; pass < passes.size(); ++pass) {
          passes[pass][i] = metrics.pass_ms[pass];
        }
        water[i] = metrics.pass_ms[2] + metrics.pass_ms[3];
        main_view[i] = metrics.pass_ms[3] + metrics.pass_ms[4];
        post[i] = metrics.pass_ms[5] + metrics.pass_ms[6];
        prepare[i] = metrics.prepare_ms;
        simulation[i] = sim_ms;
        host[i] = ms(begin);
        spikes += host[i] > 33.33 ? 1U : 0U;
        moved += distance(previous, frame.ball.center) > 0 ? 1U : 0U;
      }
    }
    active(distance(frame.ball.center, origin) >= 1);
    if (bridge) {
      fractures[r] = preview.planks()[placement::weak_plank].fracture_tick;
      active(preview.fractures == 1 && fractures[r] > 0 && sag[r] > 0 && drop[r] > .5);
      active(fractures[r] == fractures.front() && sag[r] == sag.front() && drop[r] == drop.front());
    }
    if (validation) {
      break;
    }
  }
  const auto elapsed = ms(started);
  active(first.ids.size() == std::size_t{1920} * 1080 && last.ids.size() == first.ids.size());
  const auto visible = std::ranges::count(first.ids, id);
  const auto final_visible = std::ranges::count(last.ids, id);
  active(visible > 100 && final_visible > 100);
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
              {"warmup", lap},
              {"ball_pixels", {visible, final_visible}},
              {"changed_ball_pixels", changed},
              {"displacement_m", distance(frame.ball.center, origin)},
              {"min_headroom_bytes", headroom},
              {"frames", validation ? 0U : gpu.size()}};
  if (bridge) {
    Json proof{{"fracture_ticks", Json::array()},
               {"sag_mm", Json::array()},
               {"drop_m", Json::array()},
               {"plank_pixels", Json::array()},
               {"path_pixels", std::ranges::count(first.ids, render::path_id)},
               {"crossing_pixels", std::ranges::count(first.ids, render::crossing_id)}};
    for (std::size_t i = 0; i < (validation ? 1U : previews.size()); ++i) {
      proof["fracture_ticks"].push_back(fractures[i]);
      proof["sag_mm"].push_back(sag[i]);
      proof["drop_m"].push_back(drop[i]);
    }
    for (std::size_t i = 0; i < placement::BridgeAssembly::plank_count; ++i) {
      const auto stable_id = render::plank_id(*deck, i);
      const auto final_id = i == placement::weak_plank ? stable_id | render::moving_bit : stable_id;
      const auto before = std::ranges::count(first.ids, stable_id);
      const auto after = std::ranges::count(last.ids, final_id);
      active(before > 100 && after > 100);
      proof["plank_pixels"].push_back({before, after});
    }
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
