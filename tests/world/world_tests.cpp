#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <wind/world/world.hpp>

namespace {

using namespace wind::world;
constexpr std::string_view empty = R"({"schema":1,"commands":[]})";
constexpr std::string_view place =
    R"({"schema":1,"id":"mast","op":"place","prefab":"rotor","position_mm":[1000,-750,1240]})";
constexpr std::string_view undo = R"({"schema":1,"id":"u","op":"undo"})";
constexpr std::string_view redo = R"({"schema":1,"id":"r","op":"redo"})";
constexpr std::string_view stroke =
    R"({"schema":1,"id":"hill","op":"terrain.stroke","center_mm":[-16000,-16000],)"
    R"("delta_mm":2000,"radius_mm":6000,"falloff":"smooth"})";
constexpr std::string_view lake =
    R"({"schema":1,"id":"lake","op":"lake","center_mm":[1000,0],"level_mm":-400,)"
    R"("depth_mm":1400,"radius_mm":7000,"falloff":"smooth"})";
constexpr std::string_view path =
    R"({"schema":1,"id":"trail","op":"path","points_mm":[[0,0],[9000,9000]],"width_mm":2000})";
constexpr std::string_view inputs =
    R"({"schema":1,"events":[{"tick":1,"command":{"schema":1,"id":"p","op":"play"}},)"
    R"({"tick":10,"command":{"schema":1,"id":"s","op":"stop"}}]})";

[[noreturn]] void fail(std::string_view message) {
  std::cerr << "World test failed: " << message << '\n';
  std::exit(EXIT_FAILURE);
}

void expect(bool valid, std::string_view message) {
  if (!valid) {
    fail(message);
  }
}

void accept(const Status& result) {
  if (!result) {
    std::cerr << result.code << " " << result.pointer << " ";
    fail(result.message);
  }
}

void same_geometry(const Snapshot& a, const Snapshot& b) {
  expect(a.world_hash == b.world_hash, "world hash mismatch");
  for (std::size_t i = 0; i < a.chunks.size(); ++i) {
    const auto& left = *a.chunks[i];
    const auto& right = *b.chunks[i];
    expect(left.id == right.id && left.positions == right.positions &&
               left.normals == right.normals && left.triangles == right.triangles,
           "geometry differs after replay");
  }
}

void terrain_transactions() {
  World world;
  accept(world.load(empty));
  const auto initial = world.snapshot();
  for (const auto& chunk : initial->chunks) {
    expect(chunk->positions.size() == std::size_t{33} * 33 &&
               chunk->normals.size() == chunk->positions.size() && chunk->triangles.size() == 2048,
           "terrain topology");
    for (const auto& normal : chunk->normals) {
      expect(normal == Vec3{0, 0, 1}, "flat terrain normal");
    }
    for (const auto& triangle : chunk->triangles) {
      expect(std::ranges::max(triangle.indices) < chunk->positions.size() &&
                 triangle.material_id == 1,
             "invalid index or material");
    }
  }

  accept(world.apply(stroke));
  const auto hill = world.snapshot();
  expect(hill->world_hash != initial->world_hash, "inactive stroke");
  std::string scene;
  accept(world.serialize(scene));
  World candidate(world);
  accept(candidate.load(scene));
  expect(candidate.snapshot()->chunks == hill->chunks, "reloading identical terrain remeshed it");
  accept(candidate.load(empty));
  const auto cleared = candidate.snapshot();
  same_geometry(*initial, *cleared);
  expect(world.snapshot() == hill, "candidate load leaked into active world");
  for (std::size_t i = 0; i < hill->chunks.size(); ++i) {
    expect((hill->chunks[i] != initial->chunks[i]) == (i == 0), "unexpected chunk invalidation");
    expect((hill->chunks[i] != cleared->chunks[i]) == (i == 0), "reload invalidation on removal");
  }
  const auto top = hill->surface_below({-16, -16, 10}, 20);
  expect(top && top->position.z == 2 && top->distance == 8 && top->chunk_id == 0, "hill apex");
  float previous = 3.0F;
  for (int i = 0; i <= 6; ++i) {
    const auto sample = hill->surface_below({-16 + static_cast<float>(i), -16, 3}, 4);
    if (!sample || sample->position.z >= previous || sample->normal.z <= 0.0F) {
      fail("non-monotone falloff or inverted face");
    }
    if (i == 1 || i == 5) {
      expect(i == 1 ? sample->position.z > 1.67F : sample->position.z < 0.33F,
             "smooth falloff became linear");
    }
    previous = sample->position.z;
  }
  expect(previous == 0, "falloff edge");
  accept(world.apply(undo));
  expect(world.has_command("hill") && world.has_command("u") && !world.has_command("r"),
         "undo history must reserve operation IDs");
  same_geometry(*initial, *world.snapshot());
  accept(world.apply(redo));
  same_geometry(*hill, *world.snapshot());

  accept(world.apply(lake));
  const auto basin = world.snapshot();
  const auto deep = basin->surface_below({1, 0, 2}, 10);
  expect(deep && std::abs(deep->position.z + 1.8F) < 1e-5F && basin->lakes.size() == 1 &&
             basin->lakes.front().center.z == -0.4F,
         "lake bed and level");
  for (std::size_t y = 0; y <= 32; ++y) {
    const auto& left = *basin->chunks[0];
    const auto& right = *basin->chunks[1];
    const auto row = 33 * y;
    expect(left.positions[row + 32] == right.positions[row] &&
               left.normals[row + 32] == right.normals[row],
           "chunk seam");
  }

  accept(world.apply(path));
  const auto paved = world.snapshot();
  const auto trail = paved->surface_below({4.5F, 4.5F, 10}, 20);
  const auto soil = paved->surface_below({-8.5F, 7.5F, 10}, 20);
  expect(trail && trail->material_id == 2 && soil && soil->material_id == 1 &&
             paved->paths.size() == 1,
         "path material mask");
  std::string saved;
  accept(world.serialize(saved));
  World reloaded;
  accept(reloaded.load(saved));
  same_geometry(*paved, *reloaded.snapshot());
}

void volumetric_queries() {
  TerrainChunkMesh slope;
  slope.positions = {{-17, -17, 1.402F}, {-16, -17, 1.854F}, {-16, -16, 2}};
  slope.triangles = {{{0, 1, 2}, 1}};
  const auto apex = slope.raycast({-16, -16, 10}, {0, 0, -1}, 8);
  expect(apex && apex->position == slope.positions[2] && apex->distance == 8,
         "ray through vertex rounded away from apex");

  // Two stacked horizontal surfaces and a vertical wall have no single-valued height.
  TerrainChunkMesh mesh;
  mesh.id = 8;
  mesh.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 2}, {1, 0, 2}, {0, 1, 2}, {0, 0, 3}};
  mesh.triangles = {{{0, 1, 2}, 1}, {{3, 4, 5}, 2}, {{0, 2, 6}, 3}};
  const auto upper = mesh.raycast({0.2F, 0.2F, 4}, {0, 0, -10}, 3);
  const auto lower = mesh.raycast({0.2F, 0.2F, 1}, {0, 0, -1}, 1);
  const auto wall = mesh.raycast({-1, 0.2F, 1}, {2, 0, 0}, 2);
  expect(upper && upper->distance == 2 && upper->material_id == 2 && upper->chunk_id == 8,
         "nearest surface from above");
  expect(lower && lower->distance == 1 && lower->material_id == 1, "surface below overhang");
  expect(wall && wall->material_id == 3 && wall->normal.x == 1, "vertical wall");
  expect(!mesh.raycast({0.2F, 0.2F, 4}, {0, 0, -1}, 1.9F) && !mesh.raycast({}, {}, 1) &&
             !mesh.raycast({}, {0, 0, 1}, std::numeric_limits<float>::quiet_NaN()),
         "invalid or short ray accepted");
}

void history_and_handles() {
  World world;
  expect(!world.snapshot() && world.apply(place).code == "NO_WORLD", "uninitialized state");
  accept(world.load(empty));
  const auto base = world.snapshot();
  accept(world.apply(place));
  const auto placed = world.snapshot();
  const auto handle = placed->placements.at(0).handle;
  const auto* found = placed->resolve(handle);
  expect(found && found->position == Vec3{1, -0.75F, 1.24F} && found->prefab == "rotor" &&
             placed->chunks == base->chunks,
         "placement conversion and mesh reuse");
  accept(world.apply(undo));
  expect(!world.snapshot()->resolve(handle) && placed->resolve(handle), "retired handle");
  same_geometry(*base, *world.snapshot());
  std::string checkpoint;
  accept(world.serialize(checkpoint));
  accept(world.load(checkpoint));
  accept(world.apply(redo));
  const auto restored = world.snapshot();
  const auto fresh = restored->placements.at(0).handle;
  expect(restored->world_hash == placed->world_hash && !restored->resolve(handle) &&
             restored->resolve(fresh) && fresh.slot == handle.slot,
         "stale handle after redo");
  accept(world.apply(stroke));
  expect(world.snapshot()->resolve(fresh) != nullptr, "manual override lost during regeneration");
  accept(world.apply(R"({"schema":1,"op":"undo","id":"u2"})"));
  accept(world.apply(path));
  expect(world.apply(R"({"schema":1,"op":"redo","id":"r2"})").code == "NO_REDO",
         "redo branch not invalidated");
  expect(world.apply(stroke).code == "DUPLICATE_ID", "retired operation ID reused");
  accept(world.serialize(checkpoint));
  accept(world.load(checkpoint));
  expect(!world.snapshot()->resolve(fresh), "stale handle accepted after reload");
}

void rejection_is_atomic() {
  World world;
  accept(world.load(empty));
  accept(world.apply(place));
  const auto valid = world.snapshot();
  std::string saved;
  accept(world.serialize(saved));
  for (
      std::string_view invalid :
      {R"({"schema":1,"op":"play","id":"mast"})",
       R"({"schema":1,"op":"play","id":"x","extra":false})",
       R"({"schema":1,"op":"play","id":"x","id":"other"})",
       R"({"schema":1,"op":"place","id":"x","position_m":[1,2,3],"prefab":"marker"})",
       R"({"schema":1,"op":"place","id":"x","position_mm":[1,2.0,3],"prefab":"a"})",
       R"({"schema":1,"op":"place","id":"x","position_mm":[18446744073709551615,2,3],"prefab":"a"})",
       R"({"schema":1,"op":"path","id":"x","points_mm":[[1,2],[1,2]],"width_mm":1800})",
       R"({"schema":2,"op":"play","id":"x"})", R"({"schema":1,"op":"launch","id":"x"})",
       R"({"schema":1,"op":"play","id":"bad id"})", R"({"schema":1,"op":"play","id":"x"}false)"}) {
    const auto rejected = world.apply(invalid);
    expect(rejected.exit_code == 2 && world.snapshot() == valid, "invalid command mutated state");
  }
  expect(world.load(R"({"schema":1,"generator":2,"commands":[]})").exit_code == 2 &&
             world.load(R"({"schema":1,"commands":[],"base_world_hash":"forged"})").exit_code ==
                 2 &&
             world.load(R"({"schema":1,"commands":[],"command_ticks":[1]})").exit_code == 2 &&
             world.snapshot() == valid,
         "invalid load published a revision");
  const auto replay = world.replay(R"({"schema":1,"events":[
    {"tick":1,"command":{"schema":1,"op":"play","id":"p1"}},
    {"tick":2,"command":{"schema":1,"op":"play","id":"p2"}}]})",
                                   2);
  expect(replay.exit_code == 3 && replay.pointer == "/events/1/command/op" &&
             world.snapshot() == valid,
         "invalid batch partially committed");
  std::string after;
  accept(world.serialize(after));
  expect(saved == after, "failed transaction changed serialized bytes");
}

void replay_ticks() {
  World partial;
  accept(partial.load(empty));
  accept(partial.replay(inputs, 1));
  expect(partial.snapshot()->playing && partial.snapshot()->tick == 1, "inclusive replay boundary");
  accept(partial.apply(undo));
  expect(!partial.snapshot()->playing, "transport undo");
  accept(partial.apply(redo));
  expect(partial.snapshot()->playing, "transport redo");
  expect(partial.replay(inputs, 0).code == "INVALID_TICK", "backward replay accepted");
  World complete;
  accept(complete.load(empty));
  accept(complete.replay(inputs, 10));
  expect(!complete.snapshot()->playing && complete.snapshot()->tick == 10, "stop event");
  expect(complete.snapshot()->playing_ticks == 9, "timer did not freeze at stop");
  World retimed;
  accept(retimed.load(empty));
  std::string later(inputs);
  later.replace(later.find("tick\":1,") + 6, 1, "3");
  accept(retimed.replay(later, 10));
  expect(retimed.snapshot()->playing_ticks == 7 &&
             retimed.snapshot()->world_hash != complete.snapshot()->world_hash,
         "command timing missing from state hash");
  std::string checkpoint;
  accept(complete.serialize(checkpoint));
  World loaded;
  accept(loaded.load(checkpoint));
  same_geometry(*complete.snapshot(), *loaded.snapshot());
  std::string roundtrip;
  accept(loaded.serialize(roundtrip));
  expect(checkpoint == roundtrip, "replay ticks not persisted");
}

void concurrent_writers() {
  World world;
  accept(world.load(empty));
  std::barrier phase(2);
  constexpr std::size_t pairs = 16;
  const auto writer = [&](char prefix) {
    for (std::size_t i = 0; i < pairs; ++i) {
      std::string command(place);
      command.replace(command.find("mast"), 4, std::string(1, prefix).append(std::to_string(i)));
      phase.arrive_and_wait();
      const auto result = world.apply(command);
      if (result.code == "REVISION_CONFLICT") {
        // The other writer is now at the barrier, so one retry must suffice.
        accept(world.apply(command));
      } else {
        accept(result);
      }
      phase.arrive_and_wait();
    }
  };
  std::jthread first(writer, 'a');
  std::jthread second(writer, 'b');
  first.join();
  second.join();
  const auto complete = world.snapshot();
  expect(complete->placements.size() == 2 * pairs, "lost concurrent update");
  for (const auto& record : complete->placements) {
    expect(complete->resolve(record.handle) == &record, "incorrect handle after concurrent edit");
  }
}

void concurrent_snapshot_handoff() {
  World world;
  accept(world.load(empty));
  constexpr int passes = 32;
  std::barrier phase(2);
  std::jthread reader([&]() {
    for (int i = 0; i < passes; ++i) {
      const auto retained = world.snapshot();
      phase.arrive_and_wait();
      const auto concurrent = world.snapshot();
      expect(concurrent && !concurrent->world_hash.empty(), "unpublished snapshot read");
      std::string bytes;
      accept(world.serialize(bytes));
      phase.arrive_and_wait();
      expect(retained->playing == (i % 2 != 0) && retained->chunks[0]->triangles.size() == 2048,
             "retained snapshot changed under reader");
      expect(world.snapshot()->playing != retained->playing, "revision not visible after handoff");
      phase.arrive_and_wait();
    }
  });
  for (int i = 0; i < passes; ++i) {
    phase.arrive_and_wait();
    accept(i % 2 == 0 ? world.apply(R"({"schema":1,"id":"run","op":"play"})") : world.load(empty));
    phase.arrive_and_wait();
    phase.arrive_and_wait();
  }
}

} // namespace

int main() {
  terrain_transactions();
  volumetric_queries();
  history_and_handles();
  rejection_is_atomic();
  replay_ticks();
  concurrent_snapshot_handoff();
  concurrent_writers();
  std::cout << "World transactions, terrain queries, replay and snapshot handoff passed\n";
}
