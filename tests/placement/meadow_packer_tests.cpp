#include "meadow_scene.hpp"

#include <functional>
#include <limits>
#include <numbers>

namespace wind::placement::test {
namespace {

using world::Vec3;
constexpr float nan = std::numeric_limits<float>::quiet_NaN();

bool same_bytes(std::span<const PackedGrassInstance> a, std::span<const PackedGrassInstance> b) {
  return std::ranges::equal(std::as_bytes(a), std::as_bytes(b));
}

// Restrict the real world raycaster to four-metre tiles for exhaustive sanitizer runs.
// Keep face ordering and all triangles touching the tile, including shared edges.
struct ReferenceTerrain {
  std::array<world::TerrainChunkMesh, 256> tiles;

  static std::size_t tile(float coordinate) {
    return std::min<std::size_t>(15, static_cast<std::size_t>((coordinate + 32.0) / 4));
  }

  explicit ReferenceTerrain(const world::Snapshot& scene) {
    for (const auto& chunk : scene.chunks) {
      for (const auto& triangle : chunk->triangles) {
        const auto [i, j, k] = triangle.indices;
        const auto a = chunk->positions[i], b = chunk->positions[j], c = chunk->positions[k];
        const auto [x0, x1] = std::minmax({a.x, b.x, c.x});
        const auto [y0, y1] = std::minmax({a.y, b.y, c.y});
        require(x1 <= -9 || std::max({a.z, b.z, c.z}) <= 0, "unexpected occluder east of hill");
        for (auto y = tile(y0); y <= tile(y1); ++y) {
          for (auto x = tile(x0); x <= tile(x1); ++x) {
            auto& mesh = tiles[16 * y + x];
            const auto first = static_cast<std::uint32_t>(mesh.positions.size());
            mesh.positions.insert(mesh.positions.end(), {a, b, c});
            mesh.triangles.push_back({{first, first + 1, first + 2}, triangle.material_id});
          }
        }
      }
    }
  }

  [[nodiscard]] world::Hit below(Vec3 p) const {
    const auto& mesh = tiles[16 * tile(p.y) + tile(p.x)];
    const auto hit = mesh.raycast({p.x, p.y, 64}, {0, 0, -1}, 128);
    if (hit) {
      return *hit;
    }
    require(false, "unsupported grass");
    return {};
  }
};

void coverage(MeadowScene& scene) {
  const auto blades = scene.packer.instances();
  const ReferenceTerrain terrain(*scene.terrain);
  const auto& lake = scene.terrain->lakes.front();
  const auto& path = scene.paths.front();
  constexpr GrassScatter rules;
  auto clear = *scene.terrain;
  clear.paths.clear();
  clear.lakes.clear();
  MeadowInstancePacker unmasked;
  checked(unmasked.build(clear, {}, {.min_normal_z = 0}));
  require(unmasked.instances().size() ==
              static_cast<std::size_t>(rules.strata_per_axis) * rules.strata_per_axis,
          "gap in scatter on continuous terrain");
  std::size_t accepted = 0, wet = 0, road = 0, cliff = 0, shore = 0, margin = 0, hill = 0;
  std::vector<std::uint32_t> relaxed_ids;
  double max_error_m = 0;
  for (const auto& candidate : unmasked.instances()) {
    const auto p = candidate.anchor_m;
    const auto hit = terrain.below(p);
    const auto x = static_cast<int>(std::lround(1000.0 * p.x));
    const auto y = static_cast<int>(std::lround(1000.0 * p.y));
    const double level = static_cast<double>(p.z) - lake.center.z;
    const bool water = std::hypot(static_cast<double>(p.x) - lake.center.x,
                                  static_cast<double>(p.y) - lake.center.y) <= lake.radius &&
                       level <= rules.shore_clearance_m;
    const auto distance = path.distance_to_path_mm(x, y);
    const auto half_width = 0.5 * path.samples().front().width_mm;
    const bool path_mask = distance <= half_width + rules.path_margin_mm;
    const bool slope = hit.normal.z < rules.min_normal_z;
    if ((!water || level > 0) && distance > half_width) {
      relaxed_ids.push_back(candidate.instance_id);
    }
    wet += static_cast<std::size_t>(water);
    shore += static_cast<std::size_t>(water && level > 0);
    road += static_cast<std::size_t>(path_mask);
    margin += static_cast<std::size_t>(path_mask && distance > half_width);
    cliff += static_cast<std::size_t>(slope);
    if (water || path_mask || slope) {
      continue;
    }
    require(accepted < blades.size() &&
                same_bytes(blades.subspan(accepted, 1), std::span(&candidate, 1)),
            "wrong exclusion, renumbered ID or changed variation");
    const auto& blade = blades[accepted++];
    require(!path.excludes_vegetation(x, y, rules.path_margin_mm), "path grass");
    require(blade.reserved == 0 && blade.yaw_rad >= 0 && blade.yaw_rad < 2 * std::numbers::pi &&
                blade.height_m == rules.height_m && blade.instance_id != 0,
            "invalid packed attributes");
    require(blade.normal == hit.normal, "wrong terrain face at anchor");
    max_error_m = std::max(max_error_m, std::abs(static_cast<double>(hit.position.z) - p.z));
    hill += static_cast<std::size_t>(p.z > 1);
    if (accepted % 2048 == 0 || (x == 15000 && y == -15257)) {
      const auto full = scene.terrain->surface_below({p.x, p.y, 64}, 128);
      require(full && full->position == hit.position && full->normal == hit.normal,
              "reference tile disagrees with full world");
    }
  }
  require(accepted == blades.size() && max_error_m <= 0.001 && wet > 0 && road > 0 && shore > 0 &&
              margin > 0 && cliff > 0 && hill > 0,
          "inactive mask or invalid anchor");
  std::cout << "instances=" << accepted << " max_error_mm=" << 1000 * max_error_m
            << " water=0 path=0 steep=0 rejected_water=" << wet << " shore_band=" << shore
            << " rejected_path=" << road << " margin_band=" << margin << " rejected_steep=" << cliff
            << " hill=" << hill << '\n';
  MeadowInstancePacker automatic;
  checked(automatic.build(*scene.terrain));
  require(same_bytes(automatic.instances(), blades), "cached and generated route masks disagree");
  checked(automatic.build(*scene.terrain, scene.paths,
                          {.min_normal_z = 0, .shore_clearance_m = 0, .path_margin_mm = 0}));
  require(
      std::ranges::equal(automatic.instances(), relaxed_ids, {}, &PackedGrassInstance::instance_id),
      "configurable slope or clearance ignored");
  auto edited = *scene.terrain;
  edited.paths.front().points[1][0] += 0.1F;
  require(!scene.packer.build(edited, scene.paths), "stale path controls accepted");
  edited.paths = scene.terrain->paths;
  edited.paths.front().width += 0.1F;
  require(!scene.packer.build(edited, scene.paths) &&
              !scene.packer.build(clear, {}, {.min_normal_z = nan}) &&
              !scene.packer.build(clear, {}, {.strata_per_axis = 1025}) &&
              !scene.packer.build(clear, {}, {.shore_clearance_m = -0.01F}) &&
              scene.packer.instances().data() == blades.data(),
          "bad rebuild replaced the scene");
}

// Additional Release gate without any spatial index or test-side triangle filtering.
void all_rays() {
  const MeadowScene scene;
  double max_error_m = 0;
  for (const auto& blade : scene.packer.instances()) {
    const auto p = blade.anchor_m;
    const auto hit = scene.terrain->surface_below({p.x, p.y, 64}, 128);
    if (!hit || hit->normal != blade.normal) {
      require(false, "full snapshot face disagrees with accelerated scatter");
      return;
    }
    max_error_m = std::max(max_error_m, std::abs(static_cast<double>(hit->position.z) - p.z));
  }
  require(max_error_m <= 0.001, "full snapshot anchor error over one millimetre");
  std::cout << "full_snapshot_rays=" << scene.packer.instances().size()
            << " max_error_mm=" << 1000 * max_error_m << '\n';
}

void stacked_surfaces() {
  auto terrain = ground(-3);
  terrain.chunks[1] = quad(1, 0.125F, -13.1F, 5.7F);
  auto ceiling = quad(4, 0, 2.5F, 6);
  for (auto& face : ceiling->triangles) {
    std::swap(face.indices[0], face.indices[1]);
  }
  terrain.chunks[2] = ceiling;
  MeadowInstancePacker packer;
  checked(packer.build(terrain, {}, {.strata_per_axis = 64}));
  std::size_t roof = 0, ground_hits = 0;
  for (const auto& blade : packer.instances()) {
    const auto p = blade.anchor_m;
    const auto hit = terrain.surface_below({p.x, p.y, 64}, 128);
    require(hit && hit->normal.z > 0 && std::abs(p.z - hit->position.z) < 1e-6,
            "planted beneath a ceiling or over a gap");
    if (p.z > -3) {
      ++roof;
    } else {
      ++ground_hits;
    }
  }
  require(roof && ground_hits, "stacked surfaces inactive");
  const auto old = packer.instances();
  auto broken = quad(0);
  broken->triangles.front().indices[0] = 77;
  terrain.chunks[3] = broken;
  require(!packer.build(terrain) && packer.instances().data() == old.data(),
          "bad face replaced valid geometry");
}

void culling(MeadowScene& scene) {
  const auto blades = scene.packer.instances();
  const auto near_view = scene.visible();
  std::vector<std::uint32_t> projected, sparse;
  std::size_t unobstructed = 0;
  const auto vertical = std::tan(std::numbers::pi / 6);
  for (const auto& blade : blades) {
    const auto p = blade.anchor_m;
    const double depth = 32.0 - p.y, dz = p.z - 1.65;
    // Independent pinhole projection and Euclidean distance, no frustum plane reuse.
    if (depth < 0.1 || depth > 60 || std::abs(p.x / depth) > vertical * 16 / 9 ||
        std::abs(dz / depth) > vertical || std::hypot(p.x, depth, dz) > 48) {
      continue;
    }
    projected.push_back(blade.instance_id);
    if (blade.variation_seed % 4 == 0) {
      sparse.push_back(blade.instance_id);
    }
    // Both endpoints east of the hill, entire open sight line above z=0. The terrain
    // oracle checks the height bound on every triangle in this half-space.
    if (p.x > -9 && p.z == 0) {
      ++unobstructed;
    }
  }
  require(std::ranges::equal(projected, near_view) && unobstructed >= 25000 &&
              std::ranges::adjacent_find(near_view, std::greater_equal<>()) == near_view.end(),
          "projection, occlusion bound or ID ordering mismatch");
  auto& packer = scene.packer;
  const auto run = [&](GrassFrustum view, std::span<std::uint32_t> output) {
    return GrassFrustumCuller::cull(packer, view, output);
  };
  auto view = camera();
  auto exact = std::span(scene.ids).first(projected.size());
  std::ranges::fill(exact, 0);
  const auto fitted = run(view, exact);
  require(fitted && fitted.visible_count == exact.size() && std::ranges::equal(exact, projected),
          "exact capacity rejected or miscounted");
  std::array<std::uint32_t, 4> guard{11, 12, 13, 14};
  const auto saved = guard;
  const auto overflow = run(view, std::span(guard).subspan(1, 2));
  require(overflow.status.code == nature::Error::capacity &&
              overflow.visible_count == projected.size() && guard == saved,
          "short span overwritten or incorrect required capacity");
  view.lod = 2;
  const auto lod = run(view, scene.ids);
  require(lod && lod.visible_count == sparse.size() && !sparse.empty() &&
              std::ranges::equal(std::span(scene.ids).first(lod.visible_count), sparse),
          "LOD membership changed");
  const auto away = run(camera(1), {});
  view = camera();
  view.max_distance_m = 0.25F;
  const auto distant = run(view, {});
  require(away && away.visible_count == 0 && distant && distant.visible_count == 0,
          "away or short-range camera sees grass");

  // Exactly one root lies on the range boundary and all six closed planes.
  const auto p = blades.front().anchor_m;
  view = {{GrassPlane{{1, 0, 0}, -p.x},
           {{-1, 0, 0}, p.x},
           {{0, 1, 0}, -p.y},
           {{0, -1, 0}, p.y},
           {{0, 0, 1}, -p.z},
           {{0, 0, -1}, p.z}},
          p,
          0};
  const auto boundary = run(view, guard);
  require(boundary && boundary.visible_count == 1 && guard[0] == blades.front().instance_id,
          "closed boundary missed");
  // Enclose the entire scene, including the final partial batch.
  for (auto& plane : view.planes) {
    plane.offset_m = 32;
  }
  view.max_distance_m = 128;
  const auto all = run(view, scene.ids);
  require(all && all.visible_count == blades.size() &&
              std::ranges::equal(blades, scene.ids, {}, &PackedGrassInstance::instance_id),
          "full buffer compaction dropped an ID");
  view.lod = 32;
  require(!run(view, guard), "invalid LOD accepted");
  view = camera();
  view.max_distance_m = -1;
  require(!run(view, guard), "negative range accepted");
  view = camera();
  view.planes[1].normal = {};
  require(!run(view, guard), "degenerate plane accepted");
  view = camera();
  view.planes.back().offset_m = nan;
  require(!run(view, guard), "nonfinite plane accepted");
  view = camera();
  view.camera_m.x = nan;
  require(!run(view, guard), "nonfinite camera accepted");
  std::cout << "visible=" << projected.size() << " clear_sight_lower_bound=" << unobstructed
            << " lod2=" << sparse.size() << " away=0 range=0 short_buffer_writes=0\n";
}

void mapping(MeadowInstancePacker& packer, nature::MeadowConfig grid) {
  // A bilinear function in metres is exactly reproduced, even for an off-centre tile.
  const auto channels = [](double x, double y) {
    return std::array{0.12 + x / 500 + x * y / 50000, -0.07 + y / 2000, 0.1 + (x - y) / 1000,
                      x / 50, 0.1 - y / 50};
  };
  std::array<std::vector<float>, 5> data;
  for (std::size_t row = 0; row < grid.rows; ++row) {
    for (std::size_t column = 0; column < grid.columns; ++column) {
      const auto values =
          channels(grid.origin_m.x + (static_cast<double>(column) + 0.5) * grid.cell_m,
                   grid.origin_m.y + (static_cast<double>(row) + 0.5) * grid.cell_m);
      for (std::size_t i = 0; i < values.size(); ++i) {
        data[i].push_back(static_cast<float>(values[i]));
      }
    }
  }
  nature::MeadowView field{grid, 1, data[0], data[1], {}, {}, data[2], data[3], data[4]};
  checked(packer.update_from_meadow(field));
  const auto blades = packer.instances();
  const double end_x = grid.origin_m.x + static_cast<double>(grid.columns) * grid.cell_m;
  const double end_y = grid.origin_m.y + static_cast<double>(grid.rows) * grid.cell_m;
  std::size_t sampled = 0, edges = 0;
  for (const auto& blade : blades) {
    const auto p = blade.anchor_m;
    const bool inside =
        p.x >= grid.origin_m.x && p.x < end_x && p.y >= grid.origin_m.y && p.y < end_y;
    const auto half = grid.cell_m * 0.5;
    const double x = std::clamp(static_cast<double>(p.x), grid.origin_m.x + half, end_x - half);
    const double y = std::clamp(static_cast<double>(p.y), grid.origin_m.y + half, end_y - half);
    const auto expected = inside ? channels(x, y) : std::array<double, 5>{};
    const std::array actual{blade.bend_x_m, blade.bend_y_m, blade.trample_depth_m, blade.lay_x,
                            blade.lay_y};
    for (std::size_t i = 0; i < actual.size(); ++i) {
      near(actual[i], expected[i], inside ? 2e-7 : 0);
    }
    near(blade.height_m, inside ? grid.height_m : GrassScatter{}.height_m, 1e-7);
    sampled += static_cast<std::size_t>(inside);
    edges += static_cast<std::size_t>(inside && (x != p.x || y != p.y));
  }
  require(sampled && edges, "missing tile or clamped edge");
  if (grid.columns == 512) {
    require(sampled < blades.size() / 2, "stretched a 40.96 m field");
  }
  const std::vector<PackedGrassInstance> prior(blades.begin(), blades.end());
  field.lay_y = field.lay_y.first(field.lay_y.size() - 1);
  require(!packer.update_from_meadow(field), "truncated channel accepted");
  field.lay_y = data[4];
  field.grid.rows = std::numeric_limits<std::size_t>::max();
  require(!packer.update_from_meadow(field), "overflowing dimensions accepted");
  field.grid = grid;
  const auto reject = [&](std::size_t channel, float bad) {
    const auto saved = data[channel].back();
    data[channel].back() = bad;
    require(!packer.update_from_meadow(field) && same_bytes(prior, packer.instances()),
            "invalid channel accepted or previous frame modified");
    data[channel].back() = saved;
  };
  for (std::size_t i = 0; i < data.size(); ++i) {
    reject(i, nan);
  }
  reject(1, std::numeric_limits<float>::infinity());
  reject(2, -0.01F);
  reject(2, static_cast<float>(grid.height_m) + 0.01F);
  reject(3, -1.01F);
  reject(4, 1.01F);
  std::cout << "grid=" << grid.columns << 'x' << grid.rows << " sampled=" << sampled
            << " clamped=" << edges << " outside=" << blades.size() - sampled << '\n';
}

void tile_boundaries(MeadowInstancePacker& packer) {
  const auto& root = packer.instances().front();
  const auto p = root.anchor_m;
  const std::array<float, 1> signal{0.125F}, tiny{std::numeric_limits<float>::denorm_min()};
  nature::MeadowView tile{{1, 1, {p.x, p.y}, 1}, 0, signal, tiny, {}, {}, tiny, signal, tiny};
  checked(packer.update_from_meadow(tile));
  require(root.bend_x_m == signal[0] && root.bend_y_m == 0 && root.trample_depth_m == 0 &&
              root.lay_y == 0,
          "lower tile edge or subnormal handling");
  tile.grid.origin_m.x -= 1;
  checked(packer.update_from_meadow(tile));
  require(root.bend_x_m == 0 && root.lay_x == 0, "upper tile edge duplicated or stale");
}

void wind(MeadowScene& scene) {
  const auto ids = scene.visible();
  auto& packer = scene.packer;
  ActiveMeadow active;
  nature::WindField calm;
  nature::Meadow still;
  checked(still.reset(ActiveMeadow::grid));
  for (int i = 0; i < 80; ++i) {
    calm.step();
    checked(still.step(calm));
    active.advance();
    checked(packer.update_from_meadow(active.read_tracks()));
  }
  std::size_t untouched = 0, bent = 0, marked = 0, next = 0;
  for (const auto& blade : packer.instances()) {
    if (next == ids.size() || blade.instance_id != ids[next]) {
      continue;
    }
    ++next;
    if (blade.trample_depth_m > 0) {
      ++marked;
    } else {
      ++untouched;
      if (std::hypot(blade.bend_x_m, blade.bend_y_m) >= 0.01F) {
        ++bent;
      }
    }
  }
  require(next == ids.size() && marked > 0 && untouched >= 25000 && bent * 10 >= untouched * 9,
          "inactive wind on visible untouched blades");
  checked(packer.update_from_meadow(still.read()));
  for (const auto& blade : packer.instances()) {
    require(blade.bend_x_m == 0 && blade.bend_y_m == 0, "wind in calm control");
  }
  std::cout << "visible_untouched=" << untouched << " bent_1cm=" << bent
            << " wind_pct=" << 100.0 * static_cast<double>(bent) / static_cast<double>(untouched)
            << " visible_marked=" << marked << " calm_bent=0\n";

  // Reference height equals blade height, so the log-profile multiplier is exactly one.
  checked(calm.reset({{2, 0}, ActiveMeadow::grid.height_m, 0.01}));
  for (int i = 0; i < 100; ++i) {
    calm.step();
    checked(still.step(calm));
  }
  checked(packer.update_from_meadow(still.read()));
  constexpr double equilibrium = 0.5 * 1.225 * 0.00135 * 2 * 2 / 0.05;
  oracle("tip drag / stiffness m", packer.instances().front().bend_x_m, equilibrium, 1e-6);
  checked(calm.reset({}));
  for (int i = 0; i < 360; ++i) {
    calm.step();
    checked(still.step(calm));
  }
  checked(packer.update_from_meadow(still.read()));
  for (const auto& blade : packer.instances()) {
    require(blade.bend_x_m == 0 && blade.bend_y_m == 0, "nonzero calm residual");
  }
}

void repeated_pass(MeadowInstancePacker& packer) {
  constexpr nature::MeadowConfig grid{256, 32, {-6.4, 17.225}, 0.05};
  constexpr double radius = 0.22, mass = 85;
  constexpr double peak_pa = 2 * mass * 9.80665 / (std::numbers::pi * radius * radius);
  constexpr double depth_m = grid.height_m * peak_pa / (grid.half_depth_pa + peak_pa);
  constexpr std::size_t centre = grid.columns * 15 + 128; // (0.025, 18) m
  nature::Meadow field;
  nature::WindField air;
  GrassTrackHistory tracks;
  checked(field.reset(grid));
  checked(tracks.reset(grid));
  const auto step = [&](std::span<const nature::Track> contacts) {
    air.step();
    checked(field.step(air, contacts));
    const auto result = tracks.step(field.read());
    checked(result.status);
    return result.value;
  };
  std::vector<float> first(packer.instances().size());
  std::array<double, 2> sums{};
  std::size_t pressed = 0, controls = 0;
  for (std::size_t pass = 0; pass < 2; ++pass) {
    if (pass == 1) {
      for (int i = 0; i < 120; ++i) {
        const auto free = step({});
        require(free.depth_m[centre] > 0.09F, "imprint failed to persist");
      }
    }
    for (int i = 0; i < 100; ++i) {
      const double x = -5 + i / 10.0;
      const std::array ball{nature::Track{{x, 18}, {x + 0.1, 18}, radius, mass}};
      const auto view = step(ball);
      if (i == 50) {
        near(field.read().depth_m[centre], depth_m, 1e-7); // identical raw peak on both traversals
        const double residual = pass == 0 ? 0 : depth_m * std::exp2(-220.0 / (60 * 60));
        oracle("composed peak m", view.depth_m[centre],
               residual + (1 - residual / grid.height_m) * depth_m, 1e-5);
      }
      if (i == 99) {
        checked(packer.update_from_meadow(view));
      }
    }
    require(!tracks.step(field.read()), "duplicate tick compounded the track");
    for (std::size_t i = 0; i < first.size(); ++i) {
      const auto& blade = packer.instances()[i];
      const auto p = blade.anchor_m;
      if (std::abs(p.x) < 4.8 && std::abs(p.y - 18) < 0.1) {
        require(blade.trample_depth_m > 0.05 && blade.trample_depth_m < blade.height_m &&
                    std::abs(blade.lay_x - 1) < 1e-6 && blade.lay_y == 0,
                "hole, excessive depth or incorrect lay");
        if (pass == 0) {
          first[i] = blade.trample_depth_m;
          ++pressed;
        } else {
          require(blade.trample_depth_m > first[i] + 0.01F, "second pass did not deepen track");
        }
        sums[pass] += blade.trample_depth_m;
      } else if (std::abs(p.y - 18) > 0.3 || std::abs(p.x) > 5.3) {
        require(blade.trample_depth_m == 0 && blade.lay_x == 0 && blade.lay_y == 0,
                "track leaked outside footprint");
        if (pass == 1 && std::abs(p.x) < 5 && std::abs(p.y - 18) < 0.7) {
          ++controls;
        }
      }
    }
  }
  require(pressed > 20 && controls > 100, "insufficient track samples");
  std::cout << "pressed=" << pressed << " depth_pass1_m=" << sums[0] / static_cast<double>(pressed)
            << " depth_pass2_m=" << sums[1] / static_cast<double>(pressed)
            << " untouched_controls=" << controls << " control_depth_m=0\n";

  // Repeated samples of one stationary contact must stay at the single-pass depth.
  const std::array sole{nature::Track{{0.025, 18}, {0.025, 18}, radius, mass}};
  checked(tracks.reset(grid));
  checked(field.reset(grid));
  for (int i = 0; i < 120; ++i) {
    near(step(sole).depth_m[centre], depth_m, 1e-7);
  }
}

void dump_meadow(bool changed) {
  MeadowScene scene({.seed = changed ? 17U : 1U});
  ActiveMeadow meadow;
  for (int i = 0; i < 30; ++i) {
    meadow.advance();
    checked(scene.packer.update_from_meadow(meadow.read_tracks()));
  }
  const auto blades = scene.packer.instances();
  const auto ids = scene.visible();
  require(std::ranges::is_sorted(ids) &&
              std::ranges::any_of(blades,
                                  [](const auto& blade) {
                                    return blade.trample_depth_m > 0.01F && blade.bend_x_m > 0.01F;
                                  }),
          "inactive replay");
  const std::array counts{static_cast<std::uint32_t>(blades.size()),
                          static_cast<std::uint32_t>(ids.size())};
  for (const auto bytes : {std::as_bytes(std::span<const std::uint32_t>(counts)),
                           std::as_bytes(blades), std::as_bytes(ids)}) {
    std::cout.write(reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
  }
  require(std::cout.good(), "incomplete binary replay");
}

void acceptance() {
  MeadowScene scene;
  coverage(scene);
  stacked_surfaces();
  culling(scene);
  mapping(scene.packer, {320, 320, {-32, -32}, 0.2, 0.4});
  mapping(scene.packer, {800, 800, {-32, -32}, 0.08, 0.3});
  mapping(scene.packer, {512, 256, {-14.875, -18}, 0.08, 0.25});
  mapping(scene.packer, {1, 21, {-10, -13}, 1, 0.4});
  mapping(scene.packer, {17, 1, {-11, -9}, 1, 0.4});
  tile_boundaries(scene.packer);
  wind(scene);
  repeated_pass(scene.packer);
}

} // namespace
} // namespace wind::placement::test

int main(int argc, char** argv) {
  namespace test = wind::placement::test;
  test::require(argc == 2, "Expected a meadow suite name");
  const std::string_view mode = argv[1];
  if (mode == "acceptance") {
    test::acceptance();
  } else if (mode == "all-rays") {
    test::all_rays();
  } else if (mode == "dump" || mode == "changed") {
    test::dump_meadow(mode == "changed");
  } else {
    test::require(false, "Unknown meadow suite");
  }
}
