#include "river.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace wind::capture {
// One continuous dolly under the arch, towards the plunge pool and up over the lip.
// Keep focal length and sunlight fixed throughout the exposure change.
render::Camera river::travel(float time) {
  constexpr auto pi = std::numbers::pi_v<float>;
  const float t = .5F - .5F * std::cos(time * pi);
  const float arc = std::sin(t * pi);
  const float lift = std::clamp((t - .43F) / .57F, 0.F, 1.F);
  const float rise = lift * lift * (3 - 2 * lift);
  const world::Vec3 eye{8.F - 9.4F * t, .19F + 1.06F * arc, 1.48F - .95F * arc + 1.27F * rise};
  return {
      eye,
      {eye.x - 4.2F, eye.y - .24F - 1.15F * arc, eye.z - .78F - 2.24F * arc * arc + .29F * rise},
      68};
}

Reach::Reach(bool step, bool stones, bool wall, float shift, bool optics, bool dry, bool valley,
             bool showcase)
    : dry_bed(dry), plunge_pool(step && stones) {
  scene.revision = 33U + 128U * unsigned(showcase) + 64U * unsigned(valley) + 32U * unsigned(dry) +
                   16U * unsigned(optics) + unsigned(step) + 2U * unsigned(stones) +
                   4U * unsigned(wall) + 8U * unsigned(shift != 0);
  scene.world_hash = "rapids-" + std::to_string(scene.revision);
  std::array<std::shared_ptr<world::TerrainChunkMesh>, 4> chunks;
  for (unsigned i = 0; i < 4; ++i) {
    chunks[i] = std::make_shared<world::TerrainChunkMesh>();
    chunks[i]->id = i;
    scene.chunks[i] = chunks[i];
  }
  if (stones) {
    // Centers in metres, uniform scale and yaw in radians. Keep dense
    // silhouettes close to the camera and use the coarse LOD on the rim.
    scans = {
        {0, 1, {-2.15F, shift, .085F}, .94F, 1.08F},   {1, 2, {-3.1F, -1.47F, -.035F}, .47F, -.44F},
        {3, 2, {-1.4F, 1.4F, .028F}, 1.06F, .76F},     {2, 2, {-.64F, -1.72F, .11F}, .54F, .56F},
        {4, 1, {-3.44F, 1.66F, -.015F}, 4.35F, -.93F}, {5, 0, {-2.9F, .89F, -.12F}, 6.1F, .84F},
        {4, 1, {-1.1F, -.73F, -.18F}, 2.4F, 1.23F},    {5, 1, {-3.7F, -.65F, -.16F}, 4.6F, -.41F},
        {1, 2, {-6.24F, -1.55F, .48F}, 1.31F, .24F},   {2, 2, {-6.28F, 2.24F, .68F}, 1.39F, -.67F},
        {0, 2, {-2.56F, -4.24F, .85F}, 2.18F, 1.17F},  {2, 2, {-1.8F, 4.35F, .56F}, 1.48F, 1.34F}};
    if (step) {
      scans.insert(scans.end(),
                   {{1, 2, {.26F, -3.11F, -.44F}, 1.27F, 1.28F},
                    {3, 2, {.09F, 3.37F, .16F}, 2.72F, .67F},
                    {0, 2, {.44F, -2.62F, -1.67F}, 1.92F, -.16F},
                    {2, 2, {.72F, 2.55F, -1.9F}, 1.07F, .44F},
                    // Use a rounded bank on the valley route. The flat-topped
                    // scan forms a small, isolated pool above the outflow.
                    valley ? render::RiverRock{0, 1, {2.92F, -3.04F, -2.61F}, 1.88F, .09F}
                           : render::RiverRock{1, 2, {2.72F, -3.22F, -2.63F}, 1.24F, .83F},
                    {4, 2, {2.36F, 1.7F, -2.94F}, 6.2F, .73F},
                    // Continue the canyon beyond the open boundary. Keep
                    // the inlet clear of the support of each convex hull.
                    {0, 2, {-5.58F, -.42F, .23F}, 1.13F, .12F},
                    {2, 2, {-5.81F, -1.96F, .42F}, .78F, .0F},
                    {3, 2, {-5.23F, 1.19F, .17F}, 1.31F, 0.F},
                    {4, 2, {-5.17F, 2.4F, .23F}, 4.51F, 0.F},
                    {3, 2, {-5.36F, -3.45F, .43F}, 1.6F, .0F}});
    }
  }
  if (valley) {
    if (showcase) {
      // Clear the lower eastern ledge for the landing and the footpath.
      std::erase_if(scans,
                    [](const auto& scan) { return scan.center.x > 1.8F && scan.center.y > 0; });
    }
    // Scan-built arch downstream of the particle grid. No overhead triangle
    // crosses the solver's single-valued bed or changes the hydraulic head.
    scans.insert(scans.end(), {{1, 1, {6.93F, -2.54F, .06F}, 1.29F, -.16F},
                               {1, 1, {6.95F, 2.62F, .25F}, 1.34F, .21F},
                               {2, 1, {6.86F, -2.61F, 1.54F}, 1.27F, .37F},
                               {0, 0, {6.86F, 2.53F, 1.72F}, 1.91F, -.19F},
                               {5, 0, {6.93F, 0, 2.85F}, 42.F, .08F}});
  }
  const auto terrace = [](double x, double y, double z) {
    // Two level landings above the plunge pool. The inside edge flares
    // towards the approach while leaving the centre channel open.
    const auto shelf =
        std::min({(x - (y > 0 ? 1.3 : 3.2)) * 1.6, (6.4 - x) * 1.25,
                  (std::abs(y) - 1.22 - .09 * std::sin(4 * x)) * 2.5, (5.8 - std::abs(y)) * .9});
    const double w = std::clamp(shelf, 0., 1.);
    return std::lerp(z, -1.42, w * w * (3 - 2 * w));
  };
  const auto bed = [=](double x, double y) {
    double z = optics ? (x < 0 ? -1. : -.10) : -.27;
    if (stones) {
      z += .018 * std::sin(12 * x + 3 * y) * std::cos(16 * y) + .011 * std::sin(29 * y - 8 * x);
    }
    double bank = std::abs(y) - 3.25 + .13 * std::sin(3 * x + y) + .07 * std::cos(6 * y - x);
    if (step && stones) {
      double crag = std::abs(y + .16 * std::sin(5 * x)) - 1.95 + .11 * std::cos(9 * y + x);
      double rim = 1.65 * crag - 1.12 * std::abs(x) + .095 * std::cos(11 * x + 2 * y) +
                   .046 * std::cos(17 * y);
      z = std::max(z - (x > 0 ? 3 : 0), rim);
    } else if (step && x > 0) {
      z -= 3;
    }
    z = std::max(z, bank * 1.28 - (step && x > 0 ? 3 : 0));
    if (showcase && x > 0) {
      // Deepen only the pool. Leave the head, inlet and outlet unchanged.
      const double r = std::hypot((x - 2.38) / 2.31, y / 1.84);
      const double w = std::clamp(1.6 * (1. - r), 0., 1.);
      z -= 1.38 * w * w * (3 - 2 * w);
      z = terrace(x, y, z);
    }
    return z;
  };
  // A shared vertex gets the same tangent on either side of the waterline.
  // Take one-sided differences at the cliff so its vertical face stays sharp.
  auto bank_normal = [&](world::Vec3 pt) {
    const double x = pt.x, y = pt.y;
    double left = x - spacing, right = x + spacing;
    if (step) {
      if (x > 0 || (x == 0 && pt.z < bed(0, y) - .001)) {
        left = std::max(.0001, left);
      } else {
        right = std::min(0., right);
      }
    }
    const double u = (left + right) * .5;
    const double nx = (bed(left, y) - bed(right, y)) / (right - left);
    const double ny = (bed(u, y - spacing) - bed(u, y + spacing)) / (2 * spacing);
    const double length = std::hypot(nx, ny, 1.);
    return world::Vec3{float(nx / length), float(ny / length), float(1 / length)};
  };
  auto quad = [&](unsigned chunk, std::array<world::Vec3, 4> points, world::Vec3 normal) {
    if (showcase) {
      // Isolate plantable triangles so grass never roots in a wet cell.
      const bool dry_face =
          std::ranges::all_of(points, [](world::Vec3 p) { return p.z > (p.x > 0 ? -2.5F : .18F); });
      chunk = dry_face ? 3U : chunk == 3 ? 2U : chunk;
    }
    auto& mesh = *chunks.at(chunk);
    auto k = static_cast<std::uint32_t>(mesh.positions.size());
    for (auto pt : points) {
      mesh.positions.push_back(pt);
      const bool bank = stones && normal.z > 0 && std::abs(pt.x) < 4.75F && std::abs(pt.y) < 4.75F;
      mesh.normals.push_back(bank ? bank_normal(pt) : normal);
      mesh.shore.push_back({chunk == 0 || (showcase && chunk == 3) ? 0.F : 1.6F});
    }
    auto mat = chunk == 0 ? render::rock_id : render::terrain_id;
    if (!showcase || points[0] != points[1]) {
      mesh.triangles.push_back({{k, k + 1, k + 2}, mat});
    }
    if (!showcase || points[2] != points[3]) {
      mesh.triangles.push_back({{k, k + 2, k + 3}, mat});
    }
  };
  std::vector<double> bed_samples, depth;
  for (int j = 0; j < side; ++j) {
    for (int i = 0; i < side; ++i) {
      const double x = (i - 39.5) * spacing, y = (j - 39.5) * spacing;
      double level = step && x > 0 ? -3 : 0;
      bed_samples.push_back(bed(x, y));
      depth.push_back(dry ? 0. : std::max(0., level - bed(x, y)));
      if (i == side - 1 || j == side - 1) {
        continue;
      }
      auto pt = [&](double u, double v) {
        return world::Vec3{float(u), float(v), float(bed(u, v))};
      };
      auto a = pt(x, y), b = pt(x + spacing, y), c = pt(x + spacing, y + spacing),
           d = pt(x, y + spacing);
      if (i == 0 && step && stones && !valley) {
        // Share the bed edge exactly. A fixed-height skirt leaves a crack
        // below the inlet when the pebble relief rises above its edge.
        const world::Vec3 west_a{-4.76F, a.y, -.16F}, west_d{-4.76F, d.y, -.16F};
        quad(1, {west_a, a, d, west_d}, {0, 0, 1});
      }
      if (step && i == 39) {
        auto e = pt(0, y), f = pt(0, y + spacing), g = e, h = f;
        g.z = float(bed(.0001, y));
        h.z = float(bed(.0001, y + spacing));
        // Where both sides meet the rim, weld sub-millimetre slivers
        // before indexing. The collider and renderer use the same seam.
        if (showcase) {
          if (std::abs(g.z - e.z) < .001F) {
            g = e;
          }
          if (std::abs(h.z - f.z) < .001F) {
            h = f;
          }
        }
        quad(1, {a, e, f, d}, {0, 0, 1});
        quad(0, {e, g, h, f}, {1, 0, 0});
        quad(2, {g, b, c, h}, {0, 0, 1});
      } else {
        double nx = (a.z - b.z + d.z - c.z) / (2 * spacing),
               ny = (a.z - d.z + b.z - c.z) / (2 * spacing);
        double length = std::hypot(nx, ny, 1);
        quad(!optics && std::max({a.z, b.z, c.z, d.z}) > level - .18 ? 0U
             : x < 0                                                 ? 1U
             : y < 0                                                 ? 2U
                                                                     : 3U,
             {a, b, c, d}, {float(nx / length), float(ny / length), float(1 / length)});
      }
    }
  }
  // Continue the canyon beyond the hydraulic patch to close the horizon.
  const int radius = showcase ? 114 : 86;
  for (int j = -radius; j < radius; ++j) {
    for (int i = -radius; i < radius; ++i) {
      if (i >= -40 && i < 40 && j >= -40 && j < 40) {
        continue;
      }
      auto cliff = [=, &bed](int u, int v) {
        const auto axis = [showcase](int index) {
          if (!showcase || std::abs(index) <= 80) {
            return index * .119;
          }
          return std::copysign(9.52 + (std::abs(index) - 80) * .67, index);
        };
        double x = axis(u), y = axis(v);
        double d = std::max(std::abs(x), std::abs(y)) - 4.76;
        double z = std::min(4., 1.4 * d) + .46 * std::sin(2 * x + 3 * y) +
                   .34 * std::sin(4 * y - 2 * x) + .12 * std::cos(16 * x + y) +
                   .12 * std::sin(21 * y);
        if (valley) {
          // A rounded rim with irregular buttresses. Keep the inlet, scanner
          // contacts and SPH domain unchanged.
          const double wall_height = std::clamp(d / 3.8, 0., 1.);
          z = 4.1 * wall_height * (2 - wall_height) + .42 * std::sin(.83 * x + 1.63 * y) +
              .28 * std::cos(2.4 * y - 1.76 * x) + .10 * std::cos(4.7 * x + y) +
              .055 * std::sin(6.7 * y + x);
        }
        if (u <= -40) {
          z += .55;
          if (step && stones) {
            // Join the inlet at the bed and let the rim climb behind the scans.
            const double run = std::clamp((-4.76 - x) * 1.75, 0., 1.);
            z = -.16 + run * (z + .16);
          }
        }
        if (std::abs(v) >= 40) {
          z += valley ? 1.75 * std::min(1., (std::abs(v) - 40) * .08) : 1.75;
        }
        if (valley && std::abs(u) > 40) {
          // Open a sightline upstream to the distant ridges and leave
          // clearance under the downstream arch. Keep the inlet seam fixed.
          const double width = x < 0 ? 4.7 : 2.7;
          const double w = std::clamp(2. - std::abs(y) * 2 / width, 0., 1.);
          z *= 1 - (x < 0 ? .92 : .52) * w * w * (3 - 2 * w) * std::min(1., d);
        }
        z += x > 0 && step ? -3 : 0;
        if (valley && d < 1.65) {
          // Join the canyon to the actual edge vertices of the hydraulic
          // patch. Each side has 79 cells and a split at the lip. Fade
          // the small difference in spacing into the outer apron.
          const auto edge = [](int cell) {
            return cell == 0 ? 0. : std::copysign((std::abs(cell) - .5) * spacing, cell);
          };
          const auto sx = edge(u), sy = edge(v);
          const auto bx = std::clamp(sx, -4.74, 4.74), by = std::clamp(sy, -4.74, 4.74);
          const double rim = v == 0 ? .5 * (bed(bx, -.06) + bed(bx, .06)) : bed(bx, by);
          const double t = std::max(0., d / 1.65);
          const double w = t * t * (3 - 2 * t);
          x = std::lerp(sx, x, w);
          y = std::lerp(sy, y, w);
          z = std::lerp(rim, z, w);
        }
        if (showcase) {
          const double pasture = 2.3 + .8 * std::sin(.43 * x + .17 * y) + .5 * std::cos(.5 * y);
          z = terrace(x, y, std::lerp(z, pasture, std::clamp((d - 2.6) / 3., 0., 1.)));
        }
        return world::Vec3{float(x), float(y), float(z)};
      };
      auto a = cliff(i, j), b = cliff(i + 1, j), c = cliff(i + 1, j + 1), d = cliff(i, j + 1);
      double nx = (a.z - b.z + d.z - c.z) / (showcase ? 2. * (b.x - a.x) : .238);
      double ny = (a.z - d.z + b.z - c.z) / (showcase ? 2. * (d.y - a.y) : .238);
      double length = std::hypot(nx, ny, 1);
      quad(0, {a, b, c, d}, {float(nx / length), float(ny / length), float(1 / length)});
    }
  }
  if (!valley) {
    for (int i = -40; i < 40; ++i) {
      auto a = .119F * float(i), b = a + .119F;
      if (!(stones && step)) {
        quad(0, {{{-4.75F, a, -2}, {-4.75F, b, -2}, {-4.75F, b, 1.25F}, {-4.75F, a, 1.25F}}},
             {1, 0, 0});
      }
      for (float y : {-4.75F, 4.75F}) {
        quad(0, {{{a, y, -5}, {b, y, -5}, {b, y, 1.85F}, {a, y, 1.85F}}},
             {0, y > 0 ? -1.F : 1.F, 0});
      }
    }
  }
  if (wall) {
    quad(0, {{{-15, 3.12F, -10}, {-15, 3.12F, 10}, {15, 3.12F, 10}, {15, 3.12F, -10}}}, {0, 1, 0});
  }
  nature::WaterGrid grid{side, side, {-4.8, -4.8}, spacing};
  grid.open_west = grid.open_east = true;
  if (!water.reset(grid, bed_samples, depth, 0, scene.revision, 1)) {
    throw std::runtime_error("Invalid reach");
  }
}

void Reach::bind(render::Frame& frame, const nature::OverwashView& seed,
                 render::Rapids effects) const {
  frame.water_tier = dry_bed ? render::WaterTier::off : render::WaterTier::k250;
  frame.overwash = &seed;
  frame.rapids = effects;
  frame.river_rocks = scans;
  frame.water_sill_m = .035F;
  if (plunge_pool) {
    frame.downstream_sill_m = -2.6F;
  }
  frame.waves = nullptr;
}
} // namespace wind::capture
