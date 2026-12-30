#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <wind/placement/layout.hpp>
#include <wind/placement/wind_shelter.hpp>

namespace wind::placement {
namespace {

constexpr float smoothstep(float edge0, float edge1, float x) noexcept {
  const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
  return t * t * (3.0F - 2.0F * t);
}

std::uint8_t encode_bluff(float nz_abs) noexcept {
  // Smooth hills (slope < 18 deg, nz > 0.951) remain attached; steep ridges/cliffs
  // (slope >= 32 deg, nz <= 0.848) separate flow and cast strong lee wakes.
  const float steep = smoothstep(0.951F, 0.848F, nz_abs);
  const float bluff = 0.25F + 0.65F * steep;
  return static_cast<std::uint8_t>(std::lround(std::clamp(bluff, 0.0F, 1.0F) * 255.0F));
}

void raster_ellipsoid(std::vector<std::uint8_t>& voxels, world::Vec3 origin, world::Vec3 span,
                      world::Vec3 center, float radius_xy, float half_z) noexcept {
  if (!(radius_xy > 0.05F && half_z > 0.05F)) {
    return;
  }
  const float dx = span.x / static_cast<float>(WindShelterGrid::dim_xy);
  const float dy = span.y / static_cast<float>(WindShelterGrid::dim_xy);
  const float dz = span.z / static_cast<float>(WindShelterGrid::dim_z);
  const auto clamp_xy = [](float v) {
    return static_cast<int>(std::clamp(v, 0.0F, static_cast<float>(WindShelterGrid::dim_xy - 1U)));
  };
  const auto clamp_z = [](float v) {
    return static_cast<int>(std::clamp(v, 0.0F, static_cast<float>(WindShelterGrid::dim_z - 1U)));
  };
  const int x0 = clamp_xy(std::floor((center.x - radius_xy - origin.x) / dx));
  const int x1 = clamp_xy(std::ceil((center.x + radius_xy - origin.x) / dx));
  const int y0 = clamp_xy(std::floor((center.y - radius_xy - origin.y) / dy));
  const int y1 = clamp_xy(std::ceil((center.y + radius_xy - origin.y) / dy));
  const int z0 = clamp_z(std::floor((center.z - half_z - origin.z) / dz));
  const int z1 = clamp_z(std::ceil((center.z + half_z - origin.z) / dz));
  const float inv_r2 = 1.0F / (radius_xy * radius_xy);
  const float inv_z2 = 1.0F / (half_z * half_z);
  constexpr std::size_t stride_xy =
      static_cast<std::size_t>(WindShelterGrid::dim_xy) * WindShelterGrid::dim_xy;
  for (int iz = z0; iz <= z1; ++iz) {
    const float wz = origin.z + (static_cast<float>(iz) + 0.5F) * dz;
    const float nz2 = (wz - center.z) * (wz - center.z) * inv_z2;
    if (nz2 > 1.0F) {
      continue;
    }
    const std::size_t z_off = static_cast<std::size_t>(iz) * stride_xy;
    for (int iy = y0; iy <= y1; ++iy) {
      const float wy = origin.y + (static_cast<float>(iy) + 0.5F) * dy;
      const float ny2 = (wy - center.y) * (wy - center.y) * inv_r2;
      if (ny2 + nz2 > 1.0F) {
        continue;
      }
      const std::size_t y_off = z_off + static_cast<std::size_t>(iy) * WindShelterGrid::dim_xy;
      for (int ix = x0; ix <= x1; ++ix) {
        const float wx = origin.x + (static_cast<float>(ix) + 0.5F) * dx;
        const float nx2 = (wx - center.x) * (wx - center.x) * inv_r2;
        if (nx2 + ny2 + nz2 <= 1.0F) {
          voxels[y_off + static_cast<std::size_t>(ix)] = 255U;
        }
      }
    }
  }
}

} // namespace

nature::Status WindShelterGrid::build(const world::Snapshot& scene,
                                      std::span<const WindObstacle> obstacles) noexcept {
  world::Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::max()};
  world::Vec3 high{-low.x, -low.y, -low.z};
  bool any_vertex = false;
  for (const auto& chunk : scene.chunks) {
    if (!chunk || chunk->positions.empty() || chunk->triangles.empty()) {
      continue;
    }
    for (const auto& p : chunk->positions) {
      low.x = std::min(low.x, p.x);
      low.y = std::min(low.y, p.y);
      low.z = std::min(low.z, p.z);
      high.x = std::max(high.x, p.x);
      high.y = std::max(high.y, p.y);
      high.z = std::max(high.z, p.z);
      any_vertex = true;
    }
  }
  for (const auto& obs : obstacles) {
    low.z = std::min(low.z, obs.center_m.z - obs.half_z_m);
    high.z = std::max(high.z, obs.center_m.z + obs.half_z_m);
  }
  if (!any_vertex) {
    low = {-32.0F, -32.0F, -2.0F};
    high = {32.0F, 32.0F, 10.0F};
  }
  const float span_xy = std::clamp(std::max(high.x - low.x, high.y - low.y), 32.0F, 64.0F);
  const float cx = 0.5F * (low.x + high.x);
  const float cy = 0.5F * (low.y + high.y);
  const float min_z = low.z - 1.0F;
  const float max_z = std::max(high.z + 5.0F, min_z + 10.0F);
  const world::Vec3 next_origin{cx - 0.5F * span_xy, cy - 0.5F * span_xy, min_z};
  const world::Vec3 next_span{span_xy, span_xy, max_z - min_z};

  constexpr std::size_t cells_xy = static_cast<std::size_t>(dim_xy) * dim_xy;
  constexpr std::size_t total_voxels = cells_xy * dim_z;
  std::vector<std::uint8_t> next_voxels;
  std::vector<float> next_surface_z;
  std::vector<std::uint8_t> cell_bluff;
  try {
    next_voxels.assign(total_voxels, 0U);
    next_surface_z.assign(cells_xy, min_z);
    cell_bluff.assign(cells_xy, 0U);
  } catch (const std::bad_alloc&) {
    return {nature::Error::initialization, "Wind shelter storage unavailable"};
  }

  const float dx = next_span.x / static_cast<float>(dim_xy);
  const float dy = next_span.y / static_cast<float>(dim_xy);
  const float dz = next_span.z / static_cast<float>(dim_z);

  // Rasterize TerrainChunkMesh triangles strictly via public positions + triangles.
  for (const auto& chunk : scene.chunks) {
    if (!chunk) {
      continue;
    }
    const auto& pos = chunk->positions;
    for (const auto& tri : chunk->triangles) {
      if (tri.indices[0] >= pos.size() || tri.indices[1] >= pos.size() ||
          tri.indices[2] >= pos.size()) {
        continue;
      }
      const auto a = pos[tri.indices[0]];
      const auto b = pos[tri.indices[1]];
      const auto c = pos[tri.indices[2]];
      const float abx = b.x - a.x, aby = b.y - a.y, abz = b.z - a.z;
      const float acx = c.x - a.x, acy = c.y - a.y, acz = c.z - a.z;
      const float nx = aby * acz - abz * acy;
      const float ny = abz * acx - abx * acz;
      const float nz = abx * acy - aby * acx;
      const float nlen = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (!(nlen > 1e-7F)) {
        continue;
      }
      const float nz_unit = nz / nlen;
      const std::uint8_t bluff = encode_bluff(std::abs(nz_unit));
      const float area2 = abx * acy - aby * acx;
      const float tri_min_x = std::min({a.x, b.x, c.x});
      const float tri_max_x = std::max({a.x, b.x, c.x});
      const float tri_min_y = std::min({a.y, b.y, c.y});
      const float tri_max_y = std::max({a.y, b.y, c.y});
      if (tri_max_x < next_origin.x || tri_min_x > next_origin.x + next_span.x ||
          tri_max_y < next_origin.y || tri_min_y > next_origin.y + next_span.y) {
        continue;
      }
      const int x0 =
          std::max(0, static_cast<int>(std::floor((tri_min_x - next_origin.x) / dx - 0.5F)));
      const int x1 = std::min(static_cast<int>(dim_xy) - 1,
                              static_cast<int>(std::ceil((tri_max_x - next_origin.x) / dx - 0.5F)));
      const int y0 =
          std::max(0, static_cast<int>(std::floor((tri_min_y - next_origin.y) / dy - 0.5F)));
      const int y1 = std::min(static_cast<int>(dim_xy) - 1,
                              static_cast<int>(std::ceil((tri_max_y - next_origin.y) / dy - 0.5F)));
      if (std::abs(area2) > 1e-6F) {
        const float inv_area = 1.0F / area2;
        for (int iy = y0; iy <= y1; ++iy) {
          const float wy = next_origin.y + (static_cast<float>(iy) + 0.5F) * dy;
          for (int ix = x0; ix <= x1; ++ix) {
            const float wx = next_origin.x + (static_cast<float>(ix) + 0.5F) * dx;
            const float u = ((wx - a.x) * acy - (wy - a.y) * acx) * inv_area;
            const float v = (abx * (wy - a.y) - aby * (wx - a.x)) * inv_area;
            if (u < -1e-4F || v < -1e-4F || u + v > 1.0001F) {
              continue;
            }
            const float wz = a.z + u * abz + v * acz;
            const std::size_t idx =
                static_cast<std::size_t>(iy) * dim_xy + static_cast<std::size_t>(ix);
            if (wz > next_surface_z[idx]) {
              next_surface_z[idx] = wz;
            }
            cell_bluff[idx] = std::max(cell_bluff[idx], bluff);
          }
        }
      } else {
        // Near-vertical cliff face: mark voxels spanning its vertical elevation band.
        const float z_lo = std::min({a.z, b.z, c.z});
        const float z_hi = std::max({a.z, b.z, c.z});
        const int iz0 = std::max(0, static_cast<int>(std::floor((z_lo - next_origin.z) / dz)));
        const int iz1 = std::min(static_cast<int>(dim_z) - 1,
                                 static_cast<int>(std::ceil((z_hi - next_origin.z) / dz)));
        for (int iy = y0; iy <= y1; ++iy) {
          for (int ix = x0; ix <= x1; ++ix) {
            const std::size_t idx =
                static_cast<std::size_t>(iy) * dim_xy + static_cast<std::size_t>(ix);
            next_surface_z[idx] = std::max(next_surface_z[idx], z_hi);
            for (int iz = iz0; iz <= iz1; ++iz) {
              auto& voxel = next_voxels[static_cast<std::size_t>(iz) * cells_xy + idx];
              voxel = std::max(voxel, bluff);
            }
          }
        }
      }
    }
  }

  // Fill terrain solid volume up to local surface_z with slope-encoded bluffness.
  for (std::size_t idx = 0; idx < cells_xy; ++idx) {
    const std::uint8_t bluff = cell_bluff[idx];
    if (bluff == 0U) {
      continue;
    }
    const float top_z = next_surface_z[idx];
    const int top_iz = std::min(static_cast<int>(dim_z) - 1,
                                static_cast<int>(std::floor((top_z - next_origin.z) / dz)));
    for (int iz = 0; iz <= top_iz; ++iz) {
      auto& voxel = next_voxels[static_cast<std::size_t>(iz) * cells_xy + idx];
      voxel = std::max(voxel, bluff);
    }
  }

  // Rasterize discrete rock placements from the world snapshot.
  for (const auto& item : scene.placements) {
    if (item.prefab == "rock") {
      const auto pts = rock_points(item.position);
      world::Vec3 rmin = pts.front(), rmax = pts.front();
      for (const auto& p : pts) {
        rmin = {std::min(rmin.x, p.x), std::min(rmin.y, p.y), std::min(rmin.z, p.z)};
        rmax = {std::max(rmax.x, p.x), std::max(rmax.y, p.y), std::max(rmax.z, p.z)};
      }
      const world::Vec3 ctr{0.5F * (rmin.x + rmax.x), 0.5F * (rmin.y + rmax.y),
                            0.5F * (rmin.z + rmax.z)};
      const float rxy = 0.25F * ((rmax.x - rmin.x) + (rmax.y - rmin.y));
      const float hz = 0.5F * (rmax.z - rmin.z);
      raster_ellipsoid(next_voxels, next_origin, next_span, ctr, rxy, hz);
    } else if (item.prefab == "boulder_01") {
      // Verified boulder_01 scan bounds: 1.272 m x 1.830 m x 1.004 m above placement foot.
      const world::Vec3 ctr{item.position.x - 0.11F, item.position.y + 0.03F,
                            item.position.z + 0.43F};
      raster_ellipsoid(next_voxels, next_origin, next_span, ctr, 0.78F, 0.50F);
    }
  }

  // Rasterize external scanned cliff / river rock obstacles.
  for (const auto& obs : obstacles) {
    raster_ellipsoid(next_voxels, next_origin, next_span, obs.center_m, obs.radius_m, obs.half_z_m);
  }

  origin_m_ = next_origin;
  span_m_ = next_span;
  voxels_ = std::move(next_voxels);
  surface_z_ = std::move(next_surface_z);
  canopy_shelter_.clear();
  baked_canopy_z_ = -1.0F;
  return {};
}

float WindShelterGrid::sample_voxel(float wx, float wy, float wz) const noexcept {
  const float fx = (wx - origin_m_.x) / span_m_.x * static_cast<float>(dim_xy) - 0.5F;
  const float fy = (wy - origin_m_.y) / span_m_.y * static_cast<float>(dim_xy) - 0.5F;
  const float fz = (wz - origin_m_.z) / span_m_.z * static_cast<float>(dim_z) - 0.5F;
  if (fx < -0.5F || fx > static_cast<float>(dim_xy) - 0.5F || fy < -0.5F ||
      fy > static_cast<float>(dim_xy) - 0.5F || fz < -0.5F ||
      fz > static_cast<float>(dim_z) - 0.5F) {
    return 0.0F;
  }
  const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, static_cast<int>(dim_xy) - 1);
  const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, static_cast<int>(dim_xy) - 1);
  const int z0 = std::clamp(static_cast<int>(std::floor(fz)), 0, static_cast<int>(dim_z) - 1);
  const int x1 = std::min(x0 + 1, static_cast<int>(dim_xy) - 1);
  const int y1 = std::min(y0 + 1, static_cast<int>(dim_xy) - 1);
  const int z1 = std::min(z0 + 1, static_cast<int>(dim_z) - 1);
  const float tx = std::clamp(fx - static_cast<float>(x0), 0.0F, 1.0F);
  const float ty = std::clamp(fy - static_cast<float>(y0), 0.0F, 1.0F);
  const float tz = std::clamp(fz - static_cast<float>(z0), 0.0F, 1.0F);
  constexpr std::size_t cells_xy = static_cast<std::size_t>(dim_xy) * dim_xy;
  const auto at = [&](int x, int y, int z) noexcept {
    return static_cast<float>(
               voxels_[static_cast<std::size_t>(z) * cells_xy +
                       static_cast<std::size_t>(y) * dim_xy + static_cast<std::size_t>(x)]) *
           (1.0F / 255.0F);
  };
  const float c00 = std::lerp(at(x0, y0, z0), at(x1, y0, z0), tx);
  const float c10 = std::lerp(at(x0, y1, z0), at(x1, y1, z0), tx);
  const float c01 = std::lerp(at(x0, y0, z1), at(x1, y0, z1), tx);
  const float c11 = std::lerp(at(x0, y1, z1), at(x1, y1, z1), tx);
  return std::lerp(std::lerp(c00, c10, ty), std::lerp(c01, c11, ty), tz);
}

float WindShelterGrid::sample_surface_z(float wx, float wy) const noexcept {
  const float fx = std::clamp((wx - origin_m_.x) / span_m_.x * static_cast<float>(dim_xy) - 0.5F,
                              0.0F, static_cast<float>(dim_xy) - 1.0F);
  const float fy = std::clamp((wy - origin_m_.y) / span_m_.y * static_cast<float>(dim_xy) - 0.5F,
                              0.0F, static_cast<float>(dim_xy) - 1.0F);
  const int x0 = static_cast<int>(std::floor(fx));
  const int y0 = static_cast<int>(std::floor(fy));
  const int x1 = std::min(x0 + 1, static_cast<int>(dim_xy) - 1);
  const int y1 = std::min(y0 + 1, static_cast<int>(dim_xy) - 1);
  const float tx = fx - static_cast<float>(x0);
  const float ty = fy - static_cast<float>(y0);
  const auto at = [&](int x, int y) noexcept {
    return surface_z_[static_cast<std::size_t>(y) * dim_xy + static_cast<std::size_t>(x)];
  };
  return std::lerp(std::lerp(at(x0, y0), at(x1, y0), tx), std::lerp(at(x0, y1), at(x1, y1), tx),
                   ty);
}

float WindShelterGrid::sample(float world_x_m, float world_y_m, float canopy_z_m,
                              nature::Vec2 wind_m_s) const noexcept {
  if (voxels_.empty()) {
    return 1.0F;
  }
  const float speed = static_cast<float>(std::hypot(wind_m_s.x, wind_m_s.y));
  if (!(speed > 1e-4F)) {
    return 1.0F;
  }
  const float ux = static_cast<float>(wind_m_s.x) / speed;
  const float uy = static_cast<float>(wind_m_s.y) / speed;
  const float pz = sample_surface_z(world_x_m, world_y_m) + canopy_z_m;

  // Upwind aerodynamic march matching wind_field.slang:
  // follows the ~1:6 bluff-body shear-layer reattachment slope so near rocks
  // and steep ridges cast deep lee cavities while broad terraces reattach.
  float peak_block = 0.0F;
  float sum_block = 0.0F;
  for (int k = 0; k < 12; ++k) {
    const float kf = static_cast<float>(k);
    const float dist = 0.55F + 0.85F * kf + 0.045F * kf * kf;
    const float qx = world_x_m - ux * dist;
    const float qy = world_y_m - uy * dist;
    const float o0 = sample_voxel(qx, qy, pz + 0.08F + 0.17F * dist);
    const float o1 = sample_voxel(qx, qy, pz + 0.45F + 0.22F * dist);
    const float o2 = sample_voxel(qx, qy, pz + 1.05F + 0.28F * dist);
    const float occ = std::max(0.92F * o0, 0.70F * o1 + 0.30F * o2);
    const float decay = std::exp(-dist * (1.0F / 5.5F));
    peak_block = std::max(peak_block, occ * decay);
    sum_block += occ * std::exp(-dist * (1.0F / 5.0F));
  }
  const float block = std::clamp(std::max(peak_block, 0.22F * sum_block), 0.0F, 1.0F);
  const float attenuation = smoothstep(0.22F, 0.84F, block);
  return std::clamp(1.0F - (1.0F - min_shelter) * attenuation, min_shelter, 1.0F);
}

float WindShelterGrid::sample_canopy(float wx, float wy) const noexcept {
  const float fx = (wx - origin_m_.x) / span_m_.x * static_cast<float>(dim_xy) - 0.5F;
  const float fy = (wy - origin_m_.y) / span_m_.y * static_cast<float>(dim_xy) - 0.5F;
  if (fx < -0.5F || fx > static_cast<float>(dim_xy) - 0.5F || fy < -0.5F ||
      fy > static_cast<float>(dim_xy) - 0.5F) {
    return 1.0F;
  }
  const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, static_cast<int>(dim_xy) - 1);
  const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, static_cast<int>(dim_xy) - 1);
  const int x1 = std::min(x0 + 1, static_cast<int>(dim_xy) - 1);
  const int y1 = std::min(y0 + 1, static_cast<int>(dim_xy) - 1);
  const float tx = std::clamp(fx - static_cast<float>(x0), 0.0F, 1.0F);
  const float ty = std::clamp(fy - static_cast<float>(y0), 0.0F, 1.0F);
  const auto at = [&](int x, int y) noexcept {
    return canopy_shelter_[static_cast<std::size_t>(y) * dim_xy + static_cast<std::size_t>(x)];
  };
  return std::lerp(std::lerp(at(x0, y0), at(x1, y0), tx), std::lerp(at(x0, y1), at(x1, y1), tx),
                   ty);
}

nature::Status WindShelterGrid::bake_canopy(float canopy_z_m, nature::Vec2 wind_m_s) noexcept {
  if (voxels_.empty()) {
    canopy_shelter_.clear();
    baked_canopy_z_ = -1.0F;
    return {};
  }
  constexpr std::size_t cells_xy = static_cast<std::size_t>(dim_xy) * dim_xy;
  std::vector<float> next;
  try {
    next.resize(cells_xy, 1.0F);
  } catch (const std::bad_alloc&) {
    return {nature::Error::initialization, "Wind canopy shelter cache unavailable"};
  }
  const float dx = span_m_.x / static_cast<float>(dim_xy);
  const float dy = span_m_.y / static_cast<float>(dim_xy);
  for (std::uint32_t iy = 0; iy < dim_xy; ++iy) {
    const float wy = origin_m_.y + (static_cast<float>(iy) + 0.5F) * dy;
    const std::size_t row = static_cast<std::size_t>(iy) * dim_xy;
    for (std::uint32_t ix = 0; ix < dim_xy; ++ix) {
      const float wx = origin_m_.x + (static_cast<float>(ix) + 0.5F) * dx;
      next[row + ix] = sample(wx, wy, canopy_z_m, wind_m_s);
    }
  }
  canopy_shelter_ = std::move(next);
  baked_wind_ = wind_m_s;
  baked_canopy_z_ = canopy_z_m;
  return {};
}

nature::Status WindShelterGrid::fill_meadow(const nature::MeadowConfig& grid, nature::Vec2 wind_m_s,
                                            std::vector<float>& out_shelter) const noexcept {
  const std::size_t count = grid.rows * grid.columns;
  if (out_shelter.size() != count) {
    try {
      out_shelter.resize(count, 1.0F);
    } catch (const std::bad_alloc&) {
      return {nature::Error::initialization, "Wind shelter plane unavailable"};
    }
  }
  const float canopy_z = static_cast<float>(grid.height_m);
  const bool use_cache = !canopy_shelter_.empty() && baked_canopy_z_ == canopy_z &&
                         baked_wind_.x == wind_m_s.x && baked_wind_.y == wind_m_s.y;
  for (std::size_t y = 0; y < grid.rows; ++y) {
    const float wy =
        static_cast<float>(grid.origin_m.y + (static_cast<double>(y) + 0.5) * grid.cell_m);
    const std::size_t row = y * grid.columns;
    if (use_cache) {
      for (std::size_t x = 0; x < grid.columns; ++x) {
        const float wx =
            static_cast<float>(grid.origin_m.x + (static_cast<double>(x) + 0.5) * grid.cell_m);
        out_shelter[row + x] = sample_canopy(wx, wy);
      }
    } else {
      for (std::size_t x = 0; x < grid.columns; ++x) {
        const float wx =
            static_cast<float>(grid.origin_m.x + (static_cast<double>(x) + 0.5) * grid.cell_m);
        out_shelter[row + x] = sample(wx, wy, canopy_z, wind_m_s);
      }
    }
  }
  return {};
}

} // namespace wind::placement
