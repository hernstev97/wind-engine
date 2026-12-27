#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>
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
Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float dot(Vec3 a, Vec3 b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
float length(Vec3 p) {
  return std::sqrt(dot(p, p));
}

// Independent distance oracle. Unlike a vertical ray this handles the actual
// closest point on an edge, at a vertex or on the neighbouring inclined face.
float distance(Vec3 p, const std::array<Vec3, 3>& triangle) {
  const auto normal = cross(sub(triangle[1], triangle[0]), sub(triangle[2], triangle[0]));
  float best = std::numeric_limits<float>::max();
  bool inside = true;
  for (std::size_t edge = 0; edge < 3; ++edge) {
    const auto offset = sub(p, triangle[edge]);
    const auto axis = sub(triangle[(edge + 1) % 3], triangle[edge]);
    inside &= dot(cross(axis, offset), normal) >= 0;
    const auto t = std::clamp(dot(axis, offset) / dot(axis, axis), 0.0F, 1.0F);
    best = std::min(best, length(sub(offset, {axis.x * t, axis.y * t, axis.z * t})));
  }
  return inside ? std::abs(dot(normal, sub(p, triangle.front()))) / length(normal) : best;
}

struct Group {
  Vec3 low, high;
  std::vector<std::array<Vec3, 3>> faces;
};

// Coarse 3D bounding boxes keep the exhaustive oracle inexpensive under ASan.
std::vector<Group> group(const Snapshot& snapshot) {
  std::vector<Group> groups;
  for (const auto& mesh : snapshot.chunks) {
    for (const auto& face : mesh->triangles) {
      const auto [i, j, k] = face.indices;
      const std::array vertices{mesh->positions.at(i), mesh->positions.at(j),
                                mesh->positions.at(k)};
      if (groups.empty() || groups.back().faces.size() == 32) {
        groups.push_back({vertices[0], vertices[0], {}});
      }
      auto& batch = groups.back();
      for (const auto& point : vertices) {
        auto& a = batch.low;
        auto& b = batch.high;
        a = {std::min(a.x, point.x), std::min(a.y, point.y), std::min(a.z, point.z)};
        b = {std::max(b.x, point.x), std::max(b.y, point.y), std::max(b.z, point.z)};
      }
      batch.faces.push_back(vertices);
    }
  }
  return groups;
}

float contact_error(std::span<const Group> groups, Vec3 p) {
  float nearest = 1.0F;
  for (const auto& batch : groups) {
    const auto a = batch.low;
    const auto b = batch.high;
    if (p.x < a.x - nearest || p.x > b.x + nearest || p.y < a.y - nearest || p.y > b.y + nearest ||
        p.z < a.z - nearest || p.z > b.z + nearest) {
      continue;
    }
    for (const auto& face : batch.faces) {
      nearest = std::min(nearest, distance(p, face));
    }
  }
  return 1000.0F * std::abs(nearest - BallRun::radius_m);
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
  check(static_cast<bool>(run.start(collision, launch->position)), "Missing ball");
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
  const auto faces = group(scene);
  float peak = 0;
  unsigned contacts = 0;
  for (const auto& pose : poses) {
    if (pose.contact) {
      peak = std::max(peak, contact_error(faces, pose.body.position));
      ++contacts;
    }
  }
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
} // namespace

int main(int argc, char** argv) {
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
}
