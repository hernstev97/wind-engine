#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <span>
#include <string_view>
#include <vector>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>
#include <wind/world/world.hpp>

namespace {
using wind::sim::BallRun;
using wind::world::Snapshot;
using wind::world::Vec3;
using Track = std::array<wind::sim::BallPose, 300>;

void check(bool valid, std::string_view reason) {
  if (!valid) {
    std::cerr << reason << '\n';
    std::exit(1);
  }
}

Vec3 sub(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
float length(Vec3 p) {
  return std::hypot(p.x, p.y, p.z);
}

Track roll(const Snapshot& scene, bool offset = false) {
  auto collision = scene;
  if (offset) {
    for (auto& chunk : collision.chunks) {
      auto shifted = std::make_shared<wind::world::TerrainChunkMesh>(*chunk);
      for (auto& p : shifted->positions) {
        p.z -= .05F;
      }
      chunk = std::move(shifted);
    }
  }
  const auto launch =
      std::ranges::find(scene.placements, "jolt-ball", &wind::world::Placement::prefab);
  check(launch != scene.placements.end(), "Missing launch point");
  BallRun run;
  check(!run.sample() && !run.advance(1), "Uninitialized preview");
  check(static_cast<bool>(run.start(collision, wind::placement::ball_center(scene, *launch))),
        "Missing ball");
  Track track;
  for (auto& pose : track) {
    check(static_cast<bool>(run.advance(1)), "Step failed");
    auto sample = run.sample();
    check(static_cast<bool>(sample), "Sample failed");
    pose = sample.value;
  }
  return track;
}

bool measure(const Snapshot& scene, const Track& poses, unsigned minimum) {
  const auto report = wind::sim::diagnose_contacts(scene, poses);
  check(static_cast<bool>(report), "Cannot inspect contact points");
  const auto peak = report.value.peak_mm;
  const auto contacts = report.value.count;
  const auto& end = poses.back().body;
  std::cout << "tick=" << end.tick << " contacts=" << contacts << " peak_mm=" << peak
            << " end_m=" << end.position.x << ',' << end.position.y << ',' << end.position.z
            << '\n';
  check(end.tick == 300 && contacts >= minimum &&
            length(sub(end.position, poses.front().body.position)) > 5 &&
            poses[75].rotation != poses[200].rotation,
        "Inactive trajectory");
  return peak <= 5.0F;
}
void reproduce(const std::filesystem::path& file) {
  using Json = nlohmann::json;
  std::ifstream input(file);
  const auto data = Json::parse(input);
  wind::world::World world;
  check(static_cast<bool>(world.load(data.at("runtime").dump())), "Cannot load reproduction");
  const auto scene = world.snapshot();
  check(data.at("world_hash") == scene->world_hash && data.at("cameras").size() == 3,
        "Wrong world or cameras");
  const auto focus = data.at("motion_tick").get<std::uint32_t>();
  check(focus <= 36000, "Tick limit");
  const auto begin = focus > 30 ? focus - 30 : 0;
  const auto launch =
      std::ranges::find(scene->placements, "jolt-ball", &wind::world::Placement::prefab);
  BallRun run;
  check(launch != scene->placements.end() &&
            run.start(*scene, wind::placement::ball_center(*scene, *launch),
                      {data.value("ball_mass_kg_override", 0.0F)},
                      data.value("timber_kg_m3", wind::sim::Box{}.density_kg_m3)) &&
            run.advance(begin),
        "Cannot replay");
  std::vector<wind::sim::BallPose> track;
  check(data.at("samples").size() == focus + 31 - begin, "Missing ticks");
  for (const auto& point : data.at("samples")) {
    if (!track.empty()) {
      check(static_cast<bool>(run.advance(1)), "Replay stopped");
    }
    const auto result = run.sample();
    check(static_cast<bool>(result), "Missing pose");
    const auto& state = result.value;
    track.push_back(state);
    const auto p = state.body.position;
    const auto q = state.rotation;
    check(point.at("tick") == state.body.tick && point.at("contact") == state.contact &&
              point.at("position_m") == Json::array({p.x, p.y, p.z}) &&
              point.at("rotation_xyzw") == Json::array({q.x, q.y, q.z, q.w}),
          "Pose drift");
    if (!run.planks().empty()) {
      check(point.at("planks").size() == run.planks().size(), "Missing plank poses");
      std::size_t index = 0;
      for (const auto& plank : run.planks()) {
        const auto& beam = point.at("planks").at(index++);
        const auto pos = plank.body.position;
        const auto rot = plank.rotation;
        check(beam.at("position_m") == Json::array({pos.x, pos.y, pos.z}) &&
                  beam.at("rotation_xyzw") == Json::array({rot.x, rot.y, rot.z, rot.w}) &&
                  beam.at("deflection_m") == plank.deflection_m &&
                  beam.at("impulse_ns") == plank.impulse_ns &&
                  beam.at("fracture_tick") == plank.fracture_tick,
              "Plank drift");
      }
    }
    if (state.body.tick == focus) {
      check(point == data.at("displayed"), "Replay differs from displayed tick");
    }
  }
  const auto diagnostic = wind::sim::diagnose_contacts(*scene, track);
  check(diagnostic && data.at("contacts") == diagnostic.value.count &&
            data.at("peak_mm") == diagnostic.value.peak_mm &&
            data.at("peak_tick") == diagnostic.value.peak_tick,
        "Contact drift");
  std::cout << "tick=" << focus << " exact_poses=" << track.size()
            << " peak_mm=" << diagnostic.value.peak_mm << '\n';
}
} // namespace

int main(int argc, char** argv) try {
  if (argc == 3 && std::string_view(argv[1]) == "--repro") {
    reproduce(argv[2]);
    return 0;
  }
  check(argc == 2 || (argc == 3 && std::string_view(argv[2]) == "--offset-50mm"),
        "Expected example directory");
  const std::filesystem::path root(argv[1]);
  wind::world::World world;
  check(static_cast<bool>(world.load_file(root / "scene.json")), "Failed to load ball scene");
  const auto original = world.snapshot();
  const auto base = roll(*original, argc == 3);
  if (!measure(*original, base, argc == 3 ? 290U : 300U)) {
    std::cerr << "CONTACT_MISMATCH\n";
    return 3;
  }
  check(static_cast<bool>(world.apply_file(root / "bank.json")), "Cannot bank");
  const auto first = world.snapshot();
  const auto a = roll(*first);
  check(measure(*first, a, 250), "Lost contact on edited bank");
  const auto shift = length(sub(a.back().body.position, base.back().body.position));
  check(shift >= 1 && a == roll(*first), "Unreproducible or ineffective bank");
  check(static_cast<bool>(world.apply_file(root / "basin.json")), "Cannot excavate");
  const auto b = roll(*world.snapshot());
  check(measure(*world.snapshot(), b, 150), "Lost contact in basin");
  const auto delta = length(sub(a.back().body.position, b.back().body.position));
  check(delta >= 1, "Lake missed the previous track");
  check(static_cast<bool>(world.apply(R"({"schema":1,"id":"back","op":"undo"})")), "Undo failed");
  check(world.snapshot()->world_hash == first->world_hash && roll(*world.snapshot()) == a,
        "Undo did not reproduce every pose");
  std::cout << "bank_shift_m=" << shift << " lake_shift_m=" << delta << " matching_ticks=300\n";
} catch (...) {
  std::cerr << "Invalid or incomplete simulation input\n";
  return 2;
}
