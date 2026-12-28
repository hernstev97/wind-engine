#include "../../tools/rendercheck/basin.hpp"
#include "../placement/heap_counter.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>
#include <wind/render/renderer.hpp>
#include <wind/sim/simulation.hpp>

namespace {
using namespace wind;
using Clock = std::chrono::steady_clock;

struct Crossing {
  std::unique_ptr<sim::Simulation> solver;
  sim::BodyHandle ball;
  nature::LakeWaveField field;
  world::Vec3 at{-1.36F, 1.3F, 1.3F};
  bool start() {
    solver = sim::Simulation::create(sim::Simulation::Contacts::deck).value;
    if (!solver) {
      return false;
    }
    auto body = solver->add_sphere(at, .23F, {23});
    if (!body) {
      return false;
    }
    ball = body.value;
    return field.reset({96, 96, {-4.8, -4.8}, .1},
                       std::vector<double>(std::size_t{96} * 96, .62)) &&
           solver->add_box({{0, 0, -.72F}, {4.8F, 4.8F, .1F}});
  }
};

double ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

int coupled(bool validate) {
  platform::GpuLock lock;
  capture::Basin basin(0);
  basin.scene.placements.push_back({"impact", "jolt-ball", {}, {}});
  basin.scene.world_hash += "-impact";
  basin.scene.playing = true;
  const auto seed = basin.water.read();
  render::Metrics metrics;
  render::Renderer renderer;
  render::Options options;
  options.image_height = 1080;
  options.single_sample = true;
  options.validation = validate;
  if (auto result = renderer.start(lock, options, metrics); !result) {
    return result.exit_code;
  }
  render::Frame frame{basin.scene, {{-1.6F, 5, 2.4F}, {-.8F, 1, .15F}, 45}};
  frame.water_tier = render::WaterTier::k250;
  frame.overwash = &seed;
  frame.water_audit = true;
  frame.terrain.wind = false;
  std::array<Crossing, 4> crossings{};
  for (auto& c : crossings) {
    if (!c.start()) {
      return 3;
    }
  }
  std::array<std::array<double, 10>, 1800> timings{};
  std::size_t heap = 0, count = 0, wet = 0, visible = 0, probes = 0;
  double travel = 0, peak_speed = 0, reaction = 0;
  std::array<world::Vec3, 120> path{};
  std::array<float, 120> coupled_depth{};
  std::size_t first_wet = path.size();
  std::uint64_t headroom = ~std::uint64_t{};
  const auto retire = [&] {
    auto& row = timings.at(count++);
    row[1] = metrics.gpu_ms;
    row[2] =
        metrics.field_upload_ms + metrics.snapshot_ms + metrics.surface_ms + metrics.pass_ms[2];
    row[5] = metrics.pass_ms[5] + metrics.pass_ms[6];
    row[6] = metrics.opaque_ms;
    row[7] = metrics.pass_ms[5];
    row[8] = metrics.pass_ms[6] - metrics.resolve_display_ms;
    row[9] = metrics.resolve_display_ms;
    if (metrics.ball_visible) {
      ++visible;
    }
    headroom = std::min(headroom, metrics.vram_budget_bytes - metrics.vram_used_bytes);
  };
  auto start = Clock::now();
  for (std::size_t i = 0; i < 2100; ++i) {
    if (i == 300) {
      if (!renderer.collect() || !renderer.collect()) {
        return 3;
      }
      start = Clock::now();
    }
    const auto before = calls.load();
    const auto begin = Clock::now();
    auto& c = crossings[i < 300 ? 0 : 1 + (i - 300) / 600];
    const auto tick = c.field.read().tick + 1;
    const auto old = c.at;
    sim::WaterPlane water{{}, 4.75F, &c.field};
    if (metrics.flow_revision == basin.scene.revision && metrics.flow_tick < tick &&
        tick - metrics.flow_tick <= 3 && metrics.flow_count == 1) {
      water.observations = std::span(metrics.flow).first(1);
      const auto& v = metrics.flow[0].velocity_m_s;
      peak_speed = std::max(peak_speed, std::hypot(double(v.x), double(v.y)));
      ++probes;
    }
    if (!c.solver->step(c.ball, {}, std::span(&water, 1)) || !c.field.step({})) {
      return 3;
    }
    const auto pose = c.solver->sample(c.ball);
    if (!pose) {
      return 3;
    }
    c.at = pose.value.position;
    travel += std::hypot(c.at.x - old.x, c.at.y - old.y);
    for (const auto& hit : c.field.read().contacts) {
      ++wet;
      reaction += std::hypot(hit.reaction_ns.x, hit.reaction_ns.y);
    }
    if (i >= 300) {
      timings[i - 300][3] = ms(begin);
    }
    if (validate) {
      path[i] = c.at;
      if (wet && first_wet == path.size()) {
        first_wet = i;
      }
    }
    frame.waves = &c.field;
    frame.flow_queries = std::span(&c.at, 1);
    frame.motion_tick = tick;
    frame.ball = {c.at, .23F};
    if (const auto result = renderer.draw(frame); !result) {
      std::cerr << result.code << " " << result.message << '\n';
      return result.exit_code;
    }
    if (i >= 300) {
      timings[i - 300][0] = ms(begin);
      timings[i - 300][4] = metrics.prepare_ms;
      if (i >= 302) {
        retire();
      }
      heap += calls.load() - before;
    }
    if (validate && i >= 2) {
      if (metrics.flow_count != 1 || metrics.flow_tick != i - 1) {
        return 3;
      }
      coupled_depth[i - 2] = metrics.flow[0].depth_m;
    }
    if (validate && i == 119) {
      break;
    }
  }
  if (validate) {
    // Rewind the same 250k seed. Query the identical cell trajectory with
    // no body impulses, keeping the surface pipeline and time step identical.
    auto& quiet = crossings[1].field;
    frame.waves = &quiet;
    float before = 0, after = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
      frame.flow_queries = std::span(&path[i], 1);
      frame.ball.center = path[i];
      frame.motion_tick = i + 1;
      if (!quiet.step({}) || !renderer.draw(frame)) {
        return 3;
      }
      if (i >= 2) {
        if (metrics.flow_count != 1 || metrics.flow_tick != i - 1) {
          return 3;
        }
        auto& peak = i - 2 < first_wet ? before : after;
        peak = std::max(peak, std::abs(metrics.flow[0].depth_m - coupled_depth[i - 2]));
      }
    }
    std::cout << "first_contact_tick=" << first_wet + 1 << " pre_delta_m=" << before
              << " peak_delta_m=" << after << '\n';
    if (!first_wet || first_wet >= path.size() || after < .001F || after < 5 * before) {
      return 3;
    }
  } else {
    for (int i = 0; i < 2; ++i) {
      if (!renderer.collect()) {
        return 3;
      }
      retire();
    }
  }
  const auto elapsed = ms(start);
  if (const auto result = renderer.shutdown(); !result) {
    return result.exit_code;
  }
  std::cout << "contacts=" << wet << " probes=" << probes << " peak_flow_m_s=" << peak_speed
            << " reaction_ns=" << reaction << " travel_m=" << travel
            << " errors=" << metrics.validation_errors
            << " warnings=" << metrics.validation_warnings << " sync=" << metrics.sync_errors
            << " validated=" << metrics.validate_sync << " peak_bytes=" << metrics.peak_bytes
            << " taa=" << metrics.taa_frames << '\n';
  if (!wet || reaction <= 0 || probes < 100 || peak_speed < .01 || travel < .01) {
    return 3;
  }
  if (validate) {
    return metrics.validate_sync ? 0 : 3;
  }
  const auto fps = 1800000. / elapsed;
  std::cout << "fps=" << fps << " visible=" << visible << " heap=" << heap
            << " headroom=" << headroom << '\n';
  for (auto row : timings) {
    for (double value : row) {
      std::cout << value << " ";
    }
    std::cout << '\n';
  }
  return heap || visible == 0 || count != 1800 || fps < 100 ? 3 : 0;
}
} // namespace

int main(int argc, char** argv) {
  if ((argc != 2 && argc != 3) || std::string_view(argv[1]) != "--headless") {
    return 2;
  }
#if __has_feature(address_sanitizer)
  if (__sanitizer_install_malloc_and_free_hooks([](const volatile void*, std::size_t) { ++calls; },
                                                [](const volatile void*) {}) <= 0) {
    return 1;
  }
#endif
  if (argc == 3) {
    if (std::string_view(argv[2]) == "--coupled") {
      return coupled(false);
    }
    if (std::string_view(argv[2]) == "--validate") {
      return coupled(true);
    }
    return 2;
  }
  wind::platform::GpuLock lock;
  wind::capture::Basin basin(0);
  const auto state = basin.water.read();
  wind::render::Metrics metrics;
  wind::render::Renderer renderer;
  if (const auto status = renderer.start(lock, {}, metrics); !status) {
    return status.exit_code;
  }
  for (auto tier : {wind::render::WaterTier::k64, wind::render::WaterTier::k128,
                    wind::render::WaterTier::k250}) {
    wind::render::Frame frame{basin.scene, {{2.25F, 4.05F, 2.52F}, {0, 0, .18F}, 32}};
    frame.overwash = &state;
    frame.water_tier = tier;
    frame.effects.taa = false;
    std::size_t start = 0;
    for (std::uint64_t tick = 0; tick < 124; ++tick) {
      frame.motion_tick = tick;
      if (tick == 4) {
        start = calls.load();
      }
      if (const auto status = renderer.draw(frame); !status) {
        return status.exit_code;
      }
    }
    const auto allocations = calls.load() - start;
    std::cout << static_cast<unsigned>(tier) << " particles, 120 frames, heap calls " << allocations
              << '\n';
    if (allocations) {
      return 3;
    }
  }
  return renderer.shutdown().exit_code;
}
