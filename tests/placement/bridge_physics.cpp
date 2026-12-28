#include "heap_counter.hpp"
#include "test.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <string_view>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>

namespace {
using namespace wind;
using namespace placement::test;
using sim::BallRun;
using world::Vec3;
constexpr auto weak = placement::weak_plank;

world::Snapshot rig() {
  // A 2 m clear span with 1.5 m landings, above a remote catch floor.
  world::Snapshot scene;
  for (std::uint32_t i = 0; i < scene.chunks.size(); ++i) {
    const auto start = -16.0F + 8.0F * static_cast<float>(i);
    auto mesh = quad(-3, 0, start, start + 8);
    mesh->id = i;
    scene.chunks[i] = std::move(mesh);
  }
  scene.placements.push_back({"deck", "timber-bridge", {-2.5F, 0, 0}, {}, {2.5F, 0, 0}});
  return scene;
}

void stable(std::span<const sim::PlankPose> planks, std::span<const sim::PlankPose> start) {
  require(planks.size() == 6, "Lost plank slot");
  for (std::size_t j = 0; j < planks.size(); ++j) {
    if (j != weak) {
      require(!planks[j].fracture_tick && !planks[j].body.active &&
                  planks[j].body.position == start[j].body.position &&
                  planks[j].rotation == start[j].rotation,
              "Another plank moved or broke");
    }
  }
}

template <typename T> void scalar(const T& value) {
  const auto data = std::as_bytes(std::span(&value, 1));
  std::cout.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
}

void dump(const sim::BallPose& ball, std::span<const sim::PlankPose> planks) {
  const auto rigid = [](const auto& pose) {
    scalar(pose.body.position);
    scalar(pose.body.velocity);
    scalar(pose.body.active);
    scalar(pose.body.tick);
    scalar(pose.rotation);
  };
  rigid(ball);
  scalar(ball.contact);
  for (const auto& pose : planks) {
    rigid(pose);
    scalar(pose.deflection_m);
    scalar(pose.impulse_ns);
    scalar(pose.fracture_tick);
    scalar(pose.fracture_impulse_ns);
    scalar(pose.stress_pa);
  }
}

void strike(double requested, bool reinforced, bool binary) {
  auto scene = rig();
  // One kilogram moving downward on first contact. The solver arrests
  // v0 and supports gravity over one additional tick. J = m(g dt - v0).
  const auto v0 = static_cast<float>(nature::gravity_m_s2 / 60 - requested);
  BallRun run;
  const auto index = reinforced ? 1U : 0U;
  const Vec3 center{0, reinforced ? -.708F : -1.18F, .592F};
  checked(run.start(scene, center, {1, {0, 0, v0}}));
  std::array<sim::PlankPose, 6> start;
  std::ranges::copy(run.planks(), start.begin());
  const auto before_contact = calls.load();
  checked(run.advance(1));
  auto allocations = calls.load() - before_contact;
  const auto hit = run.planks()[index];
  const bool broken = !reinforced && requested > 5;
  if (!binary) {
    oracle("Jolt contact N s", hit.impulse_ns, requested, 1e-5);
    oracle("bending stress Pa", hit.stress_pa, 3 * requested * 60 * 2 / (2 * .44 * .08 * .08),
           1e-5);
    if (!broken) {
      constexpr double inertia = .44 * .08 * .08 * .08 / 12;
      const auto rigidity = (reinforced ? 10e9 : 1.15e9) * inertia;
      oracle("midspan deflection m", hit.deflection_m, requested * 60 * 8 / (48 * rigidity), 1e-5);
    }
  }
  require(std::abs(hit.impulse_ns - requested) < .0001 && hit.fracture_tick == (broken ? 1U : 0U) &&
              hit.body.active == broken && (broken ? hit.deflection_m == 0 : hit.deflection_m > 0),
          "Wrong measured boundary or release tick");
  const auto velocity = hit.body.velocity.z;
  if (broken && !binary) {
    oracle("release velocity m/s", velocity, -requested / (550 * 2 * .44 * .08), 1e-5);
  }
  for (int tick = 1; tick <= 360; ++tick) {
    if (tick > 1) {
      const auto before = calls.load();
      checked(run.advance(1));
      allocations += calls.load() - before;
    }
    const auto planks = run.planks();
    stable(planks, start);
    const auto& beam = planks[weak];
    require(beam.fracture_tick == hit.fracture_tick &&
                beam.fracture_impulse_ns == hit.fracture_impulse_ns &&
                (!broken || tick > 25 || beam.body.active),
            "Repeated release or stuck debris");
    if (binary) {
      dump(run.sample().value, planks);
    }
    if (tick == 21 && broken && !binary) {
      constexpr double t = 20.0 / 60;
      const double fall = hit.body.position.z - beam.body.position.z;
      oracle("fall beyond initial velocity m", fall + velocity * t,
             .5 * nature::gravity_m_s2 * t * t, .03);
    }
  }
  require(!broken || run.planks()[weak].body.position.z < -2.9F, "Free board caught by support");
  if (!binary) {
    std::cout << "plank=" << index << " tick=" << hit.fracture_tick << " requested_ns=" << requested
              << " measured_ns=" << hit.impulse_ns << " step_allocations=" << allocations << '\n';
  }
  require(allocations == 0, "Heap allocation on contact, release or settle");
}

void channel() {
  nature::LakeGrid grid{160, 48, {-4, -1.2}, .05};
  const std::vector<double> depth(grid.rows * grid.columns, .35);
  nature::LakeWaveField field;
  for (double current : {1., 0., -1.}) {
    grid.current_m_s = {current, 0};
    checked(field.reset(grid, depth));
    auto solver = sim::Simulation::create(sim::Simulation::Contacts::deck);
    checked(solver.status);
    auto& sim = *solver.value;
    const auto plank = sim.add_box({{0, 0, 0}, {.22F, .64F, .04F}, 0, true});
    const auto ball = sim.add_sphere({12, 0, 2}, .25F);
    checked(plank.status);
    checked(ball.status);
    std::array<sim::SupportContact, 1> supports{};
    supports[0].body = plank.value;
    supports[0].impulse_ns = .01;
    checked(sim.release_box(supports[0]));
    const std::array lake{sim::WaterPlane{{}, 5, &field}};
    double peak = 0, reaction = 0;
    const auto start = calls.load();
    for (int tick = 0; tick < 180; ++tick) {
      checked(sim.step(ball.value, supports, lake));
      checked(field.step({}));
      for (auto h : field.read().height_m) {
        peak = std::max(peak, std::abs(h));
      }
      for (auto c : field.read().contacts) {
        reaction += c.reaction_ns.x;
      }
    }
    const auto pose = sim.sample(plank.value);
    checked(pose.status);
    const auto x = pose.value.position.x;
    require(start == calls.load(), "channel allocated");
    std::cout << "current_m_s=" << current << " drift_m=" << x << " peak_m=" << peak
              << " reaction_ns=" << reaction << '\n';
    require(current == 0 ? std::abs(x) < .05
                         : x * current >= .5 && peak > 1e-5 && reaction * current < 0,
            "drift or reaction");
  }
  grid.current_m_s = {};
  checked(field.reset(grid, depth));
  checked(field.add_body_contact({{.425, .025}, {48, 0}, .015, .002, 2, 0}).status);
  checked(field.step({}));
  for (std::size_t x = 74; x <= 88; ++x) {
    require(field.read().foam[24 * grid.columns + x] > 0, "sweep gap");
  }
}

void hydrostatic() {
  // Fully submerged sphere starts at rest. The first solver impulse has no
  // drag and must match Archimedes' force less the weight.
  auto simulation = sim::Simulation::create(sim::Simulation::Contacts::standard);
  require(static_cast<bool>(simulation), "No solver");
  constexpr double volume = 4 * std::numbers::pi * .125 / 3;
  const std::array lake{sim::WaterPlane{{0, 0, 0}, 10}};
  for (const auto mass : {400.F, 650.F}) {
    auto sphere = simulation.value->add_sphere({0, 0, -1}, .5F, {mass});
    require(static_cast<bool>(sphere), "No buoyancy body");
    checked(simulation.value->step(sphere.value, {}, lake));
    const auto pose = simulation.value->sample(sphere.value);
    require(static_cast<bool>(pose), "No sample");
    oracle("buoyant velocity m/s", pose.value.velocity.z, (1000 * volume / mass - 1) * 9.81 / 60,
           1e-5);
    checked(simulation.value->remove(sphere.value));
  }
}

void submerged(const char* path) {
  world::World world;
  checked(world.load_file(path));
  const auto scene = world.snapshot();
  placement::Layout layout;
  checked(layout.build(*scene));
  const auto ball = std::ranges::find(scene->placements, "jolt-ball", &world::Placement::prefab);
  const auto deck =
      std::ranges::find(scene->placements, "timber-bridge", &world::Placement::prefab);
  require(ball != scene->placements.end() && deck != scene->placements.end(), "Missing crossing");
  const auto center = placement::ball_center(*scene, *ball);
  const auto level = scene->lakes.at(0).center.z;
  const auto timber = placement::timber_spec(deck->position, deck->end);
  const auto span = std::hypot(deck->position.x - deck->end.x, deck->position.y - deck->end.y);
  BallRun run;
  require(!run.start(*scene, center, {}, -1), "Accepted negative density");
  for (const float mass : {32.F, 620.F}) {
    for (const float density : {550.F, 1100.F}) {
      checked(run.start(*scene, center, {mass}, density));
      std::array<sim::PlankPose, 6> initial;
      std::ranges::copy(run.planks(), initial.begin());
      const auto before = calls.load();
      checked(run.advance(244));
      const auto pose = run.sample();
      const auto& beam = run.planks()[weak];
      require(pose && beam.fracture_tick > 0 && beam.fracture_impulse_ns >= 5,
              "Expected an impact and a released plank");
      stable(run.planks(), initial);
      require(calls.load() == before, "Allocation during sinking or impact");
      const auto q = beam.rotation;
      // Support radius of the oriented box along world Z, including both ends.
      const double extent = (span - 2 * timber.approach_m) * std::abs(q.x * q.z - q.y * q.w) +
                            timber.plank_width_m * std::abs(q.y * q.z + q.x * q.w) +
                            timber.thickness_m * std::abs(.5 - q.x * q.x - q.y * q.y);
      const auto ball_depth = level - pose.value.body.position.z - BallRun::radius_m;
      const auto board_depth = level - beam.body.position.z - extent;
      std::cout << "mass_kg=" << mass << " timber_kg_m3=" << density
                << " fracture=" << beam.fracture_tick << " ball_top_depth_m=" << ball_depth
                << " plank_top_depth_m=" << board_depth << '\n';
      require((ball_depth > 0) == (mass > 524), "Ball buoyancy disagrees with displacement");
      require((board_depth > 0) == (density > 1000), "Plank buoyancy disagrees with density");
      if (mass > 524 && density > 1000) {
        require(ball_depth > .4 && board_depth > .2, "Objects only skim the surface");
      }
    }
  }
}

void deflection_by_rock(const char* path) {
  world::World world;
  checked(world.load_file(path));
  checked(world.apply(
      R"({"schema":1,"id":"rock","op":"place","prefab":"rock","position_mm":[-6070,-1180,451]})"));
  const auto scene = world.snapshot();
  placement::Layout layout;
  checked(layout.build(*scene));
  const auto ball = std::ranges::find(scene->placements, "jolt-ball", &world::Placement::prefab);
  require(ball != scene->placements.end(), "Missing launch");
  BallRun run;
  checked(run.start(*scene, placement::ball_center(*scene, *ball)));
  checked(run.advance(30));
  const auto rolling = run.sample();
  checked(run.advance(10));
  const auto stopped = run.sample();
  checked(run.advance(260));
  const auto diverted = run.sample();
  require(rolling && stopped && diverted && rolling.value.body.velocity.x > .8F &&
              stopped.value.body.velocity.x < 0 && diverted.value.body.position.y > 0 &&
              diverted.value.body.position.x < -5,
          "The visible stone did not divert the sphere");
  for (const auto& beam : run.planks()) {
    require(!beam.fracture_tick && !beam.body.active && beam.impulse_ns == 0,
            "A bridge broke without a ball reaching it");
  }
}

void second_contact(const char* path) {
  // The two-click crossing is less oblique than the four-knot example.
  // As the ball falls through the gap it hits the next plank at speed.
  world::World world;
  checked(world.load_file(path));
  checked(world.apply(R"({"schema":1,"id":"u1","op":"undo"})"));
  checked(world.apply(R"({"schema":1,"id":"u2","op":"undo"})"));
  checked(world.apply(R"({"schema":1,"id":"straight","op":"path","width_mm":2480,)"
                      R"("points_mm":[[-6549,-25],[6691,3]]})"));
  checked(world.apply(R"({"schema":1,"id":"walk","op":"place","prefab":"timber-bridge",)"
                      R"("position_mm":[-4164,-20,-17],"end_mm":[4164,-2,-17]})"));
  const auto scene = world.snapshot();
  placement::Layout layout;
  checked(layout.build(*scene));
  const auto ball = std::ranges::find(scene->placements, "jolt-ball", &world::Placement::prefab);
  require(ball != scene->placements.end(), "Missing launch");
  BallRun run;
  checked(run.start(*scene, placement::ball_center(*scene, *ball)));
  std::array<sim::PlankPose, 6> start;
  require(run.planks().size() == start.size(), "No deck at crossing");
  std::ranges::copy(run.planks(), start.begin());
  double peak = 0, sag = 0;
  for (int tick = 1; tick <= 205; ++tick) {
    checked(run.advance(1));
    const auto planks = run.planks();
    stable(planks, start);
    if (planks[weak].fracture_tick) {
      peak = std::max(peak, planks[1].impulse_ns);
      sag = std::max(sag, planks[1].deflection_m);
    }
  }
  std::cout << "straight_release=" << run.planks()[weak].fracture_tick
            << " second_contact_ns=" << peak << " reinforced_sag_mm=" << 1000 * sag << '\n';
  require(run.planks()[weak].fracture_tick == 193 && peak > 20 && sag > .020 && sag < .032,
          "Missed second hit or excessive bending of reinforced support");
}

void course(const char* path) {
  using Clock = std::chrono::steady_clock;
  const auto initial = calls.load();
  world::World world;
  checked(world.load_file(path));
  const auto scene = world.snapshot();
  const auto ball = std::ranges::find(scene->placements, "jolt-ball", &world::Placement::prefab);
  require(ball != scene->placements.end(), "Missing launch");
  BallRun run;
  checked(run.start(*scene, placement::ball_center(*scene, *ball)));
  std::array<sim::PlankPose, 6> start;
  require(run.planks().size() == 6, "No deck");
  std::ranges::copy(run.planks(), start.begin());
  const auto before = calls.load();
  require(before > initial, "Allocation hook inactive");
  std::array<double, 300> active{}, quiet{};
  double sag_mm = 0;
  bool wet = false;
  std::uint64_t fracture = 0;
  for (unsigned tick = 0; tick < 1500; ++tick) {
    const auto begin = Clock::now();
    checked(run.advance(1));
    const auto ball_pose = run.sample();
    const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    if (tick < 300) {
      active[tick] = ms;
    } else if (tick >= 1200) {
      quiet[tick - 1200] = ms;
    }
    const auto planks = run.planks();
    stable(planks, start);
    const auto& p = planks[weak];
    sag_mm = std::max(sag_mm, p.deflection_m * 1000);
    require(ball_pose && std::isfinite(p.body.position.z) &&
                std::isfinite(ball_pose.value.body.position.z) &&
                (fracture == 0 || p.fracture_tick == fracture),
            "Invalid state or duplicate event");
    if (p.fracture_tick && !fracture) {
      fracture = p.fracture_tick;
      require(fracture == tick + 1 && p.body.active && p.fracture_impulse_ns >= 5 &&
                  p.body.velocity.z < 0 && ball_pose.value.body.velocity.x > 1,
              "Missing physical impact");
    }
    wet |= p.body.position.z < scene->lakes.at(0).center.z;
    if (tick >= 1200) {
      for (const auto& plank : planks) {
        require(plank.deflection_m == 0 && std::isfinite(plank.impulse_ns), "Residual response");
      }
    }
  }
  const auto allocations = calls.load() - before;
  std::ranges::sort(active);
  std::ranges::sort(quiet);
  std::cout << "tick=" << fracture << " sag_mm=" << sag_mm
            << " impulse_ns=" << run.planks()[weak].fracture_impulse_ns << " wet=" << wet
            << " active_p95_ms=" << active[284] << " calm_p95_ms=" << quiet[284]
            << " steady_allocations=" << allocations << " setup_allocations=" << before - initial
            << '\n';
  require(wet && fracture > 60 && fracture < 240 && sag_mm > 10 && allocations == 0,
          "Bridge inactive, missed water or allocated");
#ifdef NDEBUG
  require(quiet[284] <= active[284] * 2 && active[284] <= 2, "Simulation budget or decay spike");
#endif
}

} // namespace

int main(int argc, char** argv) {
#if __has_feature(address_sanitizer)
  const auto installed = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { ++calls; }, [](const volatile void*) {});
  require(installed > 0, "missing ASan allocation hook");
#endif
  if (argc == 3 && std::string_view(argv[1]) == "water") {
    submerged(argv[2]);
    return 0;
  }
  require(argc == 2, "Expected a test mode or scene file");
  const std::string_view mode = argv[1];
  if (mode == "impulse") {
    strike(4.9, false, false);
    strike(5.1, false, false);
    strike(5.1, true, false);
    hydrostatic();
    channel();
  } else if (mode == "dump" || mode == "changed") {
    strike(4.9, false, true);
    strike(5.1, mode == "changed", true);
  } else {
    course(argv[1]);
    second_contact(argv[1]);
    deflection_by_rock(argv[1]);
  }
}
