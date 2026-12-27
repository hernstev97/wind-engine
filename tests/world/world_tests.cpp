#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <set>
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
  expect(a.world_hash == b.world_hash && a.seed == b.seed && a.lakes == b.lakes,
         "world identity or lakes differ");
  for (std::size_t i = 0; i < a.chunks.size(); ++i) {
    const auto& left = *a.chunks[i];
    const auto& right = *b.chunks[i];
    expect(left.id == right.id && left.positions == right.positions &&
               left.normals == right.normals && left.triangles == right.triangles &&
               left.shore == right.shore && left.water == right.water,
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

// Match by world-space point, independent of vertex order and row layout.
void check_join(const Snapshot& snapshot, bool flooded) {
  struct Sample {
    Vec3 point, normal;
    ShoreSample shore;
    unsigned copies;
  };
  std::map<std::array<float, 2>, Sample> shared;
  std::map<std::array<float, 4>, std::array<unsigned, 2>> joined_edges;
  std::array<std::set<std::array<float, 4>>, 4> water_edges;
  std::size_t damp = 0;
  for (const auto& ptr : snapshot.chunks) {
    const auto& chunk = *ptr;
    expect(chunk.id < 4 && chunk.positions.size() == std::size_t{129} * 129 &&
               chunk.triangles.size() == std::size_t{2} * 128 * 128 &&
               chunk.shore.size() == chunk.positions.size() &&
               chunk.normals.size() == chunk.positions.size(),
           "incomplete vertex channels");
    for (std::size_t i = 0; i < chunk.positions.size(); ++i) {
      const auto p = chunk.positions[i];
      const auto n = chunk.normals[i];
      const auto w = chunk.shore[i].wetness();
      expect(w >= 0 && w <= 1 && n.z > 0 && std::abs(n.x * n.x + n.y * n.y + n.z * n.z - 1) < 1e-5F,
             "vertex data");
      expect(std::abs(p.z * 1000 - std::round(p.z * 1000)) < 0.001F, "submillimeter displacement");
      if (w > 0 && w < 1) {
        ++damp;
      }
      if (p.x != 0 && p.y != 0) {
        continue;
      }
      auto& match = shared.try_emplace({p.x, p.y}, Sample{p, n, chunk.shore[i], 0}).first->second;
      expect(match.point == p && match.normal == n && match.shore == chunk.shore[i],
             "cracked position, normal or shore attribute");
      ++match.copies;
    }
    // Equal seam vertices alone wouldn't detect a missing strip of triangles.
    // Count each directed edge from both adjacent chunks.
    for (const auto& face : chunk.triangles) {
      auto prev = face.indices.back();
      for (const auto index : face.indices) {
        const auto a = chunk.positions.at(prev);
        const auto b = chunk.positions.at(index);
        prev = index;
        if ((a.x == 0 && b.x == 0) || (a.y == 0 && b.y == 0)) {
          expect(std::abs(a.x - b.x) + std::abs(a.y - b.y) == 0.25F, "bad seam edge length");
          const bool ascending = a.x < b.x || a.y < b.y;
          const auto low = ascending ? a : b;
          const auto high = ascending ? b : a;
          ++joined_edges[{low.x, low.y, high.x, high.y}][ascending ? 0 : 1];
        }
      }
    }
    for (const auto& face : chunk.water) {
      for (const auto& vertex : face) {
        const auto p = vertex.position;
        expect(p.z == -0.66F && vertex.depth_m >= 0, "water surface moved off plane");
        const std::array<float, 4> key{p.x, p.y, p.z, vertex.depth_m};
        if (p.x == 0) {
          water_edges[chunk.id & 1U].insert(key);
        }
        if (p.y == 0) {
          water_edges[2U + (chunk.id >> 1U)].insert(key);
        }
      }
    }
  }
  expect(shared.size() == 513, "incomplete seam coverage");
  expect(joined_edges.size() == 512 &&
             std::ranges::all_of(
                 joined_edges, [](const auto& pair) { return pair.second == std::array{1U, 1U}; }),
         "missing, duplicated or reversed boundary faces");
  for (const auto& [key, sample] : shared) {
    expect(sample.copies == (key[0] == 0 && key[1] == 0 ? 4U : 2U), "missing edge partner");
  }
  expect(water_edges[0] == water_edges[1] && water_edges[2] == water_edges[3],
         "water edge mismatch");
  expect(flooded ? (damp > 50 && !water_edges[0].empty() && !water_edges[2].empty())
                 : (damp == 0 && water_edges[0].empty() && water_edges[2].empty()),
         "inactive or stale waterline");
  std::cout << "Four-way join: " << shared.size() << " XY positions, " << joined_edges.size()
            << " paired edges, gap 0 mm, identical normals and wetness, " << damp
            << " partial wet vertices, origin " << shared.at({0, 0}).point.z << " m\n";
}

void dry_hollow(const Snapshot& snapshot) {
  const auto& mesh = *snapshot.chunks[0];
  const auto& pool = snapshot.lakes.at(0);
  unsigned candidates = 0;
  for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
    const auto p = mesh.positions[i];
    if (p.x <= -8 && p.y <= -5 &&
        std::hypot(p.x - pool.center.x, p.y - pool.center.y) < pool.radius && p.z > pool.center.z &&
        p.z < pool.center.z + .43F) {
      expect(mesh.shore[i].wetness() == 0, "disconnected hollow marked as lakeshore");
      ++candidates;
    }
  }
  expect(candidates > 10, "hollow must exercise the in-band height test");
  std::cout << "Dry hollow: " << candidates
            << " vertices inside brush and wet elevation, zero wetness\n";
}

void cross_chunk_shore() {
  // All open water is west of the seam. One connected band extends east.
  World world;
  accept(world.load(R"({"schema":1,"generator":2,"commands":[)"
                    R"({"schema":1,"id":"pond","op":"lake","center_mm":[-2000,-8000],)"
                    R"("radius_mm":5000,"depth_mm":1,"water_level_mm":-200,)"
                    R"("wet_band_mm":300,"falloff":"smooth"}]})"));
  const auto wet = world.snapshot();
  const auto damp = [](const ShoreSample& sample) { return sample.wetness() > 0; };
  expect(!wet->chunks[0]->water.empty() && wet->chunks[1]->water.empty() &&
             std::ranges::any_of(wet->chunks[1]->shore, damp),
         "shore did not cross the seam");
  accept(world.apply(R"({"schema":1,"id":"fill","op":"terrain.stroke","center_mm":[-2000,-8000],)"
                     R"("radius_mm":1000,"delta_mm":500,"falloff":"smooth"})"));
  const auto dry = world.snapshot();
  expect(dry->chunks[0]->water.empty() && dry->chunks[1]->positions == wet->chunks[1]->positions &&
             std::ranges::none_of(dry->chunks[0]->shore, damp) &&
             std::ranges::none_of(dry->chunks[1]->shore, damp) &&
             std::ranges::any_of(wet->chunks[1]->shore, damp) && wet->chunks[2] == dry->chunks[2] &&
             wet->chunks[3] == dry->chunks[3],
         "severed shore persisted, escaped its snapshot or rebuilt unrelated chunks");
  accept(world.apply(undo));
  same_geometry(*wet, *world.snapshot());
  accept(world.apply(redo));
  same_geometry(*dry, *world.snapshot());
}

void terrain_scene(const char* scene, const char* edit) {
  World world;
  accept(world.load_file(scene));
  const auto pool = world.snapshot();
  check_join(*pool, true);
  dry_hollow(*pool);
  accept(world.apply_file(edit));
  const auto island = world.snapshot();
  check_join(*island, true);
  dry_hollow(*island);
  for (std::size_t i = 0; i < pool->chunks.size(); ++i) {
    const auto query = [](const TerrainChunkMesh& mesh) {
      return mesh.raycast({0, 0, 20}, {0, 0, -1}, 40);
    };
    const auto below = query(*pool->chunks[i]);
    const auto above = query(*island->chunks[i]);
    expect(below && above && below->position.z < -0.66F && above->position.z > 3 &&
               std::abs(above->position.z - below->position.z - 7.95F) < 1e-5F,
           "missing corner hit or incorrect stroke");
  }
  accept(world.apply(undo));
  same_geometry(*pool, *world.snapshot());
  accept(world.apply(redo));
  same_geometry(*island, *world.snapshot());
  std::cout << "Example at (0,0): four ray hits, 7950 mm stroke, " << pool->world_hash << " -> "
            << island->world_hash << '\n';
}

void terrain_profiles() {
  constexpr std::string_view seeded = R"({"schema":1,"generator":2,"seed":9173,"commands":[]})";
  constexpr std::string_view ridge =
      R"({"schema":1,"id":"ridge","op":"terrain.stroke",)"
      R"("center_mm":[-5400,4300],"radius_mm":10900,"delta_mm":9100,"falloff":"smooth","profile":"ridge"})";
  constexpr std::string_view basin =
      R"({"schema":1,"id":"pool","op":"lake",)"
      R"("center_mm":[1900,-900],"radius_mm":9400,"depth_mm":2800,"water_level_mm":-660,)"
      R"("wet_band_mm":430,"falloff":"smooth"})";
  World first;
  accept(first.load(seeded));
  accept(first.apply(ridge));
  const auto high = first.snapshot();
  check_join(*high, false);
  accept(first.apply(basin));
  const auto pool = first.snapshot();
  check_join(*pool, true);
  expect(pool->revision == 2 && pool->lakes.size() == 1 && pool->lakes[0].wet_band_mm == 430 &&
             pool->lakes[0].water_level_mm == -660 && pool->seed == 9173,
         "missing lake parameters");
  const auto top = high->surface_below({0, 0, 20}, 30);
  const auto bed = pool->surface_below({0, 0, 20}, 30);
  expect(top && top->position.z > 1 && bed && bed->position.z < -1,
         "hill and lake must displace the shared corner");
  World second;
  accept(second.load(seeded));
  accept(second.apply(ridge));
  accept(second.apply(basin));
  same_geometry(*pool, *second.snapshot());
  std::string saved;
  accept(first.serialize(saved));
  World restarted;
  accept(restarted.load(saved));
  same_geometry(*pool, *restarted.snapshot());
  accept(restarted.apply(undo));
  same_geometry(*high, *restarted.snapshot());
  accept(restarted.apply(redo));
  same_geometry(*pool, *restarted.snapshot());
  expect(restarted.snapshot()->revision == 4, "undo reverted revision counter");
  saved.replace(saved.find("9173"), 4, "9174");
  accept(second.load(saved));
  expect(second.snapshot()->world_hash != pool->world_hash &&
             second.snapshot()->chunks[2]->positions != pool->chunks[2]->positions,
         "ridge ignored changed seed");
  accept(second.load(seeded));
  accept(
      second.apply(R"({"schema":1,"id":"crater","op":"terrain.stroke","center_mm":[0,0],)"
                   R"("radius_mm":5000,"delta_mm":-2000,"profile":"crater","falloff":"smooth"})"));
  auto crater = second.snapshot();
  const auto floor = crater->surface_below({0, 0, 4}, 10);
  const auto rim = crater->surface_below({4, 0, 4}, 10);
  const auto outside = crater->surface_below({5, 0, 4}, 10);
  expect(floor && floor->position.z == -2 && rim && rim->position.z > 0.3F && outside &&
             outside->position.z == 0,
         "crater bowl, lip and falloff");
  check_join(*crater, false);
  accept(second.apply(R"({"schema":1,"id":"cut","op":"terrain.stroke","center_mm":[1250,3500],)"
                      R"("radius_mm":1100,"delta_mm":-700,"falloff":"smooth"})"));
  const auto cut = second.snapshot();
  expect(cut->chunks[0] == crater->chunks[0] && cut->chunks[1] == crater->chunks[1] &&
             cut->chunks[2] != crater->chunks[2] && cut->chunks[3] != crater->chunks[3] &&
             cut->chunks[2]->positions == crater->chunks[2]->positions &&
             cut->chunks[2]->normals != crater->chunks[2]->normals,
         "halo-only change lost or unrelated chunks rebuilt");
  check_join(*cut, false);
}

void volumetric_queries() {
  // The unnormalized ray lands exactly on the common edge at t = 1.
  // Independently rounded barycentric tests could reject both adjacent faces.
  TerrainChunkMesh quad;
  quad.positions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
  quad.triangles = {{{0, 1, 2}, 1}, {{0, 2, 3}, 2}};
  for (const float delta : {-0.125F, 0.0F, 0.125F}) {
    const auto hit = quad.raycast({5 + delta, 2 + delta, 5}, {-5, -2, -5}, 8);
    expect(hit && std::abs(hit->distance - std::sqrt(54.0F)) < 1e-6F &&
               std::abs(hit->position.x - delta) < 1e-6F &&
               std::abs(hit->position.y - delta) < 1e-6F && hit->position.z == 0,
           "missing shared diagonal");
  }
  expect(!quad.raycast({1.00001F, 1, 2}, {0, 0, -1}, 4), "edge tolerance enlarged quad");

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

void editor_transactions() {
  World world;
  accept(world.load(R"({"schema":1,"generator":2,"commands":[]})"));
  const auto initial = world.snapshot();
  accept(world.apply(R"({"schema":1,"id":"sweep","op":"terrain.stroke","center_mm":[-9000,-5000],)"
                     R"("trail_mm":[[9000,-5000],[-9000,-5000]],"delta_mm":1000,)"
                     R"("radius_mm":2000,"falloff":"smooth"})"));
  const auto raised = world.snapshot();
  for (const float x : {-9.0F, -4.25F, 0.0F, 5.75F, 9.0F}) {
    const auto hit = raised->surface_below({x, -5, 2}, 4);
    expect(hit && hit->position.z == 1, "Gaps or double application during a retraced drag");
  }
  expect(raised->revision == 1 && raised->chunks[2] == initial->chunks[2] &&
             raised->chunks[3] == initial->chunks[3],
         "Unrelated chunks rebuilt for drag");
  accept(world.apply(undo));
  expect(world.snapshot()->world_hash == initial->world_hash, "A drag must undo in one step");
  accept(world.apply(redo));
  expect(world.snapshot()->world_hash == raised->world_hash, "Swept terrain lost on redo");
  expect(world.apply(R"({"schema":1,"id":"bad","op":"terrain.stroke","center_mm":[0,0],)"
                     R"("trail_mm":[[0,0]],"delta_mm":10,"radius_mm":2000,"falloff":"smooth"})")
                 .code == "DEGENERATE_STROKE",
         "Accepted a zero-length segment");
  accept(
      world.apply(R"({"schema":1,"id":"pool","op":"lake","center_mm":[9000,9000],)"
                  R"("radius_mm":4000,"depth_mm":1750,"water_level_mm":-250,"falloff":"smooth"})"));
  const auto basin = world.snapshot();
  const auto change =
      R"({"schema":1,"id":"adjust","op":"lake.level","lake_id":"pool","water_level_mm":-600})";
  accept(world.apply(change));
  const auto adjusted = world.snapshot();
  const auto& water = adjusted->chunks[3]->water;
  expect(adjusted->lakes.size() == 1 && adjusted->lakes.front().water_level_mm == -600 &&
             !water.empty() && water.front()[0].position.z == -.6F &&
             adjusted->chunks[3]->positions == basin->chunks[3]->positions &&
             adjusted->chunks[1] == basin->chunks[1],
         "Moving water also moved the solid bed");
  expect(
      world.apply(
               R"({"schema":1,"id":"bad","op":"lake.level","lake_id":"sweep","water_level_mm":0})")
                  .code == "LAKE_NOT_ACTIVE" &&
          world.snapshot() == adjusted,
      "Invalid level target mutated state");
  std::string scene;
  accept(world.serialize(scene));
  World restarted;
  accept(restarted.load(scene));
  expect(restarted.snapshot()->chunks[3]->water == water, "Reload changed the free surface");
  accept(restarted.apply(R"({"schema":1,"id":"back","op":"undo"})"));
  expect(restarted.snapshot()->world_hash == basin->world_hash &&
             restarted.snapshot()->chunks[3]->water == basin->chunks[3]->water,
         "Undo after restart lost the old level");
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
  expect(world.load(R"({"schema":1,"generator":3,"commands":[]})").exit_code == 2 &&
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

int main(int argc, char** argv) {
  if (argc == 3) {
    terrain_scene(argv[1], argv[2]);
    return 0;
  }
  expect(argc == 1, "expected scene and edit or no arguments");
  terrain_transactions();
  terrain_profiles();
  cross_chunk_shore();
  volumetric_queries();
  editor_transactions();
  history_and_handles();
  rejection_is_atomic();
  replay_ticks();
  concurrent_snapshot_handoff();
  concurrent_writers();
  std::cout << "World transactions, terrain queries, replay and snapshot handoff passed\n";
}
