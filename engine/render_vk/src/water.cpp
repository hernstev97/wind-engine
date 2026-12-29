#include "cliffs.hpp"
#include "error.hpp"
#include "scene_pass.hpp"
#include "sph.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/overwash.hpp>
#include <wind/placement/grass_field.hpp>

namespace wind::render::detail {
namespace {
// World-space samples over the 64 m meadow, plus one prevailing-wind/time row.
constexpr std::size_t edge = 17;
using Flow = std::array<std::array<float, 4>, edge * edge + 1>;

VkRenderingAttachmentInfo resolved(const Image& output, const Image& multisampled,
                                   VkResolveModeFlagBits mode) {
  if (!multisampled.handle) {
    return attachment(output);
  }
  auto config = attachment(multisampled);
  config.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  config.resolveMode = mode;
  config.resolveImageLayout = output.layout;
  config.resolveImageView = output.view;
  return config;
}

void copy_opaque(Image& from, Image& to) {
  const auto layout = from.layout;
  from.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  to.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkImageCopy copy{};
  copy.srcSubresource = copy.dstSubresource = {from.aspect, 0, 0, 1};
  copy.extent = {from.dimensions.width, from.dimensions.height, 1};
  vkCmdCopyImage(from.gpu.cmd(), from.handle, from.layout, to.handle, to.layout, 1, &copy);
  from.transition(layout);
}
} // namespace

ScenePass::Water::Water(Device& device, VkExtent2D size)
    : air(device, {768, 768}), direct(device), indirect(device), depth(device), ids(device),
      wind(device), samples(device) {
  constexpr VkImageUsageFlags sampled =
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  direct.create(hdr, sampled | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, size);
  indirect.create(hdr, sampled | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, size);
  depth.create(depth_format,
               sampled | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
               size);
  wind.create(sizeof(Flow) + VkDeviceSize{16} * (1 + 2 * 256 + 3 + 1),
              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Memory::upload);
  // One persistent row after the grid, droplets and local lake triangle.
  const std::array<float, 4> optics{mirror_scale, 0, 0, 0};
  wind.upload(std::as_bytes(std::span(optics)), wind.size_bytes - sizeof(optics));
}

void ScenePass::Water::update(std::uint64_t tick, bool windy) const {
  nature::WindField field;
  if (windy && !placement::wind_at(field, tick)) {
    fail(3, "WATER_WIND", "Invalid wind schedule");
  }
  Flow flow{};
  // Outside every gust, at the same height as the local samples.
  const auto mean = field.sample({-128, -128, .3}).value;
  flow[0] = {static_cast<float>(mean.x), static_cast<float>(mean.y),
             static_cast<float>(static_cast<double>(tick) * nature::step_s), mirror_scale};
  for (std::size_t y = 0; y < edge; ++y) {
    for (std::size_t x = 0; x < edge; ++x) {
      const auto v =
          field.sample({4 * static_cast<double>(x) - 32, 4 * static_cast<double>(y) - 32, .3})
              .value;
      flow[1 + x + edge * y] = {static_cast<float>(v.x), static_cast<float>(v.y), 0, 0};
    }
  }
  wind.upload(std::as_bytes(std::span(flow)));
}

// Only the clipped triangles define wet XY coverage. A radius or the first
// pond's datum would submerge dry islands and cameras beside other levels.
std::optional<float> ScenePass::Water::lake_at_eye(const Frame& frame) const {
  const auto eye = frame.camera.eye;
  if (eye.x < low.x || eye.x > high.x || eye.y < low.y || eye.y > high.y) {
    return {};
  }
  for (const auto& chunk : frame.snapshot.chunks) {
    for (const auto& face : chunk->water) {
      const auto a = face[0].position;
      const auto ab = face[1].position - a;
      const auto ac = face[2].position - a;
      const auto ap = eye - a;
      const float area = cross(ab, ac).z;
      if (area == 0.F) {
        continue;
      }
      const float b = cross(ap, ac).z / area, c = cross(ab, ap).z / area;
      if (b < -1e-6F || c < -1e-6F || b + c > 1.000001F) {
        continue;
      }
      // The GPU interpolates the same three displaced vertex heights as
      // rasterization, even when the wave grid is finer than the lake mesh.
      std::array<std::array<float, 4>, 3> vertices{};
      for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto& v = face[i];
        vertices[i] = {v.position.x, v.position.y, v.position.z, v.depth_m};
      }
      wind.upload(std::as_bytes(std::span(vertices)), sizeof(Flow) + 513 * sizeof(vertices[0]));
      return a.z;
    }
  }
  return {};
}

void ScenePass::Water::upload_field(const nature::OverwashView& state, Mesh& mesh) {
  auto& image = mesh.field->image;
  auto& src = *mesh.field->transfer;
  auto& device = src.gpu;
  // Metadata is full precision, including both words of the tick. The two
  // modes are exclusive, so reuse the flight-local wind storage.
  const float datum = static_cast<float>(state.datum_m);
  const std::array<float, 4> mapping{mesh.grid.x, mesh.grid.y, mesh.grid.z, datum};
  const std::array<std::uint32_t, 4> stamp{static_cast<std::uint32_t>(state.tick),
                                           static_cast<std::uint32_t>(state.tick >> 32U),
                                           state.revision, 0};
  wind.upload(std::as_bytes(std::span(mapping)));
  wind.upload(std::as_bytes(std::span(stamp)), sizeof(mapping));
  low.z = std::numeric_limits<float>::max();
  high.z = -low.z;
  using Texel = std::array<_Float16, 4>;
  static_assert(sizeof(Texel) == 8);
  auto* dst = static_cast<std::byte*>(src.mapped);
  for (const auto& c : state.cells) {
    const Texel texel{static_cast<_Float16>(c.bed),
                      static_cast<_Float16>(c.depth >= nature::film_m ? c.depth : 0),
                      static_cast<_Float16>(c.last_wetted_height),
                      static_cast<_Float16>(c.wetness_decay)};
    std::memcpy(dst, &texel, sizeof(texel));
    dst += sizeof(texel);
    const float z = datum + static_cast<float>(texel[0]) +
                    (texel[1] > 0 ? static_cast<float>(texel[1]) : -.01F);
    low.z = std::min(low.z, z);
    high.z = std::max(high.z, z);
  }
  check(vmaFlushAllocation(device.allocator, src.allocation, 0, src.size_bytes), "Flush overwash");
  const auto half = (high - low) * .5F;
  const std::array sphere{low.x + half.x, low.y + half.y, low.z + half.z,
                          std::sqrt(dot(half, half)) + .001F};
  mesh.bounds.upload(std::as_bytes(std::span(sphere)), mesh.caster_draws * sizeof(Draw));
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {image.dimensions.width, image.dimensions.height, 1};
  image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  vkCmdCopyBufferToImage(device.cmd(), src.handle, image.handle, image.layout, 1, &copy);
  image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void ScenePass::Water::upload_waves(const Frame& frame, Mesh& mesh) {
  const auto lake = frame.waves->read();
  const auto& g = lake.grid;
  using Row = std::array<float, 4>;
  std::array<Row, 513> rows;
  rows[0] = {static_cast<float>(g.origin_m.x), static_cast<float>(g.origin_m.y),
             static_cast<float>(g.cell_m), static_cast<float>(g.level_m)};
  if (frame.spray) {
    for (const auto& d : lake.droplets) {
      if (d.remaining_s <= 0) {
        continue;
      }
      const auto& p = d.position_m;
      const auto& v = d.velocity_m_s;
      rows[1 + 2 * airborne] = {static_cast<float>(p.x), static_cast<float>(p.y),
                                static_cast<float>(p.z), 0};
      rows[2 + 2 * airborne] = {static_cast<float>(v.x), static_cast<float>(v.y),
                                static_cast<float>(v.z), 0};
      ++airborne;
    }
  }
  wind.upload(std::as_bytes(std::span(rows).first(1 + 2 * airborne)), sizeof(Flow));
  if (!mesh.waves) {
    return;
  }
  auto& src = *mesh.waves->transfer;
  auto& image = mesh.waves->image;
  auto* dst = static_cast<float*>(src.mapped);
  std::ranges::transform(lake.height_m, dst, [](double h) { return static_cast<float>(h); });
  check(vmaFlushAllocation(src.gpu.allocator, src.allocation, 0, src.size_bytes), "Flush waves");
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {image.dimensions.width, image.dimensions.height, 1};
  image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  vkCmdCopyBufferToImage(src.gpu.cmd(), src.handle, image.handle, image.layout, 1, &copy);
  image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void ScenePass::Water::probe() {
  const auto size = depth.dimensions;
  if (!ids.handle) {
    ids.create(VK_FORMAT_R32_UINT,
               VkImageUsageFlags{VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT} |
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
               size);
  }
  if (!samples.handle) {
    samples.create(VkDeviceSize{size.width} * size.height * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                   Buffer::Memory::readback);
  }
}

void ScenePass::Water::readback() const {
  depth.copy_to(samples, 0);
  ids.copy_to(samples, samples.size_bytes / 2);
  buffer_barrier(depth.gpu.cmd(), samples, VK_PIPELINE_STAGE_2_COPY_BIT,
                 VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_HOST_READ_BIT);
}

void ScenePass::Water::unpack(Readback& output) const {
  samples.invalidate();
  const auto bytes = samples.size_bytes / 2;
  output.opaque_ids.resize(output.ids.size());
  output.opaque_depth_m.resize(output.ids.size());
  output.water_optics.resize(output.ids.size());
  std::memcpy(output.opaque_depth_m.data(), samples.mapped, bytes);
  std::memcpy(output.opaque_ids.data(), static_cast<const std::byte*>(samples.mapped) + bytes,
              bytes);
  for (auto& z : output.opaque_depth_m) {
    z = z == 1.0F ? 0.0F
                  : near_m * output.far_clip / (output.far_clip - z * (output.far_clip - near_m));
  }
  for (auto& id : output.opaque_ids) {
    if ((id & 0xE0000000U) == 0x20000000U) {
      id = grass_id;
    } else if ((id & 0x40000000U) == 0) {
      id &= 0xffU;
    }
  }
}

void ScenePass::Water::bound(std::span<const Vertex> surface) {
  low = high = surface.front().position;
  for (const auto& vertex : surface) {
    const auto p = vertex.position;
    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
  }
}

VkRect2D ScenePass::Water::footprint(const View& view, bool reflected) const {
  const auto size = depth.dimensions;
  const auto w = reflected ? std::max(1U, size.width / 2) : size.width;
  const auto h = reflected ? std::max(1U, size.height / 2) : size.height;
  float left = 1, right = 0, top = 1, bottom = 0;
  for (const auto x : {low.x, high.x}) {
    for (const auto y : {low.y, high.y}) {
      for (const auto z : {low.z, high.z}) {
        const auto d = Vec3{x, y, z} - view.eye;
        const float distance = dot(d, view.forward);
        // Perspective extrema lie at the corners unless the box crosses the eye plane.
        if (distance <= view.near_clip) {
          return {{}, {w, h}};
        }
        const float scale = (reflected ? mirror_scale : 1.F) * .5F / distance;
        const auto u = .5F + dot(d, view.right) * scale * view.scale_x;
        const auto v = .5F - dot(d, view.up) * scale * view.scale_y;
        left = std::min(left, u);
        right = std::max(right, u);
        top = std::min(top, v);
        bottom = std::max(bottom, v);
      }
    }
  }
  // Cover pixel centers, the entire four-tap footprint and the shader's
  // maximum 14 px displacement or 0.063/0.126 reflected UV displacement.
  const auto span = [reflected](float a, float b, std::uint32_t count, float tilt) {
    const auto n = static_cast<float>(count);
    const auto pad = reflected ? n * tilt * mirror_scale + 2.F : 16.F;
    const auto begin = static_cast<std::int32_t>(std::clamp(a * n - pad, 0.F, n - 1));
    const auto end = static_cast<std::int32_t>(std::clamp(b * n + pad + 1, 1.F, n));
    return std::pair{begin, static_cast<std::uint32_t>(end - begin)};
  };
  const auto [x, width] = span(left, right, w, .063F);
  const auto [y, height] = span(top, bottom, h, .126F);
  return {{x, y}, {width, height}};
}

void ScenePass::snapshot(VkRect2D area) {
  auto& water_ = frames_[gpu.index].water;
  // A resolve-only rendering instance can cover just the lake and filter halo.
  // STORE retains the multisampled scene for the final per-sample depth test.
  ImageTransitions targets_ready;
  const auto load = [&](Image& ms, Image& target, VkResolveModeFlagBits mode) {
    targets_ready.add(ms, ms.layout);
    targets_ready.add(target, ms.layout);
    auto attachment_info = resolved(target, ms, mode);
    attachment_info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    return attachment_info;
  };
  std::array targets{load(msaa_colors_[0], water_->direct, VK_RESOLVE_MODE_AVERAGE_BIT),
                     load(msaa_colors_[5], water_->indirect, VK_RESOLVE_MODE_AVERAGE_BIT),
                     VkRenderingAttachmentInfo{}};
  if (capture_water_) {
    targets[2] = load(msaa_colors_[1], water_->ids, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT);
  }
  const auto z = load(msaa_depth_, water_->depth, VK_RESOLVE_MODE_MIN_BIT);
  targets_ready.issue(gpu.cmd());
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea = capture_water_ ? VkRect2D{{}, extent} : area;
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = capture_water_ ? 3 : 2;
  rendering.pColorAttachments = targets.data();
  rendering.pDepthAttachment = &z;
  vkCmdBeginRendering(gpu.cmd(), &rendering);
  vkCmdEndRendering(gpu.cmd());
}

void ScenePass::render_scene(const View& view, bool capture, bool gtao) {
  auto& mesh_ = frames_[gpu.index].mesh;
  auto& depth = frames_[gpu.index].depth;
  auto& water_ = frames_[gpu.index].water;
  const bool msaa = samples_ != VK_SAMPLE_COUNT_1_BIT;
  // A local grid can cover the entire image. Resolve these three planes
  // on the opaque store, avoiding a second full multisample load/store.
  const bool inline_resolve = msaa && mesh_->field && !capture_water_;
  if (inline_resolve) {
    water_->direct.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    water_->indirect.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    water_->depth.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  }
  const auto begin = [&](bool opaque, bool resume = false) {
    std::array<VkRenderingAttachmentInfo, formats.size()> targets{};
    const auto target = [&](Image& single, Image& multi, VkResolveModeFlagBits mode) {
      auto config = water_ && opaque && msaa ? attachment(multi) : resolved(single, multi, mode);
      if (!opaque || resume) {
        config.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      }
      return config;
    };
    for (std::size_t i = 0; i < targets.size(); ++i) {
      const auto mode = i == 1 ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_AVERAGE_BIT;
      targets[i] = target(colors[i], msaa_colors_[i], mode);
      if (!capture && ((i == 1 && !(view.terrain_flags & (1U << 27U)) && !history_.valid &&
                        !(view.features & 32768U) && !(view.shadows & 4U)) ||
                       (i == 4 && !gtao))) {
        targets[i].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        targets[i].resolveMode = VK_RESOLVE_MODE_NONE;
        targets[i].resolveImageView = VK_NULL_HANDLE;
        if (!opaque) {
          targets[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        }
      }
    }
    auto z = target(depth, msaa_depth_, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT);
    if (opaque && inline_resolve) {
      targets[0] = resolved(water_->direct, msaa_colors_[0], VK_RESOLVE_MODE_AVERAGE_BIT);
      targets[5] = resolved(water_->indirect, msaa_colors_[5], VK_RESOLVE_MODE_AVERAGE_BIT);
      z = resolved(water_->depth, msaa_depth_, VK_RESOLVE_MODE_MIN_BIT);
      targets[0].storeOp = targets[5].storeOp = z.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = targets.size();
    rendering.pColorAttachments = targets.data();
    rendering.pDepthAttachment = &z;
    vkCmdBeginRendering(gpu.cmd(), &rendering);
    vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS,
                      opaque ? shade_ : (mesh_->field ? water_pipeline_ : lake_pipeline_));
    vkCmdSetDepthCompareOp(gpu.cmd(), VK_COMPARE_OP_LESS);
  };
  begin(true);
  if (view.terrain_flags & 1048576U) {
    // Occlude the bed and rear faces of overlapping scans before
    // sampling the 4K material layers and vertical wetting history.
    vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, river_depth_);
    vkCmdDrawIndexedIndirect(gpu.cmd(), mesh_->commands.handle, 0, mesh_->caster_draws,
                             sizeof(VkDrawIndexedIndirectCommand));
    vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, shade_);
    vkCmdSetDepthCompareOp(gpu.cmd(), VK_COMPARE_OP_EQUAL);
  }
  vkCmdDrawIndexedIndirect(gpu.cmd(), mesh_->commands.handle, 0, mesh_->caster_draws,
                           sizeof(VkDrawIndexedIndirectCommand));
  vkCmdSetDepthCompareOp(gpu.cmd(), VK_COMPARE_OP_LESS);
  if (mesh_->cliffs) {
    auto& cliffs = *mesh_->cliffs;
    cliffs.draw(layout_, cliff_, mesh_->vertices, mesh_->index_offset, false);
    if (cliffs.two_pass()) {
      vkCmdEndRendering(gpu.cmd());
      depth.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      cliffs.recover(view, layout_, reduce_, recover_);
      ImageTransitions resume;
      resume.add(depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
      for (auto& color : colors) {
        resume.add(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
      }
      resume.issue(gpu.cmd());
      begin(true, true);
      cliffs.draw(layout_, cliff_, mesh_->vertices, mesh_->index_offset, false, 1);
    }
  }
  if (mesh_->grass) {
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 12);
    mesh_->grass->draw(grass_draw_);
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 13);
  }
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 4);
  if (!water_) {
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 8);
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 9);
    vkCmdEndRendering(gpu.cmd());
    return;
  }

  // The extra store, snapshot, barriers and water draw are inside 4..9.
  vkCmdEndRendering(gpu.cmd());
  ImageTransitions ready;
  if (msaa) {
    if (!inline_resolve) {
      snapshot(water_->footprint(view, false));
    }
    for (auto& color : msaa_colors_) {
      ready.add(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    ready.add(msaa_depth_, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  } else {
    copy_opaque(colors[0], water_->direct);
    copy_opaque(colors[5], water_->indirect);
    copy_opaque(depth, water_->depth);
    if (capture_water_) {
      copy_opaque(colors[1], water_->ids);
    }
    for (auto& color : colors) {
      ready.add(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
  }
  ready.add(water_->direct, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ready.add(water_->indirect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ready.add(water_->depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  ready.issue(gpu.cmd());
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 8);
  begin(false);
  if (mesh_->field) {
    const auto area = water_->footprint(view, false);
    vkCmdSetScissor(gpu.cmd(), 0, 1, &area);
  }
  vkCmdDrawIndexedIndirect(
      gpu.cmd(), mesh_->commands.handle, sizeof(VkDrawIndexedIndirectCommand) * mesh_->caster_draws,
      mesh_->draw_count - mesh_->caster_draws, sizeof(VkDrawIndexedIndirectCommand));
  if (mesh_->sph && mesh_->sph->bands()) {
    const VkRect2D full{{}, extent};
    vkCmdSetScissor(gpu.cmd(), 0, 1, &full);
    vkCmdDrawIndirect(gpu.cmd(), mesh_->sph->bands(), 0, 1, sizeof(VkDrawIndirectCommand));
  }
  if (water_->airborne) {
    const VkRect2D full{{}, extent};
    vkCmdSetScissor(gpu.cmd(), 0, 1, &full);
    vkCmdDraw(gpu.cmd(), 6, water_->airborne, mesh_->spray_first, 0);
  }
  const bool spray = (view.terrain_flags & (1U << 27U)) != 0;
  if (spray) {
    vkCmdEndRendering(gpu.cmd());
    // Reuse two outputs before composition. The single-sample depth is
    // the same sample as the ID resolve, including at a rock silhouette.
    ImageTransitions overlay;
    overlay.add(radiance, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    overlay.add(lighting, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    overlay.add(depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    overlay.issue(gpu.cmd());
    std::array targets{attachment(radiance), attachment(lighting)};
    auto z = attachment(depth);
    z.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = targets.size();
    rendering.pColorAttachments = targets.data();
    rendering.pDepthAttachment = &z;
    vkCmdBeginRendering(gpu.cmd(), &rendering);
    vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, mist_pipeline_);
    vkCmdDrawIndirect(gpu.cmd(), mesh_->sph->bands(), sizeof(VkDrawIndirectCommand), 1,
                      sizeof(VkDrawIndirectCommand));
  }
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 9);
  vkCmdEndRendering(gpu.cmd());
  if (capture && spray) {
    lighting.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    lighting.copy_to(staging, 13 * plane_bytes);
  }
}
} // namespace wind::render::detail
