#include "sph.hpp"

#include "error.hpp"
#include "shaders/sphBlocks.hpp"
#include "shaders/sphBlur.hpp"
#include "shaders/sphContact.hpp"
#include "shaders/sphDensity.hpp"
#include "shaders/sphDetail.hpp"
#include "shaders/sphForce.hpp"
#include "shaders/sphGather.hpp"
#include "shaders/sphHash.hpp"
#include "shaders/sphJets.hpp"
#include "shaders/sphOffsets.hpp"
#include "shaders/sphScan.hpp"
#include "shaders/sphSheet.hpp"
#include "shaders/sphSort.hpp"
#include "shaders/sphSurface.hpp"
#include "shaders/sphTransport.hpp"

#include <cstring>
#include <wind/nature/lake_wave_field.hpp>

namespace wind::render::detail {
namespace {
constexpr VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
constexpr auto compute = VK_PIPELINE_BIND_POINT_COMPUTE;
enum Pass : std::uint8_t {
  hash_pass,
  scan,
  blocks,
  offsets,
  sort,
  density,
  force,
  contact,
  splat,
  blur,
  surface,
  transport,
  detail_pass,
  emit,
  sheet
};

void barrier(VkCommandBuffer cmd) {
  auto memory = info<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
  memory.srcStageMask = memory.dstStageMask =
      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
  memory.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
  memory.dstAccessMask =
      memory.srcAccessMask | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT;
  auto dependency = info<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &memory;
  vkCmdPipelineBarrier2(cmd, &dependency);
}
} // namespace

Sph::Sph(Device& gpu)
    : device(gpu), seeds(gpu), ground(gpu), particles(gpu), incoming(gpu), counts(gpu), starts(gpu),
      sums(gpu), gather(gpu), blurred(gpu), film(gpu), flow(gpu), read(gpu), impulses(gpu),
      flight_state(gpu), jets(gpu), impact(gpu), coordinates(gpu), froth(gpu) {}
Sph::~Sph() {
  for (auto pipeline : passes) {
    vkDestroyPipeline(device.handle, pipeline, nullptr);
  }
  vkDestroyPipelineLayout(device.handle, layout, nullptr);
  vkDestroyDescriptorPool(device.handle, pool, nullptr);
  vkDestroyDescriptorSetLayout(device.handle, bindings, nullptr);
}

void Sph::descriptors() {
  const std::array buffers{&seeds,        &ground, &particles, &incoming,   &counts, &starts,
                           &sums,         &gather, &blurred,   &film,       &flow,   &impulses,
                           &flight_state, &jets,   &impact,    &coordinates};
  constexpr auto type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  std::array<VkDescriptorSetLayoutBinding, buffers.size() + 1> slots{};
  for (std::uint32_t i = 0; i < buffers.size(); ++i) {
    slots[i] = {i, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  slots.back() = {16, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  auto spec =
      info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  spec.bindingCount = slots.size();
  spec.pBindings = slots.data();
  check(vkCreateDescriptorSetLayout(device.handle, &spec, nullptr, &bindings), "SPH bindings");
  VkDescriptorPoolSize sizes[]{{type, buffers.size()}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
  auto pool_info = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  check(vkCreateDescriptorPool(device.handle, &pool_info, nullptr, &pool), "SPH pool");
  auto alloc = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  alloc.descriptorPool = pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &bindings;
  check(vkAllocateDescriptorSets(device.handle, &alloc, &set), "SPH set");
  for (std::uint32_t i = 0; i < buffers.size(); ++i) {
    const VkDescriptorBufferInfo buffer{buffers[i]->handle ? buffers[i]->handle : impulses.handle,
                                        0, VK_WHOLE_SIZE};
    auto write = info<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = set;
    write.dstBinding = i;
    write.descriptorCount = 1;
    write.descriptorType = type;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
  }
  if (froth.handle) {
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, froth.view, VK_IMAGE_LAYOUT_GENERAL};
    auto write = info<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = set;
    write.dstBinding = slots.back().binding;
    write.descriptorCount = 1;
    write.descriptorType = slots.back().descriptorType;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device.handle, 1, &write, 0, nullptr);
  }
  auto pipeline = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
  pipeline.setLayoutCount = pipeline.pushConstantRangeCount = 1;
  pipeline.pSetLayouts = &bindings;
  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Params)};
  pipeline.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(device.handle, &pipeline, nullptr, &layout), "SPH layout");
}

bool Sph::matches(const Frame& frame) const {
  const auto& g = frame.overwash->grid;
  return hash == frame.snapshot.world_hash && revision == frame.snapshot.revision &&
         p.count == static_cast<std::uint32_t>(frame.water_tier) && p.side == 3 * g.rows - 2 &&
         origin.x == g.origin_m.x && origin.y == g.origin_m.y &&
         p.dx == static_cast<float>(g.cell_m / 3) && datum == frame.overwash->datum_m &&
         sill == frame.water_sill_m && downstream_sill == frame.downstream_sill_m.value_or(sill) &&
         channel == (g.open_west && g.open_east) && rapids.foam == frame.rapids.foam &&
         rapids.falls == frame.rapids.falls && rapids.tracer == frame.rapids.tracer &&
         rapids.current_m_s == frame.rapids.current_m_s && layers(rapids) == layers(frame.rapids);
}

void Sph::init(const Frame& frame, const Geometry& scene) {
  hash = frame.snapshot.world_hash;
  revision = frame.snapshot.revision;
  origin = frame.overwash->grid.origin_m;
  datum = frame.overwash->datum_m;
  sill = frame.water_sill_m;
  downstream_sill = frame.downstream_sill_m.value_or(sill);
  rapids = frame.rapids;
  channel = frame.overwash->grid.open_west && frame.overwash->grid.open_east;
  p.flags = (rapids.foam ? 1U : 0U) | (rapids.falls ? 2U : 0U) | (channel ? 4U : 0U) |
            (rapids.tracer ? 8U : 0U) | (downstream_sill < sill ? 16U : 0U);
  p.current = rapids.current_m_s;
  const auto data = rasterize_water(frame, scene);
  const auto g = surface_grid(frame);
  p.count = static_cast<std::uint32_t>(frame.water_tier);
  p.side = static_cast<std::uint32_t>(g.rows);
  p.dx = static_cast<float>(g.cell_m);
  p.radius = p.count == 250000 ? .045F : p.count == 128000 ? .062F : .084F;
  p.volume = data.volume;
  p.stride =
      4 + static_cast<std::uint32_t>(std::ceil(static_cast<float>(p.side) * p.dx / p.radius));
  p.blocks = (p.stride * p.stride + 255) / 256;
  if (p.blocks > 256) {
    fail(2, "INVALID_OVERWASH", "Patch exceeds scan capacity");
  }
  p.inverse_radius = 1.F / p.radius;
  const auto bins = p.blocks * 256;
  steps = p.count == 250000 ? 3U : 2U;
  p.dt = 1.F / (60.F * static_cast<float>(steps));
  const auto upload = [](Buffer& buffer, const auto& values) {
    auto bytes = std::as_bytes(std::span(values));
    buffer.create(bytes.size(), storage, Buffer::Memory::upload);
    buffer.upload(bytes);
  };
  upload(seeds, data.seeds);
  upload(ground, data.ground);
  constexpr auto local = Buffer::Memory::local;
  constexpr auto probe = storage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  particles.create(VkDeviceSize{p.count} * 40, probe, local);
  incoming.create(VkDeviceSize{p.count} * 32, storage, local);
  counts.create(VkDeviceSize{bins} * 4, storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local);
  starts.create(VkDeviceSize{bins} * 4, storage, local);
  sums.create(VkDeviceSize{256} * 4, storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local);
  const auto cells = VkDeviceSize{p.side} * p.side;
  gather.create(cells * 16, storage, local);
  blurred.create(cells * (channel ? 32 : 16), storage, local);
  film.create(cells * 16 * layers(rapids), probe, local);
  flow.create(cells * 16, probe, local);
  impulses.create(VkDeviceSize{128} * 32, storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local);
  if (rapids.falls) {
    if (!device.independent_blend) {
      fail(5, "UNSUPPORTED_BLEND", "Independent spray blending unavailable");
    }
    flight_state.create(VkDeviceSize{p.count} * 32, probe | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        local);
    jets.create(48 + VkDeviceSize{p.count} * 32 + cells * 80,
                storage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                local);
    impact.create(cells * 32, storage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, local);
  }
  if (layers(rapids) > planes) {
    if (!device.extended_storage) {
      fail(5, "UNSUPPORTED_FORMAT", "R16F storage unavailable");
    }
    froth.create(VK_FORMAT_R16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, {p.side, 2 * p.side});
    coordinates.create(cells * 2 * 4 * 8, storage, local);
  }
  descriptors();
  passes[0] = make_compute(device, layout, "sphHash", spirv::sphHash);
  passes[1] = make_compute(device, layout, "sphScan", spirv::sphScan);
  passes[2] = make_compute(device, layout, "sphBlocks", spirv::sphBlocks);
  passes[3] = make_compute(device, layout, "sphOffsets", spirv::sphOffsets);
  passes[4] = make_compute(device, layout, "sphSort", spirv::sphSort);
  passes[5] = make_compute(device, layout, "sphDensity", spirv::sphDensity);
  passes[6] = make_compute(device, layout, "sphForce", spirv::sphForce);
  passes[7] = make_compute(device, layout, "sphContact", spirv::sphContact);
  passes[8] = make_compute(device, layout, "sphGather", spirv::sphGather);
  passes[9] = make_compute(device, layout, "sphBlur", spirv::sphBlur);
  passes[10] = make_compute(device, layout, "sphSurface", spirv::sphSurface);
  if (froth.handle) {
    passes[transport] = make_compute(device, layout, "sphTransport", spirv::sphTransport);
    passes[detail_pass] = make_compute(device, layout, "sphDetail", spirv::sphDetail);
  }
  if (jets.handle) {
    passes[sheet] = make_compute(device, layout, "sphSheet", spirv::sphSheet);
    passes[emit] = make_compute(device, layout, "sphJets", spirv::sphJets);
  }
}

void Sph::record(const Frame& frame, Image& image, bool audit, std::uint32_t first) {
  const auto cmd = device.cmd();
  auto& flight = device.flights[device.index];
  auto stamp = [&](std::uint32_t stage) {
    if (!flight.profile) {
      return;
    }
    flight.sph_stages.at(flight.sph_queries) = stage;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, device.times(),
                         15 + flight.sph_queries++);
  };
  auto dispatch = [&](Pass pass, std::uint32_t groups) {
    vkCmdBindPipeline(cmd, compute, passes[pass]);
    vkCmdDispatch(cmd, groups, 1, 1);
    barrier(cmd);
  };
  const auto groups = (p.count + 127) / 128;
  auto rebuild = [&] {
    vkCmdFillBuffer(cmd, counts.handle, 0, VK_WHOLE_SIZE, 0);
    barrier(cmd);
    dispatch(hash_pass, (p.count + 255) / 256);
    stamp(0);
    dispatch(scan, p.blocks);
    dispatch(blocks, 1);
    dispatch(offsets, p.blocks);
    dispatch(sort, (p.count + 255) / 256);
    stamp(1);
    dispatch(density, groups);
    stamp(2);
  };
  if ((!tick && frame.motion_tick > 1) ||
      (tick && frame.motion_tick > 1 && frame.motion_tick != *tick &&
       frame.motion_tick != *tick + 1)) {
    fail(2, "INVALID_OVERWASH", "Submit consecutive particle ticks");
  }
  barrier(cmd);
  if (froth.handle && froth.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
    froth.transition(VK_IMAGE_LAYOUT_GENERAL);
  }
  if (jets.handle) {
    buffer_barrier(cmd, jets,
                   VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(cmd, impact.handle, 0, VK_WHOLE_SIZE, 0);
    if (!tick || frame.motion_tick < *tick) {
      vkCmdFillBuffer(cmd, flight_state.handle, 0, VK_WHOLE_SIZE, 0);
    }
    barrier(cmd);
  }
  vkCmdBindDescriptorSets(cmd, compute, layout, 0, 1, &set, 0, nullptr);
  const auto push = [&](std::uint32_t reset) {
    p.reset = reset;
    p.tick_mod = reset ? 0U : static_cast<std::uint32_t>(frame.motion_tick % 60);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(p), &p);
  };
  const auto reconstruct = [&] {
    const auto tiles = (p.side * p.side + 127) / 128;
    dispatch(splat, tiles);
    dispatch(blur, tiles);
    dispatch(surface, tiles);
    if (froth.handle) {
      dispatch(transport, tiles);
      dispatch(detail_pass, tiles);
    }
    if (jets.handle) {
      // Two compacted streams. Spray uses the first quad, the sheet a tessellated strip.
      const std::array<VkDrawIndirectCommand, 2> draws{
          {{6 * segments, 0, first + 6, 0}, {6, 0, first, 0}}};
      vkCmdUpdateBuffer(cmd, jets.handle, 0, sizeof(draws), draws.data());
      const std::uint32_t offset = 48 + p.count * 32;
      vkCmdUpdateBuffer(cmd, jets.handle, sizeof(draws), sizeof(offset), &offset);
      barrier(cmd);
      dispatch(emit, groups);
      dispatch(sheet, tiles);
    }
    stamp(5);
  };
  if (!tick || frame.motion_tick < *tick) {
    push(1);
    vkCmdFillBuffer(cmd, sums.handle, 0, VK_WHOLE_SIZE, 0);
    rebuild();
    reconstruct();
    tick = 0;
  }
  if (*tick != frame.motion_tick) {
    p.contacts = 0;
    if (frame.waves) {
      // The command buffer owns this snapshot. No host overwrite while
      // the previous flight is still integrating its contact set.
      std::array<std::array<float, 8>, 128> data{};
      const auto g = surface_grid(frame);
      for (const auto& c : frame.waves->read().contacts) {
        const double r = std::max(g.cell_m, c.radius_m);
        const double x = c.position_m.x - g.origin_m.x - .5 * g.cell_m;
        const double y = c.position_m.y - g.origin_m.y - .5 * g.cell_m;
        const auto dx = c.duration_s * c.travel_m_s.x, dy = c.duration_s * c.travel_m_s.y;
        const double fade = std::exp(-c.immersion_m);
        data.at(p.contacts++) = {
            static_cast<float>(x),
            static_cast<float>(y),
            static_cast<float>(r),
            static_cast<float>(fade *
                               (c.entry_m_s + .25 * std::hypot(c.travel_m_s.x, c.travel_m_s.y) *
                                                  std::min(1., std::hypot(dx, dy) / r))),
            static_cast<float>(dx),
            static_cast<float>(dy),
            static_cast<float>(c.reaction_ns.x),
            static_cast<float>(c.reaction_ns.y)};
      }
      if (p.contacts) {
        vkCmdUpdateBuffer(cmd, impulses.handle, 0, sizeof(data[0]) * p.contacts, data.data());
        barrier(cmd);
      }
    }
    push(0);
    for (std::uint32_t s = 0; s < steps; ++s) {
      dispatch(force, groups);
      stamp(3);
      dispatch(contact, groups);
      stamp(4);
      rebuild();
    }
    reconstruct();
    tick = frame.motion_tick;
  }
  if (jets.handle) {
    buffer_barrier(cmd, jets,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
  }
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {p.side, p.side * layers(rapids), 1};
  image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  vkCmdCopyBufferToImage(cmd, film.handle, image.handle, image.layout, 1, &copy);
  image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  auto& slot = samples[device.index];
  slot.count = 0;
  slot.tick = frame.motion_tick;
  if (!frame.flow_queries.empty()) {
    if (!slot.buffer) {
      slot.buffer = std::make_unique<Buffer>(device);
      slot.buffer->create(slot.probes.size() * 32, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                          Buffer::Memory::readback);
    }
    const auto g = surface_grid(frame);
    for (auto at : frame.flow_queries) {
      const auto x = std::floor((at.x - g.origin_m.x) / g.cell_m);
      const auto y = std::floor((at.y - g.origin_m.y) / g.cell_m);
      if (!(x >= 0 && y >= 0 && x < p.side && y < p.side)) {
        continue;
      }
      const VkDeviceSize offset =
          (static_cast<VkDeviceSize>(y) * p.side + static_cast<VkDeviceSize>(x)) * 16;
      const VkBufferCopy a{offset, slot.count * 32, 16}, b{offset, slot.count * 32 + 16, 16};
      vkCmdCopyBuffer(cmd, flow.handle, slot.buffer->handle, 1, &a);
      vkCmdCopyBuffer(cmd, film.handle, slot.buffer->handle, 1, &b);
      slot.probes.at(slot.count++).position_m = at;
    }
    buffer_barrier(cmd, *slot.buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
  audited = audit;
  if (audit) {
    if (!read.handle) {
      read.create(particles.size_bytes + (froth.handle ? 3 : 2) * flow.size_bytes +
                      flight_state.size_bytes,
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
    }
    VkDeviceSize offset = 0;
    for (const auto* src : {&particles, &film, &flow}) {
      const auto bytes = src == &film ? flow.size_bytes : src->size_bytes;
      const VkBufferCopy region{0, offset, bytes};
      vkCmdCopyBuffer(cmd, src->handle, read.handle, 1, &region);
      offset += bytes;
    }
    if (froth.handle) {
      const VkBufferCopy region{planes * flow.size_bytes, offset, flow.size_bytes};
      vkCmdCopyBuffer(cmd, film.handle, read.handle, 1, &region);
      offset += flow.size_bytes;
    }
    if (jets.handle) {
      const VkBufferCopy region{0, offset, flight_state.size_bytes};
      vkCmdCopyBuffer(cmd, flight_state.handle, read.handle, 1, &region);
    }
    buffer_barrier(cmd, read, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
}

void Sph::collect_flow(Metrics& metrics) const {
  const auto& slot = samples[device.index];
  metrics.flow_tick = slot.tick;
  metrics.flow_revision = revision;
  metrics.flow_count = slot.count;
  if (!slot.count) {
    return;
  }
  slot.buffer->invalidate();
  for (std::size_t i = 0; i < slot.count; ++i) {
    const auto* values = static_cast<const float*>(slot.buffer->mapped) + 8 * i;
    auto& result = metrics.flow[i];
    result = slot.probes[i];
    result.velocity_m_s = {values[0], values[1], 0};
    result.depth_m = std::max(0.F, values[5]);
    result.position_m.z = static_cast<float>(datum) + values[4] + values[5];
  }
}

void Sph::unpack(Readback& output) const {
  if (!audited) {
    return;
  }
  read.invalidate();
  output.particle_volume_m3 = p.volume;
  const auto* data = static_cast<const std::byte*>(read.mapped);
  output.columns.resize(std::size_t{5} * p.count);
  output.shore.resize(std::size_t{p.side} * p.side);
  output.flow.resize(std::size_t{p.side} * p.side);
  std::memcpy(output.columns.data(), data, particles.size_bytes);
  std::memcpy(output.shore.data(), data + particles.size_bytes, flow.size_bytes);
  // The draw consumes signed clearance. The hydraulic probe reports depth.
  for (auto& c : output.shore) {
    c[1] = std::max(c[1], 0.F);
  }
  std::memcpy(output.flow.data(), data + particles.size_bytes + flow.size_bytes, flow.size_bytes);
  auto offset = particles.size_bytes + 2 * flow.size_bytes;
  output.whitewater.resize(froth.handle ? output.flow.size() : 0);
  output.flights.resize(jets.handle ? 2 * p.count : 0);
  if (froth.handle) {
    std::memcpy(output.whitewater.data(), data + offset, flow.size_bytes);
    offset += flow.size_bytes;
  }
  if (jets.handle) {
    std::memcpy(output.flights.data(), data + offset, flight_state.size_bytes);
  }
}
} // namespace wind::render::detail
