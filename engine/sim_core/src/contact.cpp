#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>
#include <wind/sim/ball.hpp>
#include <wind/world/world.hpp>

namespace wind::sim {
namespace {
using world::Snapshot;
using world::Vec3;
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

float closest(std::span<const Group> groups, Vec3 p, float nearest) {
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
  return nearest;
}

float contact_error(std::span<const Group> groups, Vec3 p) {
  // Start with a conservative local search. If there was no point inside
  // that bound, retry unbounded so a large offset is never underestimated.
  constexpr auto limit = BallRun::radius_m * 2;
  const auto local = closest(groups, p, limit);
  const auto nearest =
      local < limit ? local : closest(groups, p, std::numeric_limits<float>::max());
  return 1000.0F * std::abs(nearest - BallRun::radius_m);
}

} // namespace

Result<ContactReport> diagnose_contacts(const world::Snapshot& source,
                                        std::span<const BallPose> poses) noexcept try {
  for (const auto& mesh : source.chunks) {
    if (!mesh || mesh->triangles.empty()) {
      return {{}, {Error::invalid_mesh, "Missing reference surface"}};
    }
  }
  const auto faces = group(source);
  ContactReport report;
  for (const auto& pose : poses) {
    if (pose.contact) {
      const auto error = contact_error(faces, pose.body.position);
      if (error > report.peak_mm) {
        report.peak_mm = error;
        report.peak_tick = pose.body.tick;
      }
      ++report.count;
    }
  }
  return {report, {}};
} catch (const std::bad_alloc&) {
  return {{}, {Error::capacity, "No space for contact probe"}};
} catch (...) {
  return {{}, {Error::invalid_mesh, "Invalid reference triangle"}};
}
} // namespace wind::sim
