#include "wind_field.hpp"

#include "error.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <vector>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/layout.hpp>

namespace wind::render::detail {
namespace {

constexpr float smoothstep(float edge0, float edge1, float x) noexcept {
  const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0F, 1.0F);
  return t * t * (3.0F - 2.0F * t);
}

std::uint8_t encode_bluff(float nz_abs) noexcept {
  const float steep = smoothstep(0.951F, 0.848F, nz_abs);
  const float bluff = 0.25F + 0.65F * steep;
  return static_cast<std::uint8_t>(std::lround(std::clamp(bluff, 0.0F, 1.0F) * 255.0F));
}

void raster_ellipsoid(std::span<std::uint8_t> voxels, const WindVolumeDomain& domain, Vec3 center,
                      float radius_xy, float half_z) noexcept {
  if (!(radius_xy > 0.05F && half_z > 0.05F)) {
    return;
  }
  const float dx = domain.span.x / static_cast<float>(WindObstacles::dim_xy);
  const float dy = domain.span.y / static_cast<float>(WindObstacles::dim_xy);
  const float dz = domain.span.z / static_cast<float>(WindObstacles::dim_z);
  const auto clamp_xy = [](float v) {
    return static_cast<int>(std::clamp(v, 0.0F, static_cast<float>(WindObstacles::dim_xy - 1U)));
  };
  const auto clamp_z = [](float v) {
    return static_cast<int>(std::clamp(v, 0.0F, static_cast<float>(WindObstacles::dim_z - 1U)));
  };
  const int x0 = clamp_xy(std::floor((center.x - radius_xy - domain.origin.x) / dx));
  const int x1 = clamp_xy(std::ceil((center.x + radius_xy - domain.origin.x) / dx));
  const int y0 = clamp_xy(std::floor((center.y - radius_xy - domain.origin.y) / dy));
  const int y1 = clamp_xy(std::ceil((center.y + radius_xy - domain.origin.y) / dy));
  const int z0 = clamp_z(std::floor((center.z - half_z - domain.origin.z) / dz));
  const int z1 = clamp_z(std::ceil((center.z + half_z - domain.origin.z) / dz));
  const float inv_r2 = 1.0F / (radius_xy * radius_xy);
  const float inv_z2 = 1.0F / (half_z * half_z);
  constexpr std::size_t cells_xy =
      static_cast<std::size_t>(WindObstacles::dim_xy) * WindObstacles::dim_xy;
  for (int iz = z0; iz <= z1; ++iz) {
    const float wz = domain.origin.z + (static_cast<float>(iz) + 0.5F) * dz;
    const float nz2 = (wz - center.z) * (wz - center.z) * inv_z2;
    if (nz2 > 1.0F) {
      continue;
    }
    const std::size_t z_off = static_cast<std::size_t>(iz) * cells_xy;
    for (int iy = y0; iy <= y1; ++iy) {
      const float wy = domain.origin.y + (static_cast<float>(iy) + 0.5F) * dy;
      const float ny2 = (wy - center.y) * (wy - center.y) * inv_r2;
      if (ny2 + nz2 > 1.0F) {
        continue;
      }
      const std::size_t y_off = z_off + static_cast<std::size_t>(iy) * WindObstacles::dim_xy;
      for (int ix = x0; ix <= x1; ++ix) {
        const float wx = domain.origin.x + (static_cast<float>(ix) + 0.5F) * dx;
        const float nx2 = (wx - center.x) * (wx - center.x) * inv_r2;
        if (nx2 + ny2 + nz2 <= 1.0F) {
          voxels[y_off + static_cast<std::size_t>(ix)] = 255U;
        }
      }
    }
  }
}

void raster_rock_proxy(std::span<std::uint8_t> voxels, const WindVolumeDomain& domain,
                       const RiverRock& instance, const assets::RockProxy& proxy) noexcept {
  if (!(instance.scale > 0.0F && proxy.radius > 0.0F)) {
    return;
  }
  const float world_r = instance.scale * proxy.radius;
  const float dx = domain.span.x / static_cast<float>(WindObstacles::dim_xy);
  const float dy = domain.span.y / static_cast<float>(WindObstacles::dim_xy);
  const float dz = domain.span.z / static_cast<float>(WindObstacles::dim_z);
  const int x0 = std::max(
      0, static_cast<int>(std::floor((instance.center.x - world_r - domain.origin.x) / dx)));
  const int x1 =
      std::min(static_cast<int>(WindObstacles::dim_xy) - 1,
               static_cast<int>(std::ceil((instance.center.x + world_r - domain.origin.x) / dx)));
  const int y0 = std::max(
      0, static_cast<int>(std::floor((instance.center.y - world_r - domain.origin.y) / dy)));
  const int y1 =
      std::min(static_cast<int>(WindObstacles::dim_xy) - 1,
               static_cast<int>(std::ceil((instance.center.y + world_r - domain.origin.y) / dy)));
  const int z0 = std::max(
      0, static_cast<int>(std::floor((instance.center.z - world_r - domain.origin.z) / dz)));
  const int z1 =
      std::min(static_cast<int>(WindObstacles::dim_z) - 1,
               static_cast<int>(std::ceil((instance.center.z + world_r - domain.origin.z) / dz)));
  const float c = std::cos(-instance.yaw);
  const float s = std::sin(-instance.yaw);
  const float inv_scale = 1.0F / instance.scale;
  constexpr std::size_t cells_xy =
      static_cast<std::size_t>(WindObstacles::dim_xy) * WindObstacles::dim_xy;
  for (int iz = z0; iz <= z1; ++iz) {
    const float wz = domain.origin.z + (static_cast<float>(iz) + 0.5F) * dz;
    const float lz = (wz - instance.center.z) * inv_scale + proxy.center.z;
    if (lz < proxy.low.z || lz > proxy.high.z) {
      continue;
    }
    const std::size_t z_off = static_cast<std::size_t>(iz) * cells_xy;
    for (int iy = y0; iy <= y1; ++iy) {
      const float wy = domain.origin.y + (static_cast<float>(iy) + 0.5F) * dy;
      const float ry = wy - instance.center.y;
      const std::size_t y_off = z_off + static_cast<std::size_t>(iy) * WindObstacles::dim_xy;
      for (int ix = x0; ix <= x1; ++ix) {
        const float wx = domain.origin.x + (static_cast<float>(ix) + 0.5F) * dx;
        const float rx = wx - instance.center.x;
        const Vec3 local{(c * rx - s * ry) * inv_scale + proxy.center.x,
                         (s * rx + c * ry) * inv_scale + proxy.center.y, lz};
        if (local.x < proxy.low.x || local.x > proxy.high.x || local.y < proxy.low.y ||
            local.y > proxy.high.y) {
          continue;
        }
        if (proxy.distance(local) <= 0.0F) {
          voxels[y_off + static_cast<std::size_t>(ix)] = 255U;
        }
      }
    }
  }
}

} // namespace

void WindObstacles::build(const Frame& frame, const assets::Scan* boulder,
                          std::span<const assets::Rock> rocks) {
  Vec3 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
           std::numeric_limits<float>::max()};
  Vec3 high{-low.x, -low.y, -low.z};
  bool any_vertex = false;
  for (const auto& chunk : frame.snapshot.chunks) {
    if (!chunk || chunk->positions.empty() || chunk->triangles.empty()) {
      continue;
    }
    for (const auto& p : chunk->positions) {
      low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
      high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
      any_vertex = true;
    }
  }
  const auto expand_rock = [&](const RiverRock& item) {
    if (item.layer < rocks.size()) {
      const float r = item.scale * rocks[item.layer].proxy.radius;
      low.z = std::min(low.z, item.center.z - r);
      high.z = std::max(high.z, item.center.z + r);
    }
  };
  for (const auto& item : frame.river_rocks) {
    expand_rock(item);
  }
  for (const auto& item : frame.cliffs) {
    expand_rock(item);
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
  domain.origin = {cx - 0.5F * span_xy, cy - 0.5F * span_xy, min_z};
  domain.span = {span_xy, span_xy, max_z - min_z};

  constexpr std::size_t cells_xy = static_cast<std::size_t>(dim_xy) * dim_xy;
  constexpr std::size_t voxel_bytes = cells_xy * dim_z;
  constexpr std::size_t ground_bytes = cells_xy * sizeof(float);

  std::vector<std::uint8_t> voxels(voxel_bytes, 0U);
  std::vector<float> surface_z(cells_xy, min_z);
  std::vector<std::uint8_t> cell_bluff(cells_xy, 0U);

  const float dx = domain.span.x / static_cast<float>(dim_xy);
  const float dy = domain.span.y / static_cast<float>(dim_xy);
  const float dz = domain.span.z / static_cast<float>(dim_z);

  // Rasterize TerrainChunkMesh triangles strictly via public positions + triangles.
  for (const auto& chunk : frame.snapshot.chunks) {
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
      const auto ab = b - a;
      const auto ac = c - a;
      const auto cr = cross(ab, ac);
      const float nlen = std::sqrt(dot(cr, cr));
      if (!(nlen > 1e-7F)) {
        continue;
      }
      const std::uint8_t bluff = encode_bluff(std::abs(cr.z / nlen));
      const float area2 = ab.x * ac.y - ab.y * ac.x;
      const float tri_min_x = std::min({a.x, b.x, c.x});
      const float tri_max_x = std::max({a.x, b.x, c.x});
      const float tri_min_y = std::min({a.y, b.y, c.y});
      const float tri_max_y = std::max({a.y, b.y, c.y});
      if (tri_max_x < domain.origin.x || tri_min_x > domain.origin.x + domain.span.x ||
          tri_max_y < domain.origin.y || tri_min_y > domain.origin.y + domain.span.y) {
        continue;
      }
      const int x0 =
          std::max(0, static_cast<int>(std::floor((tri_min_x - domain.origin.x) / dx - 0.5F)));
      const int x1 =
          std::min(static_cast<int>(dim_xy) - 1,
                   static_cast<int>(std::ceil((tri_max_x - domain.origin.x) / dx - 0.5F)));
      const int y0 =
          std::max(0, static_cast<int>(std::floor((tri_min_y - domain.origin.y) / dy - 0.5F)));
      const int y1 =
          std::min(static_cast<int>(dim_xy) - 1,
                   static_cast<int>(std::ceil((tri_max_y - domain.origin.y) / dy - 0.5F)));
      if (std::abs(area2) > 1e-6F) {
        const float inv_area = 1.0F / area2;
        for (int iy = y0; iy <= y1; ++iy) {
          const float wy = domain.origin.y + (static_cast<float>(iy) + 0.5F) * dy;
          for (int ix = x0; ix <= x1; ++ix) {
            const float wx = domain.origin.x + (static_cast<float>(ix) + 0.5F) * dx;
            const float u = ((wx - a.x) * ac.y - (wy - a.y) * ac.x) * inv_area;
            const float v = (ab.x * (wy - a.y) - ab.y * (wx - a.x)) * inv_area;
            if (u < -1e-4F || v < -1e-4F || u + v > 1.0001F) {
              continue;
            }
            const float wz = a.z + u * ab.z + v * ac.z;
            const std::size_t idx =
                static_cast<std::size_t>(iy) * dim_xy + static_cast<std::size_t>(ix);
            if (wz > surface_z[idx]) {
              surface_z[idx] = wz;
            }
            cell_bluff[idx] = std::max(cell_bluff[idx], bluff);
          }
        }
      } else {
        const float z_lo = std::min({a.z, b.z, c.z});
        const float z_hi = std::max({a.z, b.z, c.z});
        const int iz0 = std::max(0, static_cast<int>(std::floor((z_lo - domain.origin.z) / dz)));
        const int iz1 = std::min(static_cast<int>(dim_z) - 1,
                                 static_cast<int>(std::ceil((z_hi - domain.origin.z) / dz)));
        for (int iy = y0; iy <= y1; ++iy) {
          for (int ix = x0; ix <= x1; ++ix) {
            const std::size_t idx =
                static_cast<std::size_t>(iy) * dim_xy + static_cast<std::size_t>(ix);
            surface_z[idx] = std::max(surface_z[idx], z_hi);
            for (int iz = iz0; iz <= iz1; ++iz) {
              auto& voxel = voxels[static_cast<std::size_t>(iz) * cells_xy + idx];
              voxel = std::max(voxel, bluff);
            }
          }
        }
      }
    }
  }

  for (std::size_t idx = 0; idx < cells_xy; ++idx) {
    const std::uint8_t bluff = cell_bluff[idx];
    if (bluff == 0U) {
      continue;
    }
    const int top_iz =
        std::min(static_cast<int>(dim_z) - 1,
                 static_cast<int>(std::floor((surface_z[idx] - domain.origin.z) / dz)));
    for (int iz = 0; iz <= top_iz; ++iz) {
      auto& voxel = voxels[static_cast<std::size_t>(iz) * cells_xy + idx];
      voxel = std::max(voxel, bluff);
    }
  }

  // Over lakes, the aerodynamic surface for the log-law wind profile is the water level,
  // never the submerged lakebed (keeps water-surface wind height exact at zAgl = 0.3 m).
  for (const auto& lake : frame.snapshot.lakes) {
    const float r2 = lake.radius * lake.radius;
    const int x0 = std::max(
        0, static_cast<int>(std::floor((lake.center.x - lake.radius - domain.origin.x) / dx)));
    const int x1 =
        std::min(static_cast<int>(dim_xy) - 1,
                 static_cast<int>(std::ceil((lake.center.x + lake.radius - domain.origin.x) / dx)));
    const int y0 = std::max(
        0, static_cast<int>(std::floor((lake.center.y - lake.radius - domain.origin.y) / dy)));
    const int y1 =
        std::min(static_cast<int>(dim_xy) - 1,
                 static_cast<int>(std::ceil((lake.center.y + lake.radius - domain.origin.y) / dy)));
    for (int iy = y0; iy <= y1; ++iy) {
      const float wy = domain.origin.y + (static_cast<float>(iy) + 0.5F) * dy;
      const float dy_l = wy - lake.center.y;
      for (int ix = x0; ix <= x1; ++ix) {
        const float wx = domain.origin.x + (static_cast<float>(ix) + 0.5F) * dx;
        const float dx_l = wx - lake.center.x;
        if (dx_l * dx_l + dy_l * dy_l <= r2) {
          auto& z = surface_z[static_cast<std::size_t>(iy) * dim_xy + static_cast<std::size_t>(ix)];
          z = std::max(z, lake.center.z);
        }
      }
    }
  }

  // Discrete rock / boulder_01 placements.
  for (const auto& item : frame.snapshot.placements) {
    if (item.prefab == "rock") {
      const auto pts = placement::rock_points(item.position);
      Vec3 rmin = pts.front(), rmax = pts.front();
      for (const auto& p : pts) {
        rmin = {std::min(rmin.x, p.x), std::min(rmin.y, p.y), std::min(rmin.z, p.z)};
        rmax = {std::max(rmax.x, p.x), std::max(rmax.y, p.y), std::max(rmax.z, p.z)};
      }
      const Vec3 ctr{0.5F * (rmin.x + rmax.x), 0.5F * (rmin.y + rmax.y), 0.5F * (rmin.z + rmax.z)};
      raster_ellipsoid(voxels, domain, ctr, 0.25F * ((rmax.x - rmin.x) + (rmax.y - rmin.y)),
                       0.5F * (rmax.z - rmin.z));
    } else if (item.prefab == "boulder_01") {
      if (boulder) {
        const auto half = (boulder->high - boulder->low) * 0.5F;
        const auto ctr = item.position + boulder->low + half;
        raster_ellipsoid(voxels, domain, ctr, 0.5F * (half.x + half.y), half.z);
      } else {
        const Vec3 ctr{item.position.x - 0.11F, item.position.y + 0.03F, item.position.z + 0.43F};
        raster_ellipsoid(voxels, domain, ctr, 0.78F, 0.50F);
      }
    }
  }

  // Exact convex RockProxy hulls for 4K river rocks & cliffs (keeps arches open underneath).
  for (const auto& item : frame.river_rocks) {
    if (item.layer < rocks.size()) {
      raster_rock_proxy(voxels, domain, item, rocks[item.layer].proxy);
    }
  }
  for (const auto& item : frame.cliffs) {
    if (item.layer < rocks.size()) {
      raster_rock_proxy(voxels, domain, item, rocks[item.layer].proxy);
    }
  }

  volume.create(VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                {dim_xy, dim_xy}, VK_SAMPLE_COUNT_1_BIT, 1, 1, dim_z);
  ground.create(VK_FORMAT_R32_SFLOAT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                {dim_xy, dim_xy});
  transfer = std::make_unique<Buffer>(volume.gpu);
  transfer->create(voxel_bytes + ground_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   Buffer::Memory::upload);
  transfer->upload(std::as_bytes(std::span(voxels)), 0);
  transfer->upload(std::as_bytes(std::span(surface_z)), voxel_bytes);
}

void WindObstacles::upload(VkCommandBuffer cmd) {
  if (!transfer) {
    return;
  }
  constexpr VkDeviceSize voxel_bytes = VkDeviceSize{dim_xy} * dim_xy * dim_z;
  VkBufferImageCopy vol_copy{};
  vol_copy.bufferOffset = 0;
  vol_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  vol_copy.imageExtent = {dim_xy, dim_xy, dim_z};
  volume.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  vkCmdCopyBufferToImage(cmd, transfer->handle, volume.handle, volume.layout, 1, &vol_copy);
  volume.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

  VkBufferImageCopy gnd_copy{};
  gnd_copy.bufferOffset = voxel_bytes;
  gnd_copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  gnd_copy.imageExtent = {dim_xy, dim_xy, 1};
  ground.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  vkCmdCopyBufferToImage(cmd, transfer->handle, ground.handle, ground.layout, 1, &gnd_copy);
  ground.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void pack_wind_schedule(const Frame& frame, const WindVolumeDomain& domain, const Buffer& target,
                        bool ground_pack) {
  nature::WindField field;
  if (frame.terrain.wind && !placement::wind_at(field, frame.motion_tick)) {
    fail(3, "WIND_FIELD", "Invalid wind schedule");
  }
  const auto& profile = field.profile();
  const auto gusts = field.gusts();
  const auto probe_count = std::min(frame.wind_probes.size(), WindObstacles::max_probes);
  const std::uint32_t flags = (frame.terrain.wind ? 1U : 0U) |
                              (frame.terrain.wind_shelter ? 2U : 0U) | (ground_pack ? 4U : 0U) |
                              (static_cast<std::uint32_t>(gusts.size()) << 8U) |
                              (static_cast<std::uint32_t>(probe_count) << 16U);

  std::array<std::array<float, 4>, WindObstacles::schedule_rows> rows{};
  const double seconds = static_cast<double>(field.tick()) * nature::step_s;
  const double log_ref = std::log1p(profile.reference_height_m / profile.roughness_m);
  const double inv_log_ref = log_ref > 1e-9 ? 1.0 / log_ref : 0.0;
  const auto canopy_sample = field.sample({-128.0, -128.0, 0.3});
  if (!canopy_sample) {
    fail(3, "WIND_FIELD", "Invalid canopy mean wind sample");
  }
  const auto canopy_mean = canopy_sample.value;

  rows[0] = {domain.origin.x, domain.origin.y, domain.origin.z, static_cast<float>(seconds)};
  rows[1] = {1.0F / std::max(1e-4F, domain.span.x), 1.0F / std::max(1e-4F, domain.span.y),
             1.0F / std::max(1e-4F, domain.span.z), std::bit_cast<float>(flags)};
  rows[2] = {
      static_cast<float>(profile.reference_m_s.x), static_cast<float>(profile.reference_m_s.y),
      static_cast<float>(profile.reference_height_m), static_cast<float>(profile.roughness_m)};
  rows[3] = {static_cast<float>(profile.front.anchor_m.x),
             static_cast<float>(profile.front.anchor_m.y),
             static_cast<float>(profile.front.delay_s_per_m.x),
             static_cast<float>(profile.front.delay_s_per_m.y)};
  rows[4] = {static_cast<float>(profile.front.start_s),
             static_cast<float>(profile.front.duration_s),
             static_cast<float>(profile.front.turn_rad), static_cast<float>(inv_log_ref)};
  rows[5] = {static_cast<float>(canopy_mean.x), static_cast<float>(canopy_mean.y), domain.span.x,
             domain.span.y};

  for (std::size_t i = 0; i < gusts.size(); ++i) {
    const auto& g = gusts[i];
    rows[6 + 3 * i] = {static_cast<float>(g.center_m.x), static_cast<float>(g.center_m.y),
                       static_cast<float>(g.center_m.z), static_cast<float>(g.radius_m)};
    rows[7 + 3 * i] = {static_cast<float>(g.drift_m_s.x), static_cast<float>(g.drift_m_s.y),
                       static_cast<float>(g.drift_m_s.z), static_cast<float>(g.start_s)};
    rows[8 + 3 * i] = {static_cast<float>(g.added_m_s.x), static_cast<float>(g.added_m_s.y),
                       static_cast<float>(g.added_m_s.z), static_cast<float>(g.duration_s)};
  }
  for (std::size_t i = 0; i < probe_count; ++i) {
    const auto p = frame.wind_probes[i];
    rows[54 + i] = {p.x, p.y, p.z, 0.0F};
  }
  target.upload(std::as_bytes(std::span(rows)));
}

} // namespace wind::render::detail
