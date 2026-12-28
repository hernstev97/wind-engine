#include "../placement/heap_counter.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>
#include <wind/sim/robot.hpp>
#include <wind/world/world.hpp>

namespace {
using namespace wind;
using Rig = sim::RobotRig;
using world::Vec3;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Path = std::filesystem::path;

void check(bool valid, std::string_view message) {
  if (!valid) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}
std::string read(const Path& file) {
  std::ifstream input(file);
  check(input.good(), "Missing input");
  return {std::istreambuf_iterator<char>(input), {}};
}

Vec3 sub(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
float length(Vec3 p) {
  return std::hypot(p.x, p.y, p.z);
}
Vec3 transform(const sim::JointPose& j, Vec3 v) {
  const auto q = j.rotation;
  const auto cross = [](Vec3 a, Vec3 b) {
    return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
  };
  const Vec3 axis{q.x, q.y, q.z};
  const auto c = cross(axis, v), d = cross(axis, c);
  return {j.position_m.x + v.x + 2 * (q.w * c.x + d.x),
          j.position_m.y + v.y + 2 * (q.w * c.y + d.y),
          j.position_m.z + v.z + 2 * (q.w * c.z + d.z)};
}

// Independent of Jolt queries. Bin the authored triangles by metre and
// intersect the transformed sole with terrain, landings and rendered timber.
struct Oracle {
  std::vector<world::TerrainChunkMesh> bins{std::size_t{64} * 64};
  std::vector<placement::BridgeAssembly> decks;
  placement::Layout layout;
  explicit Oracle(const world::Snapshot& source) {
    check(bool(layout.build(source)), "Invalid placement geometry");
    for (const auto& item : source.placements) {
      if (item.prefab == "timber-bridge") {
        auto& deck = decks.emplace_back();
        check(bool(deck.reset(item.position, item.end,
                              placement::timber_spec(item.position, item.end))),
              "Bad deck");
      }
    }
    for (const auto& chunk : source.chunks) {
      for (const auto& face : chunk->triangles) {
        const auto& p = chunk->positions;
        const auto [i, j, k] = face.indices;
        const auto a = p[i], b = p[j], c = p[k];
        for (std::size_t y = bin(std::min({a.y, b.y, c.y})); y <= bin(std::max({a.y, b.y, c.y}));
             ++y) {
          for (std::size_t x = bin(std::min({a.x, b.x, c.x})); x <= bin(std::max({a.x, b.x, c.x}));
               ++x) {
            auto& mesh = bins[64 * y + x];
            const auto idx = static_cast<std::uint32_t>(mesh.positions.size());
            mesh.positions.insert(mesh.positions.end(), {a, b, c});
            mesh.triangles.push_back({{idx, idx + 1, idx + 2}, 0});
          }
        }
      }
    }
  }
  static std::size_t bin(float x) {
    return static_cast<std::size_t>(std::clamp(std::floor(x + 32), 0.0F, 63.0F));
  }
  [[nodiscard]] bool on_path(Vec3 hit) const {
    const auto mm = [](float x) { return static_cast<std::int32_t>(std::lround(1000 * x)); };
    return std::ranges::any_of(layout.paths, [&](const auto& spline) {
      return spline.distance_to_path_mm(mm(hit.x), mm(hit.y)) <=
             spline.samples().front().width_mm * .5;
    });
  }
  [[nodiscard]] double support_z(Vec3 p, std::span<const sim::PlankPose> planks) const {
    const auto& cell = bins[bin(p.x) + bin(p.y) * 64];
    const auto terrain = cell.raycast({p.x, p.y, 32}, {0, 0, -1}, 64);
    double top = terrain ? terrain->position.z : -32;
    const auto test = [&](const placement::ColliderBox& box, double bend, bool beam) {
      const auto dx = p.x - box.center_m.x, dy = p.y - box.center_m.y;
      const auto along = dx * box.axis_x.x + dy * box.axis_x.y;
      const auto across = std::abs(-dx * box.axis_x.y + dy * box.axis_x.x);
      const auto half = box.half_extents_m;
      if (std::abs(along) <= half.x && across <= half.y) {
        // Piecewise linear over 24 divisions, with a 12 mm bevel.
        const double t = 12 * (along / half.x + 1);
        const auto sag = [&](double k) {
          const double u = k / 12 - 1;
          return bend * (1 - u * u);
        };
        const double drop = std::lerp(sag(std::floor(t)), sag(std::ceil(t)), t - std::floor(t));
        const auto bevel = beam ? std::max(0.0, across - half.y + .012) : 0;
        top = std::max(top, box.center_m.z + half.z - drop - bevel);
      }
    };
    for (const auto& deck : decks) {
      for (const auto& bank : deck.abutments()) {
        test(bank, 0, false);
      }
      check(planks.size() >= placement::BridgeAssembly::plank_count, "Missing plank poses");
      for (const auto& beam : deck.colliders()) {
        if (!planks[beam.plank].fracture_tick) {
          test(beam.box, planks[beam.plank].deflection_m, true);
        }
      }
      planks = planks.subspan(placement::BridgeAssembly::plank_count);
    }
    return top;
  }

  [[nodiscard]] double gap(const sim::JointPose& ankle,
                           std::span<const sim::PlankPose> planks) const {
    double gap_m = 100;
    for (float sign : {-1.0F, 1.0F}) {
      for (const Vec3 p : std::array<Vec3, 9>{{{.072964F, -.045806F, 0},
                                               {.071978F, -.131588F, 0},
                                               {.064090F, -.154266F, 0},
                                               {.062118F, -.016226F, 0},
                                               {.046342F, -.165112F, 0},
                                               {.067048F, .006385F, 0},
                                               {.067048F, .061601F, 0},
                                               {.05916F, -.005447F, 0},
                                               {.053244F, .071461F, 0}}}) {
        const auto q = transform(ankle, {p.x * sign, p.y, -.067F});
        gap_m = std::min(gap_m, q.z - support_z(q, planks));
      }
    }
    return gap_m * 1000;
  }
};

Json test(const world::Snapshot& scene, const Rig& rig, std::string_view route, float offset = 0) {
  constexpr float yaw = std::numbers::pi_v<float> * .5F + .02412F;
  const bool flat = route == "flat", hill = route == "hill", sprint = route == "sprint";
  const auto spawn = flat || sprint ? Vec3{-8, 0, 0}
                     : hill         ? Vec3{-10, 1, 2}
                                    : Vec3{-12.9F, -.204F, 2.44F};
  auto collision = scene;
  if (offset != 0) {
    for (auto& chunk : collision.chunks) {
      auto shifted = std::make_shared<world::TerrainChunkMesh>(*chunk);
      for (auto& p : shifted->positions) {
        p.z += offset;
      }
      chunk = std::move(shifted);
    }
  }
  Oracle oracle(scene);
  sim::RobotRun run;
  check(!run.step({}), "Uninitialized robot");
  const auto status = run.start(collision, spawn, rig, {}, yaw);
  check(bool(status), status.message);
  std::array<double, 720> times{};
  unsigned contacts = 0, air = 0, strikes = 0, unsupported = 0, hits = 0, path = 0;
  double peak = 0, bend = 0, plank_ns = 0, min_gap = 1000, weight = 0;
  float lean = 0, boom = 0, elbow = 0, stride = 0, high = 0, rigidity = 0;
  std::size_t allocations = 0;
  float last_x = 0, drift = 0;
  Vec3 rest{};
  bool planted = false;
  for (std::size_t tick = 0; tick < times.size(); ++tick) {
    const bool run_fast = sprint || (route == "crossing" && tick >= 125);
    const bool walk = tick >= 40 && tick < (route == "crossing" ? 600U : 340U);
    const bool jump = tick == 460 && flat;
    const auto before = calls.load();
    const auto start = Clock::now();
    const auto step = run.step({walk ? 1.0F : 0.0F, 0, yaw, run_fast, jump});
    times[tick] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    allocations += calls.load() - before;
    check(bool(step), step.message);
    const auto& pose = run.pose();
    const auto& p = pose.body.position;
    if (tick == 640) {
      rest = p;
    } else if (tick > 640) {
      drift = std::max(drift, length(sub(p, rest)));
    }
    if (!pose.grounded) {
      ++air;
    }
    if (!pose.feet[0].planted && !pose.feet[1].planted) {
      ++unsupported;
    }
    for (std::size_t j = 1; j < Rig::count; ++j) {
      const auto& parent = pose.joints[Rig::parent[j]];
      const auto predicted = transform(parent, sub(rig.bind_m[j], rig.bind_m[Rig::parent[j]]));
      rigidity = std::max(rigidity, length(sub(predicted, pose.joints[j].position_m)));
    }
    for (std::size_t i = 0; i < 2; ++i) {
      const auto& foot = pose.feet[i];
      const auto& ankle = pose.joints[Rig::ankle + i * Rig::mirror];
      const auto gap = oracle.gap(ankle, run.planks());
      min_gap = std::min(min_gap, gap);
      if (foot.planted) {
        ++contacts;
        if (std::abs(gap) > peak && std::abs(gap) > 5 && offset == 0) {
          std::cerr << route << " gap " << gap << " mm tick " << tick << " x " << p.x << " y "
                    << p.y << '\n';
        }
        peak = std::max(peak, std::abs(gap));
        hits += foot.plank >= 0 ? 1U : 0U;
        path += foot.terrain && oracle.on_path(foot.load.point_m) ? 1U : 0U;
        if (i == 0 && !planted && walk && tick > 110 && tick < 320) {
          if (strikes > 0) {
            stride = std::max(stride, std::abs(ankle.position_m.x - last_x));
          }
          ++strikes;
          last_x = ankle.position_m.x;
        }
      } else {
        check(foot.load.impulse_ns == 0, "Airborne impulse");
      }
    }
    planted = pose.feet[0].planted;
    for (const auto& board : run.planks()) {
      check(!board.fracture_tick, "Safe crossing broke a plank");
      bend = std::max(bend, board.deflection_m * 1000);
      plank_ns += board.impulse_ns;
    }
    if (tick == 25) {
      weight = 60 * (pose.feet[0].load.impulse_ns + pose.feet[1].load.impulse_ns);
    }
    if (tick > 100 && tick < 320) {
      boom = std::max(boom, std::abs(pose.boom_rad));
      elbow = std::max(elbow, std::abs(pose.elbow_rad));
      lean = std::max(lean, pose.lean_rad);
    }
    high = std::max(high, p.z);
    if (std::getenv("WIND_ROBOT_TRACE") && (tick % 30 == 0 || !pose.grounded)) {
      std::cerr << route << " tick=" << tick << " xyz=" << p.x << ',' << p.y << ',' << p.z
                << " phase=" << pose.phase << " air=" << air << " allocations=" << allocations
                << '\n';
    }
  }
  std::ranges::sort(times);
  const auto end = run.pose().body.position;
  const double weight_n = sim::RobotRun::mass_kg * nature::gravity_m_s2;
  Json row{{"route", route},
           {"peak_mm", peak},
           {"min_clearance_mm", min_gap},
           {"rest_drift_mm", drift * 1000},
           {"contacts", contacts},
           {"air_ticks", air},
           {"unsupported", unsupported},
           {"heel_strikes", strikes},
           {"path", path},
           {"board_contacts", hits},
           {"bridge_ns", plank_ns},
           {"bend_mm", bend},
           {"weight_n", weight},
           {"weight_error_percent", 100 * std::abs(weight / weight_n - 1)},
           {"link_error_mm", rigidity * 1000},
           {"stride_m", stride},
           {"lean_rad", lean},
           {"boom_rad", boom},
           {"elbow_rad", elbow},
           {"end_m", {end.x, end.y, end.z}},
           {"peak_z_m", high},
           {"allocations", allocations},
           {"p95_ms", times[683]}};
  std::cerr << row.dump() << '\n';
  check(rigidity < 1e-5F && contacts > 650 && end.x > spawn.x + 3, "Lost joint or movement");
  check(std::abs(weight - weight_n) < .01, "Bad standing weight");
  check(allocations == 0, "Heap traffic inside robot tick");
  if (offset != 0) {
    check(peak > 45, "Shifted collider not detected");
    return row;
  }
  check(peak <= 5 && min_gap >= -5, "Sole contact outside 5 mm");
  check(drift < .001F, "Stationary character slid across the surface");
  check(unsupported == air, "No planted foot during support");
  if (flat) {
    check(air >= 26 && air <= 32 && high > .27F && high < .33F, "Missing jump");
  } else {
    check(air == 0, "Lost ground");
  }
  if (route == "crossing") {
    check(end.x > 5 && hits > 115 && path > 30 && bend > 10 && plank_ns > 4800,
          "Missing bridge or path load");
  }
  return row;
}
Json mechanics(const world::Snapshot& flat, const Rig& rig) {
  sim::RobotRun run;
  const auto nan = std::numeric_limits<float>::quiet_NaN();
  sim::Movement damaged;
  damaged.antenna_hz = nan;
  check(!run.pose().body.active && !run.start(flat, {}, {}) && !run.start(flat, {}, rig, damaged) &&
            !run.start(flat, {nan, 0, 0}, rig) && !run.start(flat, {}, rig, {}, nan),
        "Accepted invalid spawn");
  check(bool(run.start(flat, {}, rig)), "Bad stationary spawn");
  const auto chest = run.pose().joints[Rig::chest].position_m;
  const auto blocked = run.sight_fraction({chest.x, chest.y, -1});
  check(run.sight_fraction({0, 3, 1}) == 1 && blocked > 0 && blocked < 1 &&
            std::abs(std::lerp(chest.z, -1.0F, blocked) - sim::RobotRun::clearance_m) < .001F,
        "Sight probe missed the floor or collided with its own character");
  check(!run.step({nan}) && !run.step({0, 0, nan}) && !run.step({0, -1.1F}) &&
            run.pose().body.tick == 0,
        "Invalid input advanced physics");
  const auto pelvis_offset = [&]() {
    return run.pose().joints[Rig::pelvis].position_m.z - run.pose().body.position.z;
  };
  float low = 1, high = 0, turn = 0;
  for (int tick = 0; tick < 240; ++tick) {
    check(bool(run.step({0, 0, tick < 120 ? 2.0F : -2.0F})), "Idle failure");
    const auto& pose = run.pose();
    check(pose.grounded && pose.feet[0].planted && pose.feet[1].planted &&
              std::abs(pose.head_rad) <= 1.09F && pose.yaw_rad == 0,
          "Invalid idle pose");
    if (tick == 119) {
      turn = pose.head_rad;
    }
    if (tick > 20) {
      low = std::min(low, pelvis_offset());
      high = std::max(high, pelvis_offset());
    }
  }
  check(turn > 1 && run.pose().head_rad < -1 && high - low > .004F,
        "No breathing or limited head turn");
  double strike = 0;
  float squat = 1, swing = 0, rebound = 0;
  unsigned landings = 0;
  bool airborne = false;
  for (int tick = 0; tick < 150; ++tick) {
    check(bool(run.step({0, 0, 0, false, true})), "Jump failure");
    const auto& pose = run.pose();
    if (airborne && pose.grounded) {
      ++landings;
      strike = pose.feet[0].load.impulse_ns + pose.feet[1].load.impulse_ns;
    }
    airborne = !pose.grounded;
    if (landings) {
      squat = std::min(squat, pelvis_offset());
      swing = std::min(swing, pose.antenna_rad);
      rebound = std::max(rebound, pose.antenna_rad);
    }
  }
  check(landings == 1 && strike > 600 && squat < low - .01F && swing < -.06F && rebound > .02F &&
            std::abs(run.pose().antenna_rad) < .04F,
        "Bad spring or held jump");
  return {{"idle_travel_mm", (high - low) * 1000},
          {"head_turn_rad", turn},
          {"landing_ns", strike},
          {"compression_mm", (low - squat) * 1000},
          {"antenna_min_rad", swing},
          {"antenna_rebound_rad", rebound}};
}

Json replay(const world::Snapshot& scene, const Rig& rig, const Json& shot) {
  const auto& tape = shot.at("robot_inputs");
  const auto& actor = shot.at("robot");
  const auto movement = sim::parse_movement(tape.at("movement").dump());
  const auto spawn = std::ranges::find(scene.placements, "jolt-ball", &world::Placement::prefab);
  const auto origin = spawn == scene.placements.end() ? Vec3{0, 0, 24} : spawn->position;
  const float timber = shot.value("timber_kg_m3", sim::Box{}.density_kg_m3);
  sim::RobotRun run;
  check(movement && run.start(scene, origin, rig, movement.value, 0, timber), "Bad recorded spawn");
  Oracle oracle(scene);
  Json trace = Json::array();
  double max_gap = 0, min_gap = 1000, load = 0, peak_path = 0, peak_deck = 0, peak_hill = 0;
  unsigned ground = 0, deck = 0, path = 0, air = 0;
  for (const auto& segment : tape.at("controls")) {
    const sim::RobotInput key{segment.at("forward").get<float>(), segment.at("left").get<float>(),
                              segment.at("yaw_rad").get<float>(), segment.at("sprint").get<bool>(),
                              segment.at("jump").get<bool>()};
    const auto ticks = segment.at("ticks").get<unsigned>();
    check(ticks > 0 && ticks <= 36000 - run.pose().body.tick, "Invalid sample count");
    for (unsigned tick = 0; tick < ticks; ++tick) {
      check(bool(run.step(key)), "Failed CPU input replay");
      const auto& pose = run.pose();
      const auto p = pose.body.position;
      check(pose.grounded == (pose.feet[0].planted || pose.feet[1].planted), "No grounded support");
      air += pose.grounded ? 0U : 1U;
      Json feet = Json::array();
      for (std::size_t i = 0; i < 2; ++i) {
        const auto& foot = pose.feet[i];
        const auto gap = oracle.gap(pose.joints[Rig::ankle + i * Rig::mirror], run.planks());
        min_gap = std::min(min_gap, gap);
        const auto hit = foot.load.point_m;
        const auto on_path = foot.terrain && oracle.on_path(hit);
        feet.push_back({{"gap_mm", gap},
                        {"planted", foot.planted},
                        {"plank", foot.plank},
                        {"terrain", foot.terrain},
                        {"on_path", on_path},
                        {"point_m", {hit.x, hit.y, hit.z}},
                        {"impulse_ns", foot.load.impulse_ns}});
        if (!foot.planted) {
          continue;
        }
        max_gap = std::max(max_gap, std::abs(gap));
        if (foot.plank >= 0) {
          ++deck;
          load += foot.load.impulse_ns;
          peak_deck = std::max(peak_deck, std::abs(gap));
        } else if (on_path) {
          ++path;
          peak_path = std::max(peak_path, std::abs(gap));
        } else if (foot.terrain) {
          ++ground;
          peak_hill = std::max(peak_hill, std::abs(gap));
        }
      }
      trace.push_back(
          {{"tick", pose.body.tick}, {"position_m", {p.x, p.y, p.z}}, {"feet", std::move(feet)}});
    }
  }
  check(run.pose().body.tick == tape.at("ticks") && run.pose().body.tick == actor.at("tick"),
        "Truncated history");
  for (std::size_t i = 0; i < Rig::count; ++i) {
    const auto& joint = actor.at("joints").at(Rig::names[i]);
    const auto& expected = joint.at("position_m");
    const Vec3 point{expected[0].get<float>(), expected[1].get<float>(), expected[2].get<float>()};
    check(length(sub(point, run.pose().joints[i].position_m)) < .00005F,
          "CPU and editor joints diverged");
    const auto& rotation = joint.at("xyzw");
    const auto q = run.pose().joints[i].rotation;
    const auto dot = q.x * rotation.at(0).get<float>() + q.y * rotation.at(1).get<float>() +
                     q.z * rotation.at(2).get<float>() + q.w * rotation.at(3).get<float>();
    check(std::abs(std::abs(dot) - 1) < .000001F, "CPU and editor rotations diverged");
  }
  check(min_gap >= -5 && max_gap <= 5, "Recorded foot outside contact budget");
  return {{"ticks", trace.size()},  {"peak_mm", max_gap},         {"minimum_mm", min_gap},
          {"air_ticks", air},       {"terrain_contacts", ground}, {"path_contacts", path},
          {"plank_contacts", deck}, {"bridge_ns", load},          {"hill_mm", peak_hill},
          {"path_mm", peak_path},   {"plank_mm", peak_deck},      {"trace", std::move(trace)}};
}
} // namespace

int main(int argc, char** argv) try {
#if __has_feature(address_sanitizer)
  if (__sanitizer_install_malloc_and_free_hooks([](const volatile void*, std::size_t) { ++calls; },
                                                [](const volatile void*) {}) <= 0) {
    return 1;
  }
#endif
  check(argc == 2 || argc == 3, "Expected project root and optional editor capture");
  const Path root = argv[1];
  const auto rig = sim::parse_robot_rig(read(root / "docs/agents/default-robot-spec.json"));
  check(bool(rig), "Cannot parse rig");
  if (argc == 3) {
    const auto shot = Json::parse(read(argv[2]));
    world::World world;
    if (shot.contains("runtime")) {
      check(bool(world.load(shot.at("runtime").dump())) &&
                world.snapshot()->world_hash == shot.at("world_hash").get<std::string>(),
            "Invalid F9 world revision");
    } else {
      check(bool(world.load_file(root / "examples/robot/scene.json")), "Bad scene");
    }
    std::cout << replay(*world.snapshot(), rig.value, shot).dump() << '\n';
    return 0;
  }
  auto spec = Json::parse(read(root / "docs/agents/default-robot-spec.json"));
  spec["pivots"][7]["x_mm"] = std::numeric_limits<std::uint64_t>::max();
  check(!sim::parse_robot_rig(spec.dump()), "Accepted oversized pivot");
  const auto motion = sim::parse_movement(read(root / "examples/robot/movement-spec.json"));
  check(motion && motion.value.sprint_m_s == 2.25F, "Cannot parse motion");
  for (const auto* bad :
       {R"({})", R"({"schema":1,"schema":1})", R"({"schema":1,"walk_m_s":-1})",
        R"({"schema":1,"sprint_m_s":4})", R"({"schema":1,"walk_km_h":1})", "null", "{"}) {
    check(!sim::parse_movement(bad), "Invalid movement accepted");
  }
  world::World world;
  check(bool(world.load(R"({"schema":1,"generator":2,"seed":511,"commands":[]})")), "Bad flat");
  const auto flat = world.snapshot();
  Json report;
  report["mechanics"] = mechanics(*flat, rig.value);
  report["flat"] = test(*flat, rig.value, "flat");
  report["sprint"] = test(*flat, rig.value, "sprint");
  for (const auto* key : {"stride_m", "lean_rad", "boom_rad", "elbow_rad"}) {
    check(report["sprint"][key].get<double>() > 1.15 * report["flat"][key].get<double>(),
          "Indistinct sprint");
  }
  report["sunken"] = test(*flat, rig.value, "sunken", -.05F);
  report["floating"] = test(*flat, rig.value, "floating", .05F);
  check(bool(world.load_file(root / "examples/robot/scene.json")), "Bad scene");
  report["hill"] = test(*world.snapshot(), rig.value, "hill");
  report["crossing"] = test(*world.snapshot(), rig.value, "crossing");
  std::cout << report.dump(2) << '\n';
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
