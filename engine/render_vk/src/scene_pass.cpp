#include "scene_pass.hpp"

#include "error.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace wind::render::detail {
namespace {
constexpr VkDeviceSize plane_bytes = pixels * sizeof(std::uint32_t);
constexpr VkDeviceSize staging_bytes = (formats.size() + 1) * plane_bytes;

VkRenderingAttachmentInfo attachment(const Image& image) {
  auto config = info<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
  config.imageView = image.view;
  config.imageLayout = image.layout;
  config.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  config.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  if (image.aspect == VK_IMAGE_ASPECT_DEPTH_BIT) {
    config.clearValue.depthStencil.depth = 1.0F;
  }
  return config;
}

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

bool supports_msaa(VkPhysicalDevice device) {
  auto resolve = info<VkPhysicalDeviceDepthStencilResolveProperties>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES);
  auto properties =
      info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
  properties.pNext = &resolve;
  vkGetPhysicalDeviceProperties2(device, &properties);
  if ((resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) == 0) {
    return false;
  }
  for (const auto format : {rgba8, VK_FORMAT_R32_UINT, depth_format}) {
    VkImageFormatProperties limits{};
    const auto usage = format == depth_format ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                              : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const auto result = vkGetPhysicalDeviceImageFormatProperties(
        device, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &limits);
    if (result == VK_ERROR_FORMAT_NOT_SUPPORTED) {
      return false;
    }
    check(result, "Query multisample support");
    if ((limits.sampleCounts & VK_SAMPLE_COUNT_4_BIT) == 0) {
      return false;
    }
  }
  return true;
}

template <class T>
void upload_buffer(Buffer& buffer, const std::vector<T>& data, VkBufferUsageFlags usage) {
  const auto bytes = std::as_bytes(std::span(data));
  buffer.create(bytes.size(), usage, Buffer::Memory::upload);
  buffer.upload(bytes);
}

template <class T>
void read_plane(const Buffer& buffer, std::size_t index, std::vector<T>& result) {
  static_assert(sizeof(T) == sizeof(std::uint32_t));
  result.resize(pixels);
  std::memcpy(result.data(), static_cast<const std::byte*>(buffer.mapped) + index * plane_bytes,
              plane_bytes);
}
} // namespace

ScenePass::ScenePass(Device& device)
    : gpu(device), colors{Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu)}, depth(gpu),
      shadow(gpu), staging(gpu),
      msaa_colors_{Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu)}, msaa_depth_(gpu) {}

ScenePass::~ScenePass() {
  for (auto pipeline : {shade_, sun_, cull_}) {
    if (pipeline) {
      vkDestroyPipeline(gpu.handle, pipeline, nullptr);
    }
  }
  if (layout_) {
    vkDestroyPipelineLayout(gpu.handle, layout_, nullptr);
  }
  if (pool_) {
    vkDestroyDescriptorPool(gpu.handle, pool_, nullptr);
  }
  if (bindings_) {
    vkDestroyDescriptorSetLayout(gpu.handle, bindings_, nullptr);
  }
  if (sampler_) {
    vkDestroySampler(gpu.handle, sampler_, nullptr);
  }
}

void ScenePass::init() {
  for (std::size_t i = 0; i < formats.size(); ++i) {
    colors[i].create(formats[i],
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  }
  depth.create(depth_format,
               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
               extent);
  shadow.create(depth_format,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                shadow_extent);
  if (supports_msaa(gpu.physical)) {
    samples_ = VK_SAMPLE_COUNT_4_BIT;
    for (std::size_t i = 0; i < formats.size(); ++i) {
      msaa_colors_[i].create(formats[i], VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent, samples_);
    }
    msaa_depth_.create(depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent, samples_);
  }
  gpu.metrics.samples = static_cast<std::uint32_t>(samples_);
  create_descriptors();
  pipelines();
}

void ScenePass::prepare(const Frame& frame, bool capture) {
  if (capture && !staging.handle) {
    staging.create(staging_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
  }
  if (mesh_ && mesh_->hash == frame.snapshot.world_hash) {
    return;
  }
  // The old resources stay valid until all allocations and uploads succeed.
  const auto scene = geometry(frame.snapshot);
  if (scene.draws.empty() || scene.draws.size() > gpu.properties.limits.maxDrawIndirectCount ||
      scene.vertices.empty()) {
    fail(3, "DRAW_LIMIT", "Invalid number of draw commands or vertices");
  }
  auto next = std::make_unique<Mesh>(gpu);
  next->hash = frame.snapshot.world_hash;
  next->draw_count = static_cast<std::uint32_t>(scene.draws.size());
  next->vertex_count = static_cast<std::uint32_t>(scene.vertices.size());
  upload_buffer(next->vertices, scene.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  upload_buffer(next->bounds, scene.draws, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  next->commands.create(scene.draws.size() * sizeof(VkDrawIndirectCommand),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                        Buffer::Memory::readback);
  bind_mesh(*next);
  mesh_ = std::move(next);
}

void ScenePass::render_depth() const {
  const auto target = attachment(shadow);
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea.extent = shadow_extent;
  rendering.layerCount = 1;
  rendering.pDepthAttachment = &target;
  vkCmdBeginRendering(gpu.cmd, &rendering);
  vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sun_);
  // Camera-frustum culling would discard off-screen casters.
  vkCmdDraw(gpu.cmd, mesh_->vertex_count, 1, 0, 0);
  vkCmdEndRendering(gpu.cmd);
}

void ScenePass::render_scene() const {
  std::array<VkRenderingAttachmentInfo, formats.size()> targets{};
  // Never average object IDs. Depth and ID must resolve from the same spatial sample.
  for (std::size_t i = 0; i < colors.size(); ++i) {
    const auto mode = formats[i] == VK_FORMAT_R32_UINT ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT
                                                       : VK_RESOLVE_MODE_AVERAGE_BIT;
    targets[i] = resolved(colors[i], msaa_colors_[i], mode);
  }
  targets[0].clearValue.color = {{0.10F, 0.186F, 0.248F, 1.0F}};
  const auto z = resolved(depth, msaa_depth_, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT);
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea.extent = extent;
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = targets.size();
  rendering.pColorAttachments = targets.data();
  rendering.pDepthAttachment = &z;
  vkCmdBeginRendering(gpu.cmd, &rendering);
  vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade_);
  vkCmdDrawIndirect(gpu.cmd, mesh_->commands.handle, 0, mesh_->draw_count,
                    sizeof(VkDrawIndirectCommand));
  vkCmdEndRendering(gpu.cmd);
}

void ScenePass::record(const Frame& frame, bool capture) {
  const auto view = view_constants(frame, mesh_->draw_count);
  vkCmdResetQueryPool(gpu.cmd, gpu.times, 0, 2);
  vkCmdWriteTimestamp2(gpu.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, gpu.times, 0);
  vkCmdPushConstants(gpu.cmd, layout_, stages, 0, sizeof(view), &view);
  vkCmdBindPipeline(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cull_);
  vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set_, 0,
                          nullptr);
  vkCmdDispatch(gpu.cmd, (mesh_->draw_count + 63) / 64, 1, 1);
  buffer_barrier(gpu.cmd, mesh_->commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);

  constexpr VkDeviceSize offset = 0;
  vkCmdBindVertexBuffers(gpu.cmd, 0, 1, &mesh_->vertices.handle, &offset);
  vkCmdBindDescriptorSets(gpu.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0,
                          nullptr);
  if (frame.shadows) {
    shadow.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    render_depth();
  }
  shadow.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  for (auto& color : colors) {
    color.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  }
  depth.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  if (samples_ != VK_SAMPLE_COUNT_1_BIT) {
    for (auto& color : msaa_colors_) {
      color.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    msaa_depth_.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  }
  render_scene();
  vkCmdWriteTimestamp2(gpu.cmd, VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT, gpu.times, 1);

  colors.front().transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  if (capture) {
    for (std::size_t i = 0; i < colors.size(); ++i) {
      if (i != 0) {
        colors[i].transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      }
      colors[i].copy_to(staging, i * plane_bytes);
    }
    depth.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    depth.copy_to(staging, formats.size() * plane_bytes);
    buffer_barrier(gpu.cmd, staging, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
}

void ScenePass::finish(Readback* output) const {
  mesh_->commands.invalidate();
  gpu.metrics.visible_draws = 0;
  const auto* bytes = static_cast<const std::byte*>(mesh_->commands.mapped);
  for (std::uint32_t i = 0; i < mesh_->draw_count; ++i) {
    VkDrawIndirectCommand command{};
    std::memcpy(&command, bytes + i * sizeof(command), sizeof(command));
    if (command.instanceCount != 0 && command.vertexCount != 0) {
      ++gpu.metrics.visible_draws;
    }
  }
  if (!output) {
    return;
  }
  staging.invalidate();
  read_plane(staging, 0, output->rgba);
  read_plane(staging, 1, output->ids);
  read_plane(staging, 2, output->albedo_roughness);
  read_plane(staging, 3, output->normals);
  read_plane(staging, 4, output->lighting);
  read_plane(staging, 5, output->depth_m);
  // Invert the camera projection on the *actual* D32 samples. Zero is reserved for sky.
  for (auto& z : output->depth_m) {
    z = z == 1.0F ? 0.0F : near_m * far_m / (far_m - z * (far_m - near_m));
  }
}

} // namespace wind::render::detail
