#include "cliffs.hpp"

#include "error.hpp"
#include "meshlet.hpp"
#include "scene_pass.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace wind::render::detail {
namespace {
struct Placement {
  Vec3 center;
  float radius, cosine, sine, scale;
  unsigned layer;
};
struct Candidate {
  assets::Cluster cluster;
  unsigned instance, lod;
};
struct Parameters {
  View previous;
  unsigned count, cull, history, pad;
};
using Counts = std::array<unsigned, 11>;
static_assert(sizeof(Placement) == 32 && sizeof(Candidate) == 48 && sizeof(Parameters) == 144);
static_assert(sizeof(VkDrawIndexedIndirectCommand) == 20);
constexpr VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr VkBufferUsageFlags indirect = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto draw_indirect = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
constexpr auto write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
constexpr auto read = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr auto argument = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;

template <class T>
void upload(Buffer& buffer, const std::vector<T>& values, VkBufferUsageFlags usage = storage) {
  const auto bytes = std::as_bytes(std::span(values));
  buffer.create(bytes.size(), usage | storage, Buffer::Memory::upload);
  buffer.upload(bytes);
}

struct Reduction {
  VkExtent2D size;
  unsigned source, target, step;
};
template <class Operation> unsigned levels(VkExtent2D extent, Operation visit) {
  unsigned start = 0, end = 0;
  for (unsigned step = 4;; step = 2) {
    const Reduction r{extent, start, end, step};
    extent = {(extent.width + step - 1) / step, (extent.height + step - 1) / step};
    visit(r, extent);
    start = end;
    end += extent.width * extent.height;
    if (extent.width == 1 && extent.height == 1) {
      return end;
    }
  }
}

void ready(Device& gpu, const Buffer& draws, const Buffer& counts) {
  buffer_barrier(gpu.cmd(), draws, compute, write, draw_indirect, argument);
  buffer_barrier(gpu.cmd(), counts, compute, write, draw_indirect | VK_PIPELINE_STAGE_2_COPY_BIT,
                 argument | VK_ACCESS_2_TRANSFER_READ_BIT);
}
} // namespace

Cliffs::Cliffs(Device& gpu)
    : gpu_(gpu), slots_{Flight(gpu), Flight(gpu)}, vertices_(gpu), indices_(gpu), placements_(gpu),
      clusters_(gpu), pyramid_(gpu), auxiliary_(gpu), materials_(gpu) {}
Cliffs::~Cliffs() {
  if (pool_) {
    vkDestroyDescriptorPool(gpu_.handle, pool_, nullptr);
  }
}

VkDescriptorSetLayout Cliffs::bindings(Device& gpu) {
  std::array<VkDescriptorSetLayoutBinding, 8> entries{};
  for (unsigned i = 0; i < entries.size(); ++i) {
    entries[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  entries[0].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
  entries[7].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  auto spec =
      info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  spec.bindingCount = entries.size();
  spec.pBindings = entries.data();
  VkDescriptorSetLayout layout{};
  check(vkCreateDescriptorSetLayout(gpu.handle, &spec, nullptr, &layout), "Cluster layout");
  return layout;
}

bool Cliffs::matches(std::span<const RiverRock> instances) const {
  return std::ranges::equal(instances_, instances, [](auto a, auto b) {
    return a.center == b.center && a.scale == b.scale && a.yaw == b.yaw && a.layer == b.layer &&
           a.finish == b.finish;
  });
}

void Cliffs::init(std::span<const RiverRock> instances, std::span<const assets::Rock> rocks,
                  VkDescriptorSetLayout layout, VkExtent2D extent) {
  if (instances.empty() || instances.size() > 1024 || rocks.size() != 6) {
    fail(2, "INVALID_MESH", "Invalid cliff instance count or asset library");
  }
  struct Level {
    std::vector<assets::Cluster> clusters;
    unsigned first{}, count{};
  };
  std::array<std::array<Level, 3>, 6> library;
  std::vector<assets::Corner> vertices;
  std::vector<unsigned> indices;
  std::vector<Placement> placements;
  std::vector<Candidate> candidates;
  std::vector<VkDrawIndexedIndirectCommand> casters;
  struct Material {
    unsigned base, cover;
    float weight, moisture;
  };
  static_assert(sizeof(Material) == 16 && cliff_finishes.size() == 4);
  std::vector<Material> materials;
  for (unsigned layer = 0; layer < rocks.size(); ++layer) {
    // Bare stone, moss, river gravel and organic deposits. Project the
    // cover in world space so its grain is independent of instance scale.
    materials.push_back({layer, layer, 0, 0});
    materials.push_back({layer, 7, .66F, .33F});
    materials.push_back({layer, 6, .47F, .08F});
    materials.push_back({layer, 8, .52F, .25F});
  }
  upload(materials_, materials);
  for (const auto& item : instances) {
    if (item.layer >= rocks.size() || item.finish >= cliff_finishes.size() ||
        !(item.scale > 0 && item.scale <= 100) || !std::isfinite(item.yaw) ||
        !(dot(item.center, item.center) < 1e8F)) {
      fail(2, "INVALID_MESH", "Invalid cliff transform");
    }
    const auto& rock = rocks[item.layer];
    const auto c = std::cos(item.yaw), s = std::sin(item.yaw);
    auto rotate = [=](Vec3 v) { return Vec3{c * v.x - s * v.y, s * v.x + c * v.y, v.z}; };
    const auto instance = static_cast<unsigned>(placements.size());
    placements.push_back({item.center, rock.proxy.radius * item.scale, c, s, item.scale,
                          item.layer * 4 + item.finish});
    for (unsigned lod = 0; lod < 3; ++lod) {
      auto& level = library[item.layer][lod];
      if (level.clusters.empty()) {
        assets::ClusterMesh mesh;
        if (auto status = assets::build_clusters(rock.lod(lod), mesh); !status) {
          throw Failure{std::move(status)};
        }
        const auto base = static_cast<unsigned>(vertices.size());
        for (auto v : mesh.vertices) {
          v.position = v.position - rock.proxy.center;
          vertices.push_back(v);
        }
        level.first = static_cast<unsigned>(indices.size());
        level.count = static_cast<unsigned>(mesh.indices.size());
        for (auto index : mesh.indices) {
          indices.push_back(base + index);
        }
        level.clusters = std::move(mesh.clusters);
      }
      if (!lod) {
        triangles_ += level.count / 3;
      }
      if (lod == 2) {
        // Off-screen casters and mirrored objects must not inherit camera occlusion.
        casters.push_back({level.count, 1, level.first, 0, instance});
      }
      if (candidates.size() + level.clusters.size() >
          std::min(1U << 19U, gpu_.properties.limits.maxDrawIndirectCount)) {
        fail(3, "DRAW_LIMIT", "Too many cliff clusters");
      }
      for (auto cluster : level.clusters) {
        cluster.first_index += level.first;
        cluster.center = item.center + rotate(cluster.center - rock.proxy.center) * item.scale;
        cluster.radius = cluster.radius * item.scale + .0005F;
        cluster.axis = rotate(cluster.axis);
        candidates.push_back({cluster, instance, lod});
      }
    }
  }
  instances_.assign(instances.begin(), instances.end());
  count_ = static_cast<unsigned>(candidates.size());
  upload(vertices_, vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  upload(indices_, indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  upload(placements_, placements);
  upload(clusters_, candidates);
  upload(auxiliary_, casters, indirect);
  pyramid_.create(sizeof(float) * levels(extent, [](Reduction, VkExtent2D) {}), storage,
                  Buffer::Memory::local);

  auto pool = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  constexpr VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8 * Device::flight_count};
  pool.maxSets = Device::flight_count;
  pool.poolSizeCount = 1;
  pool.pPoolSizes = &size;
  check(vkCreateDescriptorPool(gpu_.handle, &pool, nullptr, &pool_), "Cluster pool");
  auto spec = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  spec.descriptorPool = pool_;
  spec.descriptorSetCount = 1;
  spec.pSetLayouts = &layout;
  for (auto& slot : slots_) {
    slot.parameters.create(sizeof(Parameters), storage, Buffer::Memory::upload);
    slot.counts.create(sizeof(Counts),
                       storage | indirect | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       Buffer::Memory::local);
    slot.host.create(sizeof(Counts), VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
    slot.draws.create(VkDeviceSize{2} * count_ * sizeof(VkDrawIndexedIndirectCommand),
                      storage | indirect, Buffer::Memory::local);
    slot.deferred.create(count_ * sizeof(unsigned), storage, Buffer::Memory::local);
    check(vkAllocateDescriptorSets(gpu_.handle, &spec, &slot.set), "Cluster descriptors");
    const std::array buffers{&placements_, &clusters_,  &slot.parameters, &pyramid_,
                             &slot.counts, &slot.draws, &slot.deferred,   &materials_};
    std::array<VkDescriptorBufferInfo, buffers.size()> infos{};
    std::array<VkWriteDescriptorSet, buffers.size()> writes{};
    for (unsigned i = 0; i < buffers.size(); ++i) {
      infos[i] = {buffers[i]->handle, 0, VK_WHOLE_SIZE};
      auto& w = writes[i];
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = slot.set;
      w.dstBinding = i;
      w.descriptorCount = 1;
      w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      w.pBufferInfo = &infos[i];
    }
    vkUpdateDescriptorSets(gpu_.handle, writes.size(), writes.data(), 0, nullptr);
  }
}

void Cliffs::classify(const View& view, const Effects& effects, VkPipelineLayout layout,
                      VkPipeline pipeline, bool single_sample) {
  auto& slot = slots_[gpu_.index];
  auto cmd = gpu_.cmd();
  // A sample-zero MSAA resolve is not conservative across the other samples.
  build_ = effects.meshlets && effects.hiz && single_sample;
  const Parameters parameters{previous_, count_, effects.meshlets,
                              build_ && previous_.image_size != 0, 0};
  slot.parameters.upload(std::as_bytes(std::span(&parameters, 1)));
  previous_ = build_ ? view : View{};
  vkCmdFillBuffer(cmd, slot.counts.handle, 0, VK_WHOLE_SIZE, 0);
  buffer_barrier(cmd, slot.counts, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                 VK_ACCESS_2_TRANSFER_WRITE_BIT, compute, read | write);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 1, 1, &slot.set, 0, nullptr);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  vkCmdDispatch(cmd, (count_ + 63) / 64, 1, 1);
  ready(gpu_, slot.draws, slot.counts);
}

void Cliffs::recover(const View& view, VkPipelineLayout layout, VkPipeline reduce,
                     VkPipeline pipeline) {
  const auto& slot = slots_[gpu_.index];
  auto cmd = gpu_.cmd();
  // Finish all reads (including the other flight) before replacing the pyramid.
  buffer_barrier(cmd, pyramid_, compute, read | write, compute, write);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, reduce);
  levels({view.image_size >> 16U, view.image_size & 65535U}, [&](Reduction r, VkExtent2D size) {
    vkCmdPushConstants(cmd, layout, stages, 0, sizeof(r), &r);
    vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
    buffer_barrier(cmd, pyramid_, compute, write, compute, read | write);
  });
  vkCmdPushConstants(cmd, layout, stages, 0, sizeof(view), &view);
  buffer_barrier(cmd, slot.deferred, compute, write, compute, read | write);
  for (auto* buffer : {&slot.counts, &slot.draws}) {
    buffer_barrier(cmd, *buffer, compute | draw_indirect, write | argument, compute, read | write);
  }
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  vkCmdDispatch(cmd, (count_ + 63) / 64, 1, 1);
  ready(gpu_, slot.draws, slot.counts);
}

void Cliffs::draw(VkPipelineLayout layout, VkPipeline pipeline, const Buffer& restore,
                  VkDeviceSize offset, bool auxiliary, unsigned pass) const {
  const auto& slot = slots_[gpu_.index];
  auto cmd = gpu_.cmd();
  constexpr VkDeviceSize zero = 0;
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &slot.set, 0,
                          nullptr);
  vkCmdBindVertexBuffers(cmd, 0, 1, &vertices_.handle, &zero);
  vkCmdBindIndexBuffer(cmd, indices_.handle, 0, VK_INDEX_TYPE_UINT32);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
  if (auxiliary) {
    vkCmdDrawIndexedIndirect(cmd, auxiliary_.handle, 0, static_cast<unsigned>(instances_.size()),
                             stride);
  } else {
    vkCmdDrawIndexedIndirectCount(cmd, slot.draws.handle, VkDeviceSize{pass} * count_ * stride,
                                  slot.counts.handle, pass * sizeof(unsigned), count_, stride);
  }
  vkCmdBindVertexBuffers(cmd, 0, 1, &restore.handle, &zero);
  vkCmdBindIndexBuffer(cmd, restore.handle, offset, VK_INDEX_TYPE_UINT32);
}

void Cliffs::readback() const {
  const auto& slot = slots_[gpu_.index];
  constexpr VkBufferCopy copy{0, 0, sizeof(Counts)};
  vkCmdCopyBuffer(gpu_.cmd(), slot.counts.handle, slot.host.handle, 1, &copy);
  buffer_barrier(gpu_.cmd(), slot.host, VK_PIPELINE_STAGE_2_COPY_BIT,
                 VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_HOST_READ_BIT);
}

MeshletMetrics Cliffs::results() const {
  const auto& host = slots_[gpu_.index].host;
  host.invalidate();
  Counts n{};
  std::memcpy(n.data(), host.mapped, sizeof(n));
  if (n[0] + n[2] + n[3] + n[4] + n[5] != count_ || n[1] > n[2] ||
      n[7] + n[8] + n[9] + n[5] != count_) {
    fail(3, "CLUSTER_COUNTS", "Inconsistent GPU visibility partition");
  }
  return {triangles_,  count_, n[5], n[3], n[4], n[2], n[1],
          n[0] + n[1], n[6],   n[7], n[8], n[9], n[10]};
}
} // namespace wind::render::detail
