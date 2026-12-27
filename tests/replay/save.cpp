#include "test.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <wind/replay/save_package.hpp>
#include <wind/world/world.hpp>

namespace wind::replay::test {

void save_tests(const fs::path& directory) {
  SavePackage live;
  world::World world;
  checked(world.load(empty));
  const auto original = world.snapshot();
  std::string bytes = "previous";
  expect(live.serialize(bytes).code == Error::invalid_state && bytes == "previous",
         "empty serialization changed output");
  expect(live.restore_world(world).code == Error::invalid_world && world.snapshot() == original,
         "empty restore changed world");

  for (int remainder = 0; remainder < 64; ++remainder) {
    checked(live.load_file(directory / ("block-" + std::to_string(remainder))));
  }
  std::cout << "Verified both independent checksums at all 64 block remainders\n";
  checked(live.load_file(directory / "legacy.json"));
  expect(live.seed() == 0xfedcba9876543210ULL && live.tick() == 123 && live.bodies().size() == 2 &&
             live.bodies().front().id == 7 && live.bodies().back().id == 42 &&
             live.bodies().front().state.tick == 123 && live.bodies().front().state.active &&
             std::bit_cast<std::uint32_t>(live.bodies().front().state.velocity.y) == 0x80000000U &&
             live.trails().empty() && live.fractures().empty(),
         "migration lost physics or seed");
  checked(live.restore_world(world));
  const auto restored = world.snapshot();
  const auto hit = restored->surface_below({-12, -12, 10}, 20);
  expect(hit && hit->position.z == 1 && restored->playing_ticks == 121 &&
             restored->world_hash == live.world_hash() && restored->placements.empty() &&
             world.has_command("post"),
         "migration lost terrain or history");
  world::World branch(world);
  checked(branch.apply(R"({"schema":1,"id":"redo","op":"redo"})"));
  expect(branch.snapshot()->placements.size() == 1 &&
             branch.snapshot()->placements.front().id == "post",
         "redo lost after migration");
  checked(live.serialize(bytes));
  checked(live.save_file(directory / "migrated.json"));
  SavePackage restarted;
  checked(restarted.load_file(directory / "migrated.json"));
  std::string again;
  checked(restarted.serialize(again));
  expect(again == bytes, "non-idempotent migration");

  constexpr std::array trails{TrailDelta{99, 0.125F}, TrailDelta{3, 0.03125F}};
  constexpr std::array fractures{FractureDelta{123, 4, 7}, FractureDelta{98, 1, 42}};
  checked(live.capture(world, live.seed(), live.bodies(), trails, fractures));
  checked(live.save_file(directory / "active.json"));
  checked(live.serialize(bytes));
  for (int i = 0; i < 30; ++i) {
    checked(live.load_file(directory / "active.json"));
    checked(live.serialize(again));
    expect(again == bytes && live.fractures().size() == 2 && live.fractures().front().tick == 98 &&
               live.trails().front().cell == 3 && live.bodies().size() == 2,
           "unstable restart");
  }
  expect(live.save_file(directory).code == Error::io, "renamed over directory");
  expect(live.save_file(directory / "absent/save").code == Error::io, "missing parent");
  expect(SavePackage{}.save_file(directory / "active.json").code == Error::invalid_state,
         "empty save replaced valid file");
  auto body = live.bodies().front();
  ++body.state.tick;
  expect(live.capture(world, 0, std::span(&body, 1)).code == Error::invalid_state, "mistimed body");
  body.state.tick = 123;
  body.state.velocity.z = std::numeric_limits<float>::infinity();
  expect(live.capture(world, 0, std::span(&body, 1)).code == Error::invalid_state,
         "nonfinite sample");
  const auto bad = [&](std::string_view name, Error expected) {
    const auto status = live.load_file(directory / name);
    if (status.code != expected) {
      std::cerr << name << " got " << static_cast<int>(status.code) << " expected "
                << static_cast<int>(expected) << '\n';
      expect(false, status.message);
    }
    checked(live.serialize(again));
    expect(again == bytes && world.snapshot() == restored, "failed load changed live state");
    std::cout << name << " rejected (" << status.message << "), state retained\n";
  };
  bad("flip", Error::integrity);
  bad("truncated", Error::malformed);
  bad("lf", Error::malformed);
  bad("v999", Error::unsupported_version);
  bad("fnv", Error::integrity);
  bad("sha", Error::integrity);
  bad("legacy-sha", Error::integrity);
  bad("missing", Error::missing_field);
  bad("missing-body", Error::missing_field);
  bad("unknown", Error::unexpected_field);
  bad("duplicate-key", Error::duplicate_key);
  bad("base", Error::invalid_world);
  bad("partial-terrain", Error::missing_field);
  bad("stale-terrain", Error::invalid_world);
  bad("unknown-terrain", Error::unexpected_field);
  bad("legacy-terrain", Error::unexpected_field);
  bad("time", Error::invalid_world);
  bad("fingerprint", Error::invalid_world);
  bad("duplicate-id", Error::invalid_state);
  bad("duplicate-plank", Error::invalid_state);
  bad("duplicate-cell", Error::invalid_state);
  bad("missing-body-id", Error::invalid_state);
  bad("nan", Error::invalid_state);
  bad("overflow", Error::malformed);
  bad("depth", Error::malformed);
  bad("oversized", Error::budget);
  bad("absent", Error::io);

  // Race publication against capture. Each pair of scene and fingerprint must
  // describe exactly one pinned world revision even when the editor advances.
  world::World changing(world);
  std::jthread writer([&] {
    for (int i = 0; i < 50; ++i) {
      checked(changing.replay(R"({"schema":1,"events":[]})", 124U + static_cast<unsigned>(i)));
    }
  });
  for (int i = 0; i < 25; ++i) {
    SavePackage copy;
    checked(copy.capture(changing, 1, {}));
    checked(copy.serialize(again));
    checked(copy.load(again));
  }
  std::cout << "v1 -> v2, undo/redo, signed zero, atomic save, 30 reloads and pinned capture OK\n";

  world::World terrain;
  checked(terrain.load_file(directory / "hill_and_lake.json"));
  checked(terrain.apply_file(directory / "raise_island.json"));
  const auto island = terrain.snapshot();
  SavePackage edited;
  checked(edited.capture(terrain, live.seed(), {}));
  checked(edited.save_file(directory / "island.json"));
  checked(restarted.load_file(directory / "island.json"));
  checked(restarted.restore_world(terrain));
  const auto loaded = terrain.snapshot();
  expect(loaded->revision == 9 && loaded->seed == 9173 &&
             loaded->world_hash == island->world_hash && loaded->lakes == island->lakes &&
             restarted.seed() == live.seed(),
         "lost terrain metadata");
  for (const auto& mesh : island->chunks) {
    const auto& copy = *loaded->chunks.at(mesh->id);
    expect(copy.positions == mesh->positions && copy.normals == mesh->normals &&
               copy.triangles == mesh->triangles && copy.water == mesh->water &&
               copy.shore == mesh->shore,
           "terrain changed on save and restore");
  }
  std::cout
      << "Restored revision 9 with separate world and session seeds and four identical meshes\n";
}

} // namespace wind::replay::test
