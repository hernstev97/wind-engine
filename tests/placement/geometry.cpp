#include "test.hpp"

#include <limits>
#include <vector>

namespace wind::placement::test {
namespace {

using world::Vec3;
constexpr std::array straight{PathPoint{-4000, 0}, PathPoint{4000, 0}};

double verify_strip(const world::Snapshot& scene, const PathStripMesh& strip, float origin = 64) {
  require(strip.normals.size() == strip.positions_m.size() && !strip.triangles.empty(),
          "empty strip or missing normals");
  const auto supported = [&](Vec3 p) {
    const auto hit = scene.surface_below({p.x, p.y, origin}, 128);
    require(hit.has_value(), "unsupported strip");
    near(p.z, hit->position.z, 1e-5);
    for (const auto& lake : scene.lakes) {
      require(p.z + 1e-5 >= lake.center.z ||
                  std::hypot(p.x - lake.center.x, p.y - lake.center.y) + 1e-5 >= lake.radius,
              "wet strip");
    }
  };
  std::vector<bool> used(strip.positions_m.size());
  double area = 0;
  for (const auto& tri : strip.triangles) {
    require(std::ranges::max(tri) < strip.positions_m.size(), "index out of range");
    const auto a = strip.positions_m[tri[0]];
    const auto b = strip.positions_m[tri[1]];
    const auto c = strip.positions_m[tri[2]];
    const double cross = (static_cast<double>(b.x) - a.x) * (c.y - a.y) -
                         (static_cast<double>(b.y) - a.y) * (c.x - a.x);
    require(cross > 0, "degenerate or reversed face");
    area += cross * 0.5;
    for (const auto index : tri) {
      used[index] = true;
      const auto n = strip.normals[index];
      require(n.z > 0, "inverted strip normal");
      near(std::hypot(n.x, n.y, n.z), 1, 1e-6);
      supported(strip.positions_m[index]);
    }
    supported({(a.x + b.x + c.x) / 3, (a.y + b.y + c.y) / 3, (a.z + b.z + c.z) / 3});
  }
  require(std::ranges::all_of(used, [](bool value) { return value; }), "orphan strip vertex");
  return area;
}

void curve_and_mask() {
  const auto scene = ground(1, 0.5F);
  PathSpline road;
  require(std::isinf(road.distance_to_path_mm(0, 0)) && !road.excludes_vegetation(0, 0),
          "empty mask");
  checked(road.build(scene, straight, 2000));
  const auto line = road.samples();
  require(line.size() == 65 && line.front().arc_mm == 0 && line.back().arc_mm == 8000,
          "arc length");
  for (std::size_t i = 0; i < line.size(); ++i) {
    const auto& s = line[i];
    near(s.position_m.x, -4 + 0.125 * static_cast<double>(i), 1e-6);
    near(s.position_m.z, 1 + 0.5 * s.position_m.x, 1e-6);
    near(s.tangent.z, 1 / std::sqrt(5.0), 1e-6);
    near(s.tangent.x, 2 / std::sqrt(5.0), 1e-6);
    require(s.width_mm == 2000 && s.tangent.y == 0, "width or tangent");
  }
  near(verify_strip(scene, road.strip()), 16, 1e-6);
  near(road.distance_to_path_mm(4500, 1200), 1300, 1e-9);
  near(road.distance_to_path_mm(219, -1010), 1010, 1e-9);
  require(road.excludes_vegetation(0, 1000) && !road.excludes_vegetation(0, 1001) &&
              road.excludes_vegetation(0, 1001, 1),
          "mask edge or margin");
  constexpr std::array curve{PathPoint{-6000, 0}, PathPoint{-2000, 3000}, PathPoint{2000, 0},
                             PathPoint{6000, -3000}};
  checked(road.build(scene, curve, 800, {80}));
  const auto samples = road.samples();
  require(samples.size() > 180 && samples.front().position_m.x == -6 &&
              samples.back().position_m.x == 6,
          "missing curve endpoints");
  // Equal chord lengths reduce the first cubic to x=-6+4t, y=3(t+t^2-t^3).
  double integral = 0;
  for (int j = 0; j < 10000; ++j) {
    const double t = (j + 0.5) / 10000;
    integral += std::hypot(4.0, 3 * (1 + 2 * t - 3 * t * t)) / 10000;
  }
  bool knot = false;
  for (std::size_t i = 1; i < samples.size(); ++i) {
    const auto& s = samples[i];
    const auto p = s.position_m;
    const auto q = samples[i - 1].position_m;
    const double step = s.arc_mm - samples[i - 1].arc_mm;
    require(step > 0 && step <= 80.0001, "wrong sample spacing");
    near(std::hypot(p.x - q.x, p.y - q.y) * 1000, step, 0.1);
    near(std::hypot(s.tangent.x, s.tangent.y, s.tangent.z), 1, 1e-6);
    if (p.x <= -2) {
      const double t = (p.x + 6.0) / 4;
      near(p.y, 3 * (t + t * t - t * t * t), 2e-6);
    }
    if (p.x == -2) {
      oracle("first cubic length mm", s.arc_mm, integral * 1000, 1e-7);
      knot = true;
    }
  }
  require(knot, "spline did not interpolate controls");
  for (int x = -8000; x <= 8000; x += 251) {
    for (int y = -4000; y <= 4000; y += 331) {
      double best = std::numeric_limits<double>::infinity();
      for (std::size_t i = 1; i < samples.size(); ++i) {
        const auto a = samples[i - 1].position_m;
        const auto b = samples[i].position_m;
        const double dx = (static_cast<double>(b.x) - a.x) * 1000;
        const double dy = (static_cast<double>(b.y) - a.y) * 1000;
        const double u = x - a.x * 1000.0;
        const double v = y - a.y * 1000.0;
        const double t = std::clamp((dx * u + dy * v) / (dx * dx + dy * dy), 0.0, 1.0);
        best = std::min(best, std::hypot(u - t * dx, v - t * dy));
      }
      near(road.distance_to_path_mm(x, y), best, 1e-8);
      require(road.excludes_vegetation(x, y, 150) == (best <= 550),
              "mask disagrees with exhaustive search");
    }
  }
  const auto saved = road.strip();
  const auto before = road.distance_to_path_mm(100, 200);
  constexpr std::array duplicate{PathPoint{0, 1}, PathPoint{0, 1}};
  constexpr std::array reverse{PathPoint{-3000, 0}, PathPoint{3000, 0}, PathPoint{-3000, 0}};
  require(!road.build(scene, duplicate, 1000) && !road.build(scene, straight, 0) &&
              !road.build(scene, reverse, 1000) && !road.build(scene, straight, 1000, {0}) &&
              !road.build(scene, straight, 1000, {100, -12}) && saved == road.strip() &&
              before == road.distance_to_path_mm(100, 200),
          "rejection changed the path");
}

void water() {
  auto scene = ground();
  scene.lakes = {{"pool", {-2, 0, 1}, 0.25F, 1},
                 {"rim", {0.25F, 0.7F, 1}, 0.2F, 1},
                 {"dry", {2, 0, -1}, 1, 1}};
  PathSpline path;
  // Neither endpoint nor the centre line sees the second pool. Both crossings must be cut.
  checked(path.build(scene, straight, 1200, {8000}));
  require(path.samples().size() == 2 && path.crossings().size() == 2, "sub-sample water missed");
  const auto first = path.crossings()[0];
  const auto second = path.crossings()[1];
  near(first.begin_mm, 1750, 0.02);
  near(first.end_mm, 2250, 0.02);
  const double half = std::sqrt(200.0 * 200 - 100.0 * 100);
  near(second.begin_mm, 4250 - half, 0.02);
  near(second.end_mm, 4250 + half, 0.02);
  const double area = verify_strip(scene, path.strip());
  near(area, (8 - 0.5 - 2 * half / 1000) * 1.2, 0.00006);
  for (const auto& face : path.strip().triangles) {
    const auto x = [&](std::uint32_t index) { return path.strip().positions_m[index].x; };
    const auto [low, high] = std::ranges::minmax(face, {}, x);
    for (const auto& crossing : path.crossings()) {
      require(x(high) <= crossing.begin_m.x + 1e-6 || x(low) >= crossing.end_m.x - 1e-6,
              "a triangle connects opposite banks");
    }
  }
  scene.lakes.push_back({"overlap", {-1.8F, 0, 1}, 0.25F, 1});
  checked(path.build(scene, straight, 1200));
  require(path.crossings().size() == 2, "adjacent intervals did not coalesce");
  near(path.crossings().front().end_mm, 2450, 0.02);
  scene.lakes.push_back({"all", {0, 0, 1}, 10, 1});
  checked(path.build(scene, straight, 1200));
  require(path.crossings().size() == 1 && path.strip().triangles.empty() &&
              path.crossings()[0].begin_mm == 0 && path.crossings()[0].end_mm == 8000,
          "fully submerged route paved");
}

void rounded_shore() {
  // Oblique cuts once rounded a float edge 58 nm back inside this lake.
  auto scene = ground();
  scene.lakes.push_back({"pond", {3.4483247F, 3.5848598F, 1}, 0.9516709F, 1});
  const auto& lake = scene.lakes.front();
  constexpr std::array diagonal{PathPoint{-6610, -5344}, PathPoint{6610, 5344}};
  PathSpline road;
  checked(road.build(scene, diagonal, 2126, {165}));
  require(road.crossings().size() == 1, "oblique crossing missed");
  const auto& mesh = road.strip();
  verify_strip(scene, mesh);
  for (const auto& face : mesh.triangles) {
    for (std::size_t i = 0; i < 3; ++i) {
      const auto a = mesh.positions_m[face[i]];
      const auto b = mesh.positions_m[face[(i + 1) % 3]];
      const double x = static_cast<double>(a.x) - lake.center.x;
      const double y = static_cast<double>(a.y) - lake.center.y;
      const double u = static_cast<double>(b.x) - a.x;
      const double v = static_cast<double>(b.y) - a.y;
      const double t = std::clamp(-(x * u + y * v) / (u * u + v * v), 0.0, 1.0);
      require(std::hypot(x + t * u, y + t * v) >= lake.radius, "rounded edge under water");
    }
  }
}

void layers() {
  auto scene = ground(-2);
  scene.chunks[1] = quad(2, 0.5F);
  scene.lakes.push_back({"low", {0, 0, -1}, 1, 1});
  PathSpline road;
  checked(road.build(scene, straight, 1000, {500}));
  near(verify_strip(scene, road.strip()), 8, 1e-5);
  require(road.crossings().empty(), "upper layer flooded");
  checked(road.build(scene, straight, 1000, {500, -0.5F, 3}));
  near(verify_strip(scene, road.strip(), -0.5F), 6, 1e-5);
  require(road.crossings().size() == 1, "lower layer not selected");
  scene.lakes.clear();
  scene.chunks[1] = quad(2, 0, -0.5F, 2.1F);
  checked(road.build(scene, straight, 1000, {8000}));
  double lower = 0;
  double upper = 0;
  for (const auto& face : road.strip().triangles) {
    const auto a = road.strip().positions_m[face[0]];
    const auto b = road.strip().positions_m[face[1]];
    const auto c = road.strip().positions_m[face[2]];
    require(a.z == b.z && b.z == c.z && std::abs(a.z) == 2, "fictitious ramp at overhang");
    const double area = ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) * 0.5;
    (a.z > 0 ? upper : lower) += area;
  }
  near(upper, 2.6, 1e-6);
  near(lower, 5.4, 1e-6);
  scene.chunks = {quad(0, -0.25F), quad(0, 0.5F)};
  checked(road.build(scene, straight, 1000, {8000}));
  near(verify_strip(scene, road.strip()), 8, 1e-6);
  scene.chunks = {quad(0, -0.25F, -16, 0), quad(0, 0.5F, 0, 16)};
  checked(road.build(scene, straight, 1000, {8000}));
  near(verify_strip(scene, road.strip()), 8, 1e-6);
  scene.chunks[1] = quad(0, 0.5F, 0.01F, 16);
  require(!road.build(scene, straight, 1000, {8000}), "bridged an unsupported gap in the terrain");
}

void junction() {
  const auto scene = ground();
  constexpr std::array loop{PathPoint{-6000, -6000}, PathPoint{6000, 6000}, PathPoint{-6000, 6000},
                            PathPoint{6000, -6000}};
  PathSpline road;
  checked(road.build(scene, loop, 500));
  const auto s = road.samples();
  const auto& mesh = road.strip();
  verify_strip(scene, mesh);
  // The first and last limbs are mirrors. Find their junction on the symmetry axis.
  const auto after =
      std::ranges::find_if(s, [](const auto& sample) { return sample.position_m.x >= 0; });
  require(after != s.end() && after != s.begin(), "no intersection with symmetry axis");
  const auto a = (after - 1)->position_m;
  const auto b = after->position_m;
  const double y0 = a.y - a.x * (b.y - a.y) / (b.x - a.x);
  for (const double x : {-0.057, 0.017, 0.091}) {
    const double y = y0 + 0.013;
    const auto inside = [&](Vec3 p, Vec3 q) {
      return (static_cast<double>(q.x) - p.x) * (y - p.y) >
             (static_cast<double>(q.y) - p.y) * (x - p.x);
    };
    const auto layers = std::ranges::count_if(mesh.triangles, [&](const auto& tri) {
      const auto& p = mesh.positions_m;
      return inside(p[tri[0]], p[tri[1]]) && inside(p[tri[1]], p[tri[2]]) &&
             inside(p[tri[2]], p[tri[0]]);
    });
    require(layers == 1, "hole or double pavement at a loop crossing");
  }
}

void transactions() {
  world::World world;
  checked(world.load(R"({"schema":1,"commands":[]})"));
  checked(world.apply(
      R"({"schema":1,"op":"path","id":"p","points_mm":[[-5000,0],[5000,0]],"width_mm":1500})"));
  const auto dry = world.snapshot();
  PathSpline road;
  checked(road.build(*dry, dry->paths.at(0), {500}));
  const auto initial = road.strip();
  require(road.crossings().empty(), "water without a lake");
  checked(world.apply(
      R"({"schema":1,"op":"lake","id":"l","center_mm":[0,0],"level_mm":-400,"depth_mm":1400,"radius_mm":3000,"falloff":"linear"})"));
  const auto wet = world.snapshot();
  checked(road.build(*wet, wet->paths.at(0), {500}));
  require(road.crossings().size() == 1 && road.strip() != initial &&
              wet->world_hash != dry->world_hash,
          "lake edit did not cut the path");
  const auto span = road.crossings().front();
  const auto cut = road.strip();
  const double area = verify_strip(*wet, cut);
  near(span.begin_mm, 5000 - 3000 * (1 - 400.0 / 1800), 0.05);
  near(span.end_mm, 5000 + 3000 * (1 - 400.0 / 1800), 0.05);
  near(area, (10000 - (span.end_mm - span.begin_mm)) * 0.0015, 1e-5);
  BridgeAssembly deck;
  checked(deck.reset(span.begin_m, span.end_m));
  near(deck.colliders().front().box.half_extents_m.x * 2, (span.end_mm - span.begin_mm) / 1000,
       1e-6);
  checked(world.apply(R"({"schema":1,"op":"undo","id":"u"})"));
  const auto undone = world.snapshot();
  checked(road.build(*undone, undone->paths.at(0), {500}));
  require(undone->world_hash == dry->world_hash && road.strip() == initial &&
              road.crossings().empty(),
          "undo did not restore dry path");
  checked(world.apply(R"({"schema":1,"op":"redo","id":"r"})"));
  const auto redone = world.snapshot();
  checked(road.build(*redone, redone->paths.at(0), {500}));
  require(redone->world_hash == wet->world_hash && road.strip() == cut &&
              road.crossings().size() == 1 && road.crossings().front() == span,
          "redo diverged");
  std::cout << "flat_area_m2=15 dry_after_lake_m2=" << area << " crossing_mm=" << span.begin_mm
            << ".." << span.end_mm << " undo/redo exact\n";
}

} // namespace

void path() {
  curve_and_mask();
  water();
  rounded_shore();
  layers();
  junction();
  transactions();
}

void props() {
  auto irregular = std::make_shared<world::TerrainChunkMesh>();
  irregular->id = 32;
  irregular->positions = {{-3, 0, 0.5F}, {3, -1, 1}, {1, 5, 2}};
  irregular->normals.resize(3, {0, 0, 1});
  irregular->triangles.push_back({{0, 1, 2}, 73});
  world::Snapshot triangle;
  triangle.chunks[0] = irregular;
  // Barycentric weights 1/4, 1/4, 1/2 give the independent pivot (0.5, 2.25, 1.375).
  const auto pivot = PropPlacer::place(triangle, {0.5F, 2.25F, 2});
  require(pivot && pivot.anchor.chunk_id == 32 && pivot.anchor.material_id == 73 &&
              pivot.anchor.position == Vec3{0.5F, 2.25F, 1.375F} &&
              PropPlacer::place(triangle, {2.9F, 4, 2}).code == PlacementCode::OUT_OF_BOUNDS,
          "irregular triangle or material boundary");
  auto scene = ground(1, 0.25F);
  double max_error_mm = 0;
  std::size_t anchors = 0;
  for (int i = -40; i <= 40; ++i) {
    for (int j = -20; j <= 20; ++j) {
      const auto x = static_cast<float>(i) * 0.317F;
      const auto y = static_cast<float>(j) * 0.513F;
      const auto result = PropPlacer::place(scene, {x, y, 10});
      require(result && result.anchor.position.x == x && result.anchor.position.y == y,
              "anchor moved laterally");
      const double error_mm = std::abs(result.anchor.position.z - (1 + 0.25 * x)) * 1000;
      require(error_mm <= 1, "floating pivot");
      max_error_mm = std::max(max_error_mm, error_mm);
      ++anchors;
    }
  }
  std::cout << "anchors=" << anchors << " floating=0 max_vertical_error_mm=" << max_error_mm
            << '\n';
  scene.chunks[1] = quad(6);
  scene.lakes.push_back({"water", {0, 0, 2}, 1, 1});
  const auto high = PropPlacer::place(scene, {0, 0, 8});
  require(high && high.anchor.position.z == 6, "did not choose nearest surface");
  const auto low = PropPlacer::place(scene, {0, 0, 4}, {.dry_only = false});
  require(low && low.anchor.position.z == 1 && low.anchor.normal.z < 1, "wrong lower anchor");
  using enum PlacementCode;
  const auto code = [&](Vec3 origin, PlacementRules rules = {}) {
    return PropPlacer::place(scene, origin, rules).code;
  };
  require(code({0, 0, 4}) == UNDERWATER && code({0, 1.1F, 4}) == OK, "lake footprint ignored");
  require(code({2, 0, 4}, {14}) == TOO_STEEP && code({2, 0, 4}, {15}) == OK, "slope threshold");
  require(code({20, 0, 4}) == OUT_OF_BOUNDS && code({2, 0, -3}) == OUT_OF_BOUNDS &&
              code({2, 0, 4}, {.max_drop_m = 2}) == OUT_OF_BOUNDS,
          "invalid ray hit");
  const std::array batch{high.anchor};
  require(PropPlacer::place(scene, {0.999F, 0, 8}, {45, 1000}, batch).code == OVERLAP &&
              PropPlacer::place(scene, {1, 0, 8}, {45, 1000}, batch).code == OK &&
              PropPlacer::place(scene, {0, 0, 4}, {45, 1000, false}, batch).code == OK,
          "batch spacing or stacked layers");
  scene.placements.push_back({"rock", "rock", {2, 0, 6}, {}});
  require(code({2, 0, 8}, {45, 1}) == OVERLAP && code({2, 0, 8}, {45, -1}) == INVALID_INPUT &&
              code({2, 0, 8}, {91}) == INVALID_INPUT &&
              code({0, std::numeric_limits<float>::quiet_NaN(), 4}) == INVALID_INPUT,
          "invalid placement accepted");
  auto ceiling = quad(3);
  for (auto& tri : ceiling->triangles) {
    std::swap(tri.indices[1], tri.indices[2]);
  }
  scene.chunks[1] = ceiling;
  require(code({1, 0, 5}, {90}) == TOO_STEEP, "upside-down anchor");
}

} // namespace wind::placement::test
