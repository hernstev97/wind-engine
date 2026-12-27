#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <source_location>
#include <string_view>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/path_spline.hpp>
#include <wind/placement/prop_placer.hpp>
#include <wind/world/world.hpp>

namespace wind::placement::test {

inline void require(bool ok, std::string_view message,
                    std::source_location at = std::source_location::current()) {
  if (!ok) {
    std::cerr << at.file_name() << ':' << at.line() << " " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

template <typename Status>
void checked(const Status& status, std::source_location at = std::source_location::current()) {
  require(static_cast<bool>(status), status.message, at);
}

inline void near(double actual, double expected, double tolerance,
                 std::source_location at = std::source_location::current()) {
  if (!(std::abs(actual - expected) <= tolerance)) {
    std::cerr << std::setprecision(16) << "expected " << expected << ", measured " << actual
              << ", tolerance " << tolerance << '\n';
    require(false, "oracle mismatch", at);
  }
}

inline void oracle(std::string_view quantity, double actual, double expected,
                   double tolerance = 1e-10) {
  require(expected != 0, "relative error needs a reference");
  std::cout << std::setprecision(12) << quantity << " expected=" << expected
            << " measured=" << actual
            << " error_pct=" << 100 * std::abs((actual - expected) / expected) << '\n';
  near(actual, expected, tolerance * std::abs(expected));
}

// Two triangles with deliberately uninformative vertex normals. Contact uses the geometric face.
inline std::shared_ptr<world::TerrainChunkMesh> quad(float z, float slope = 0, float x0 = -16,
                                                     float x1 = 16) {
  auto mesh = std::make_shared<world::TerrainChunkMesh>();
  mesh->positions = {{x0, -16, z + slope * x0},
                     {x1, -16, z + slope * x1},
                     {x1, 16, z + slope * x1},
                     {x0, 16, z + slope * x0}};
  mesh->normals.resize(4, {0, 0, 1});
  mesh->triangles = {{{0, 1, 2}, 11}, {{0, 2, 3}, 12}};
  return mesh;
}

inline world::Snapshot ground(float z = 0, float slope = 0) {
  world::Snapshot scene;
  scene.chunks[0] = quad(z, slope);
  return scene;
}

inline nature::Vec3 top(const ColliderBox& box) {
  return {box.center_m.x, box.center_m.y, box.center_m.z + box.half_extents_m.z};
}

void path();
void props();
void bridge();
void rest();
void dump(bool changed);
#if __has_feature(address_sanitizer)
void allocations();
#endif

} // namespace wind::placement::test
