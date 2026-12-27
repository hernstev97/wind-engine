#include "test.hpp"

#include <filesystem>
#include <string>
#include <wind/placement/layout.hpp>

namespace {
using namespace wind;
using namespace placement::test;
using placement::Layout;
using placement::PlacementCode;
using placement::Prop;
using world::World;

void identical(const world::Snapshot& a, const world::Snapshot& b) {
  require(a.world_hash == b.world_hash && a.paths.size() == b.paths.size() &&
              a.placements.size() == b.placements.size(),
          "History drift");
  for (std::size_t i = 0; i < a.chunks.size(); ++i) {
    const auto& x = *a.chunks[i];
    const auto& y = *b.chunks[i];
    require(x.positions == y.positions && x.normals == y.normals && x.triangles == y.triangles &&
                x.shore == y.shore && x.water == y.water,
            "Terrain drift");
  }
  Layout x, y;
  checked(x.build(a));
  checked(y.build(b));
  require(x.paths.size() == y.paths.size(), "Path count drift");
  for (std::size_t i = 0; i < x.paths.size(); ++i) {
    const auto& p = x.paths[i];
    const auto& q = y.paths[i];
    require(p.strip() == q.strip() && std::ranges::equal(p.crossings(), q.crossings()) &&
                std::ranges::equal(p.samples(), q.samples()),
            "Reprojected path drift");
  }
}

void path_history(const std::filesystem::path& directory) {
  World world;
  checked(world.load_file(directory / "banks.json"));
  const auto banks = world.snapshot();
  checked(world.apply_file(directory / "path.json"));
  const auto first = world.snapshot();
  Layout layout;
  checked(layout.build(*first));
  require(layout.crossings.size() == 1 && layout.paths.size() == 1, "Expected one crossing");
  const auto deck = layout.preview(*first, Prop::bridge, {0, 0, 0});
  require(deck &&
              layout.preview(*first, Prop::bridge, {0, 6, 0}).code == PlacementCode::NO_CROSSING,
          "Bridge must snap only near water on the path");
  require(layout.preview(*first, Prop::rock, {}).code == PlacementCode::UNDERWATER,
          "Wet pivot accepted");
  require(layout.preview(*first, Prop::ball, {}).code == PlacementCode::UNDERWATER,
          "Wet ball accepted");
  require(layout.preview(*first, Prop::rock, {-7.33F, -1.18F, 0}).code == PlacementCode::OVERLAP,
          "Sphere ignored");
  for (auto pivot : {deck.foot_m, deck.end_m}) {
    const auto hit = first->surface_below({pivot.x, pivot.y, 64}, 128);
    require(hit && hit->position == pivot && pivot.z > first->lakes.front().center.z,
            "Floating bank");
  }
  checked(world.apply_file(directory / "bridge.json"));
  const auto bridge = world.snapshot();
  const auto& item = bridge->placements.back();
  const auto distance = [](world::Vec3 p, world::Vec3 q) {
    return std::hypot(p.x - q.x, p.y - q.y, p.z - q.z);
  };
  require(distance(deck.foot_m, item.position) <= .001 && distance(deck.end_m, item.end) <= .001,
          "Bridge differs from cursor");
  checked(layout.build(*bridge));
  require(layout.preview(*bridge, Prop::bridge, {}).code == PlacementCode::OVERLAP,
          "Two overlapping bridges");
  require(layout.preview(*bridge, Prop::rock, {4.55F, 0, 0}).code == PlacementCode::OVERLAP,
          "Pier overlap");
  auto submerged = *bridge;
  submerged.placements.push_back({"stone", "rock", {0, 0, -3.36F}, {}});
  require(layout.preview(*bridge, Prop::rock, {}).code == PlacementCode::UNDERWATER &&
              layout.build(submerged).code == "UNDERWATER" && layout.crossings.size() == 1,
          "Submerged placement and preview disagree or destroyed the accepted layout");
  checked(world.apply(R"({"schema":1,"id":"unplace","op":"undo"})"));
  identical(*world.snapshot(), *first);
  checked(world.apply(R"({"schema":1,"id":"redoplace","op":"redo"})"));
  identical(*world.snapshot(), *bridge);
  checked(world.apply(
      R"({"schema":1,"id":"drag","op":"path","replace_id":"ford","points_mm":[[-6800,1500],[6700,480]],"width_mm":2150})"));
  const auto moved = world.snapshot();
  require(moved->paths.size() == 1 && moved->paths[0].id == "ford" &&
              moved->paths[0].points.size() == 2 && moved->world_hash != bridge->world_hash,
          "Drag did not edit the existing path");
  checked(world.apply(
      R"({"schema":1,"id":"drag2","op":"path","replace_id":"ford","points_mm":[[-6500,5000],[8000,4000]],"width_mm":2000})"));
  const auto moved_again = world.snapshot();
  std::string command;
  checked(world.inspect("ford", command));
  require(command.find("drag2") != std::string::npos, "Stale inspect value");
  require(
      !world.apply(
          R"({"schema":1,"id":"bad","op":"path","replace_id":"ball","points_mm":[[-6500,0],[6500,0]],"width_mm":1800})") &&
          world.snapshot() == moved_again,
      "Bad target committed");
  checked(world.apply(R"({"schema":1,"id":"back","op":"undo"})"));
  identical(*world.snapshot(), *moved);
  checked(world.apply(R"({"schema":1,"id":"forward","op":"redo"})"));
  identical(*world.snapshot(), *moved_again);
  std::string json;
  checked(world.serialize(json));
  World other;
  checked(other.load(json));
  identical(*world.snapshot(), *other.snapshot());
  require(banks->paths.empty() && banks->placements.size() == 1, "Immutable base changed");
}

void anchors() {
  World world;
  checked(world.load(
      R"({"schema":1,"commands":[{"schema":1,"id":"ball","op":"place","prefab":"jolt-ball","position_mm":[0,0,500]}]})"));
  const auto first = world.snapshot();
  const auto handle = first->placements.front().handle;
  checked(world.apply(
      R"({"schema":1,"op":"place","prefab":"jolt-ball","anchor":"ground","id":"move","replace_id":"ball","position_mm":[3200,0,0]})"));
  const auto second = world.snapshot();
  const auto& item = second->placements.front();
  require(!second->resolve(handle) && second->placements.size() == 1 && item.id == "ball" &&
              item.grounded && placement::ball_center(*second, item) == world::Vec3{3.2F, 0, .5F},
          "Ball pivot or handle invalid");
  checked(world.apply(R"({"schema":1,"id":"undo","op":"undo"})"));
  identical(*world.snapshot(), *first);
  require(!world.snapshot()->resolve(handle) && !world.snapshot()->resolve(item.handle),
          "Reused a stale handle");
  checked(world.apply(R"({"schema":1,"id":"redo","op":"redo"})"));
  identical(*world.snapshot(), *second);
  require(!world.snapshot()->resolve(item.handle), "Stale handle survived redo");
  Layout layout;
  auto slope = ground(0, .25F);
  const auto ball = layout.preview(slope, Prop::ball, {-2, 1.3F, 0});
  require(static_cast<bool>(ball), "Mild slope rejected");
  near((ball.center_m.z - .25 * ball.center_m.x) / std::hypot(1, .25), .5, 1e-5);
  require(layout.preview(ground(0, 2), Prop::ball, {}).code == PlacementCode::TOO_STEEP &&
              layout.preview(ground(0, 2), Prop::rock, {}).code == PlacementCode::TOO_STEEP,
          "Steep slope accepted");
  auto trial = *second;
  trial.placements.push_back({"rock", "rock", {1, 0, .12F}, {}});
  require(layout.build(trial).code == "INVALID_ANCHOR", "Floating rock accepted");
  trial.placements.back().position = {1, 0, 0};
  checked(layout.build(trial));
  require(layout.preview(trial, Prop::ball, {1.45F, 0, 0}).code == PlacementCode::OVERLAP,
          "Collision missed");
  trial.placements.back().position = {3, 0, 0};
  require(layout.build(trial).code == "OVERLAP", "Overlapping command accepted");
  trial.placements.back().prefab = "jolt-ball";
  require(layout.build(trial).code == "MULTIPLE_BALLS", "Duplicate sphere accepted");
}
} // namespace

int main(int argc, char** argv) {
  require(argc == 2, "Expected example directory");
  path_history(argv[1]);
  anchors();
}
