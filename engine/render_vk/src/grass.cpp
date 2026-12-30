#include "grass.hpp"

#include "error.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace wind::render::detail {
namespace {
constexpr std::size_t page = 64; // 4 KiB of packed roots
struct Parameters {
  std::array<placement::GrassPlane, 6> planes;
  Vec3 eye;
  float range_squared;
  std::uint32_t count, blocks, vertices, lod_mask;
  float detail_squared;
  std::uint32_t detail_vertices;
  std::uint32_t capture, ring_fade;
};
static_assert(sizeof(Parameters) == 144 && offsetof(Parameters, eye) == 96 &&
              offsetof(Parameters, count) == 112);
struct Command {
  VkDrawIndirectCommand draw;
  std::uint32_t overflow;
};
static_assert(sizeof(Command) == 20);

placement::GrassFrustum frustum(const View& view) {
  // Plane support of the swept canopy, in metres. Only testing the root
  // would remove bent tips close to the lower and side edges of the image.
  const auto plane = [&](Vec3 n, float offset = 0) {
    // Include the lateral root offset, stem, lean and spring excursion
    // of the largest secondary shoot, even when they point the same way.
    constexpr float reach_m = 1.1F;
    return placement::GrassPlane{n, offset - dot(n, view.eye) + reach_m * std::sqrt(dot(n, n))};
  };
  const auto x = view.right * view.scale_x;
  const auto y = view.up * view.scale_y;
  const auto f = view.forward;
  return {{plane(f, -view.near_clip), plane(f * -1, view.far_clip), plane(f + x), plane(f - x),
           plane(f + y), plane(f - y)},
          view.eye,
          view.far_clip};
}
} // namespace

GrassBuffers::GrassBuffers(Device& device, const Meadow& meadow, bool direct_draw)
    : gpu(device), transfer(device), instances(device), bends(device), visible(device),
      parameters(device), runs(device), command(device), readback(device), tips(device),
      direct(direct_draw) {
  const auto active = meadow.instances().size();
  const auto slots = std::max(meadow.capacity(), active);
  if (slots == 0) {
    fail(3, "GRASS_CAPACITY", "Grass ring requires a positive slot capacity");
  }
  capacity = static_cast<std::uint32_t>(slots);
  count = static_cast<std::uint32_t>(active);
  max_blocks = std::max(1U, (capacity + 255U) / 256U);
  blocks = std::max(1U, (count + 255U) / 256U);
  const auto bytes = slots * sizeof(placement::PackedGrassInstance);
  // Keep the bulk CPU write off the BAR while the prior flight renders.
  previous.resize(capacity);
  wind.resize(capacity);
  changes.reserve((capacity + page - 1) / page);
  const auto wind_bytes = std::as_bytes(std::span(wind)).size();
  transfer.create(bytes + wind_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Buffer::Memory::upload);
  bends.create(wind_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
               Buffer::Memory::local);
  instances.create(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                   Buffer::Memory::local);
  parameters.create(sizeof(Parameters), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Memory::upload);
  reference.resize(std::size_t{2} * capacity);
  indices.resize(std::size_t{2} * capacity);
  if (direct) {
    visible.create(indices.size() * sizeof(DrawIndex), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                   Buffer::Memory::upload);
  } else {
    visible.create(indices.size() * sizeof(DrawIndex),
                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   Buffer::Memory::local);
    runs.create(sizeof(std::uint32_t) * 18 * max_blocks, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                Buffer::Memory::local);
    tips.create(slots * sizeof(std::array<float, 4>), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                Buffer::Memory::readback);
    command.create(2 * sizeof(Command),
                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                   Buffer::Memory::readback);
  }
}

void GrassBuffers::prepare(const View& view, const Meadow& meadow, bool capture) {
  const auto rows = meadow.instances();
  if (rows.size() > capacity) {
    fail(3, "GRASS_CAPACITY", "Grass upload exceeds fixed ring capacity");
  }
  count = static_cast<std::uint32_t>(rows.size());
  blocks = std::max(1U, (count + 255U) / 256U);
  // This slot's fence has retired every prior GPU reader. Flush before submit.
  // Wind changes across the meadow. Upload only two floats per root plus
  // dirty pages for terrain, height, streaming tile shifts and local tracks.
  changes.clear();
  using Row = placement::PackedGrassInstance;
  constexpr auto prefix = offsetof(Row, bend_x_m);
  constexpr auto suffix = offsetof(Row, lay_x);
  const auto cached = std::as_bytes(std::span(previous));
  for (std::size_t start = 0; start < count; start += page) {
    const auto end = std::min(start + page, rows.size());
    bool dirty = !seeded;
    for (auto i = start; i < end; ++i) {
      const auto& row = rows[i];
      wind[i] = {row.bend_x_m, row.bend_y_m};
      dirty = dirty || i >= previous_count || std::memcmp(&row, &previous[i], prefix) != 0 ||
              std::memcmp(std::as_bytes(rows).data() + i * sizeof(Row) + suffix,
                          cached.data() + i * sizeof(Row) + suffix, sizeof(Row) - suffix) != 0;
    }
    if (!dirty) {
      continue;
    }
    const auto offset = start * sizeof(Row);
    const auto bytes = (end - start) * sizeof(Row);
    if (!changes.empty() && changes.back().srcOffset + changes.back().size == offset) {
      changes.back().size += bytes;
    } else {
      changes.push_back({offset, offset, bytes});
    }
  }
  seeded = true;
  previous_count = count;
  for (const auto& copy : changes) {
    const auto bytes = std::as_bytes(rows).subspan(copy.srcOffset, copy.size);
    transfer.upload(bytes, copy.srcOffset);
    const auto first_row = copy.srcOffset / sizeof(Row);
    std::memcpy(previous.data() + first_row, bytes.data(), copy.size);
  }
  if (count > 0) {
    transfer.upload(std::as_bytes(std::span(wind).first(count)), instances.size_bytes);
  }
  auto volume = frustum(view);
  const auto fade = meadow.ring_fade();
  const auto encode_cm = [](float meters) -> std::uint32_t {
    if (!(meters > 0.0F)) {
      return 0U;
    }
    return static_cast<std::uint32_t>(std::min(65535.0F, std::round(meters * 100.0F)));
  };
  const std::uint32_t ring_fade = encode_cm(fade.start_m) | (encode_cm(fade.end_m) << 16U);
  last_eye = view.eye;
  last_ring_fade = ring_fade;
  if (fade.end_m > 0.0F) {
    // ringFadeWeight fades by 2D horizontal distance; pad the 3D frustum range vertically so
    // elevated cameras do not prematurely clip grass inside the 2D fade ring.
    volume.max_distance_m = std::min(volume.max_distance_m, std::hypot(fade.end_m, 24.0F));
  }
  const Parameters params{volume.planes,
                          volume.camera_m,
                          volume.max_distance_m * volume.max_distance_m,
                          count,
                          blocks,
                          vertices,
                          (1U << volume.lod) - 1U,
                          detail_range_m * detail_range_m,
                          detail_vertices,
                          capture ? 1U : 0U,
                          ring_fade};
  parameters.upload(std::as_bytes(std::span(&params, 1)));
  if (!direct) {
    if (!capture) {
      return;
    }
    if (!readback.handle) {
      readback.create(visible.size_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                      Buffer::Memory::readback);
    }
  }
  for (std::size_t list = 0; list < reference_count.size(); ++list) {
    if (list) {
      volume.max_distance_m = std::min(volume.max_distance_m, detail_range_m);
    }
    auto ids = std::span(reference).subspan(list * capacity, count);
    const auto result = count > 0 ? placement::GrassFrustumCuller::cull(meadow, volume, ids)
                                  : placement::GrassCullResult{0, {}};
    if (!result) {
      fail(3, "GRASS_CULL", "Invalid reference frustum or buffer");
    }
    reference_count[list] = result.visible_count;
    if (direct) {
      std::uint32_t index = 0;
      for (std::uint32_t i = 0; i < result.visible_count; ++i) {
        while (index < count && rows[index].instance_id < ids[i]) {
          ++index;
        }
        if (index >= count || rows[index].instance_id != ids[i]) {
          fail(3, "GRASS_REFERENCE", "Missing stable root");
        }
        indices[list * capacity + i] = {index, ids[i]};
      }
    }
  }
  if (direct) {
    visible.upload(std::as_bytes(std::span(indices)));
  }
}

void GrassBuffers::upload() const {
  const auto ready = [&](const Buffer& buffer) {
    buffer_barrier(gpu.cmd(), buffer, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  };
  if (!changes.empty()) {
    vkCmdCopyBuffer(gpu.cmd(), transfer.handle, instances.handle,
                    static_cast<std::uint32_t>(changes.size()), changes.data());
    ready(instances);
  }
  if (count > 0) {
    const VkBufferCopy copy{instances.size_bytes, 0,
                            static_cast<VkDeviceSize>(count) * sizeof(std::array<float, 2>)};
    vkCmdCopyBuffer(gpu.cmd(), transfer.handle, bends.handle, 1, &copy);
    ready(bends);
  }
}

void GrassBuffers::cull(VkPipeline classify, VkPipeline compact, bool capture) const {
  if (direct) {
    return;
  }
  constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  constexpr auto write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  constexpr auto read = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, classify);
  vkCmdDispatch(gpu.cmd(), blocks, 1, 1);
  buffer_barrier(gpu.cmd(), runs, compute, write, compute, read);
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, compact);
  vkCmdDispatch(gpu.cmd(), blocks, 2, 1);
  // Two consumers of the same dispatch: draw arguments and the vertex
  // shader's compact row indices. A capture also copies the actual list.
  buffer_barrier(gpu.cmd(), command, compute, write,
                 VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
  buffer_barrier(gpu.cmd(), visible, compute, write,
                 VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
                 read | VK_ACCESS_2_TRANSFER_READ_BIT);
  if (capture) {
    buffer_barrier(gpu.cmd(), tips, compute, write, VK_PIPELINE_STAGE_2_HOST_BIT,
                   VK_ACCESS_2_HOST_READ_BIT);
    const VkBufferCopy copy{0, 0, visible.size_bytes};
    vkCmdCopyBuffer(gpu.cmd(), visible.handle, readback.handle, 1, &copy);
    buffer_barrier(gpu.cmd(), readback, VK_PIPELINE_STAGE_2_COPY_BIT,
                   VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                   VK_ACCESS_2_HOST_READ_BIT);
  }
}

void GrassBuffers::draw(VkPipeline pipeline) const {
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  if (direct) {
    vkCmdDraw(gpu.cmd(), vertices, reference_count[0], 0, 0);
    vkCmdDraw(gpu.cmd(), detail_vertices, reference_count[1], vertices + 2, 0);
  } else {
    vkCmdDrawIndirect(gpu.cmd(), command.handle, 0, 2, sizeof(Command));
  }
}

void GrassBuffers::shadows(VkPipeline pipeline) const {
  if (count == 0) {
    return;
  }
  // Three mature shoots per root suffice at the 45 mm shadow texel footprint.
  // Include offscreen casters, using the exact same root, curve and motion.
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  vkCmdDraw(gpu.cmd(), vertices, count, 0, 0);
}

void GrassBuffers::finish(const Meadow* meadow, Readback* output) {
  auto& stats = gpu.metrics.grass;
  stats.valid = count;
  auto counts = reference_count;
  if (!direct) {
    command.invalidate();
    std::array<Command, 2> commands{};
    std::memcpy(commands.data(), command.mapped, sizeof(commands));
    for (std::size_t i = 0; i < commands.size(); ++i) {
      const auto& [args, overflow] = commands[i];
      counts[i] = args.instanceCount;
      if (overflow || counts[i] > count || args.firstInstance ||
          args.firstVertex != i * (vertices + 2) ||
          args.vertexCount != (i == 0 ? vertices : detail_vertices)) {
        fail(3, "GRASS_OVERFLOW", "Invalid indirect grass command");
      }
    }
  }
  const auto drawn = counts[0];
  stats.drawn = drawn;
  stats.detail = counts[1];
  if (!output) {
    return;
  }
  output->grass_tips.clear();
  if (!direct) {
    if (counts != reference_count) {
      fail(3, "GRASS_COUNT_MISMATCH", "GPU and reference counts differ");
    }
    tips.invalidate();
    output->grass_tips.resize(drawn);
    if (drawn) {
      std::memcpy(output->grass_tips.data(), tips.mapped, drawn * sizeof(std::array<float, 4>));
    }
    readback.invalidate();
    std::memcpy(indices.data(), readback.mapped, indices.size() * sizeof(DrawIndex));
  }
  const auto rows = meadow->instances();
  for (std::size_t list = 0; list < counts.size(); ++list) {
    for (std::size_t i = list * capacity; i < list * capacity + counts[list]; ++i) {
      const auto [index, id] = indices[i];
      if (index >= count || id != reference[i] || rows[index].instance_id != id) {
        fail(3, "GRASS_ID_MISMATCH", "Culled row does not match the sorted reference");
      }
    }
  }
  const auto bytes = std::as_bytes(rows);
  output->grass_rows.assign(bytes.begin(), bytes.end());
  output->grass_reference.assign(reference.begin(), reference.begin() + drawn);
  output->grass_drawn.resize(drawn);
  output->grass_detail_reference.assign(reference.begin() + capacity,
                                        reference.begin() + capacity + counts[1]);
  output->grass_detail_drawn.resize(counts[1]);
  for (std::uint32_t i = 0; i < counts[1]; ++i) {
    output->grass_detail_drawn[i] = indices[capacity + i].id;
  }
  std::vector<bool> sampled(rows.empty() ? 1U : rows.back().instance_id + 1U);
  output->grass_ids.resize(output->ids.size());
  for (std::size_t i = 0; i < output->ids.size(); ++i) {
    auto& id = output->ids[i];
    if ((id & 0xE0000000U) == 0x20000000U) {
      const auto root = id & 0x1FFFFFFFU;
      if (!root || root >= sampled.size()) {
        fail(3, "GRASS_PIXEL", "Invalid visible root ID");
      }
      stats.sampled += sampled[root] ? 0U : 1U;
      sampled[root] = true;
      output->grass_ids[i] = root;
      id = grass_id;
    } else {
      output->grass_ids[i] = 0;
    }
  }
  std::uint32_t matched = 0;
  for (std::uint32_t i = 0; i < drawn; ++i) {
    const auto [index, id] = indices[i];
    output->grass_drawn[i] = id;
    const auto& row = rows[index];
    if (sampled[id]) {
      ++matched;
      if (row.trample_depth_m > 0) {
        ++stats.pressed;
      } else {
        ++stats.untouched;
        const float raw_input = std::hypot(row.bend_x_m, row.bend_y_m);
        float ring_scale = 1.0F;
        if (const auto end_cm = last_ring_fade >> 16U; end_cm > 0U) {
          const float start_m = static_cast<float>(last_ring_fade & 65535U) * 0.01F;
          const float end_m = std::max(start_m + 0.01F, static_cast<float>(end_cm) * 0.01F);
          const float dist = std::hypot(row.anchor_m.x - last_eye.x, row.anchor_m.y - last_eye.y);
          const float u = std::clamp((dist - start_m) / (end_m - start_m), 0.0F, 1.0F);
          ring_scale = 1.0F - u * u * (3.0F - 2.0F * u);
        }
        const float input = raw_input * ring_scale;
        const float excursion = direct ? input : output->grass_tips[i][3];
        if (!(std::abs(excursion - input) <= .00001F)) {
          fail(3, "GRASS_BEND", "Tip displacement differs from the metric meadow");
        }
        stats.deflected += excursion >= .01F ? 1U : 0U;
      }
    }
  }
  if (matched != stats.sampled) {
    fail(3, "GRASS_PIXEL", "Visible ID absent from draw list");
  }
  output->grass = stats;
}
} // namespace wind::render::detail
