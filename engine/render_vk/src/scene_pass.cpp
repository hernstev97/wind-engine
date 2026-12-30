#include "scene_pass.hpp"

#include "cliffs.hpp"
#include "error.hpp"
#include "shaders/grassCompact.hpp"
#include "shaders/grassCull.hpp"
#include "shaders/taaMain.hpp"
#include "sph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/overwash.hpp>

namespace wind::render::detail {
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

namespace {
// Only reuse the near tile when no visible receiver can reach its split.
// Bound the swept frustum down to the lowest possible surface, including
// a pixel of jitter. The light projection cannot increase this 3D radius.
unsigned overhead_weight(const View& view, float height) {
  const float clearance = view.eye.z - height - 4.5F;
  if (clearance <= 0.F) {
    return 0;
  }
  float radius_sq = 0.F;
  for (float x : {-1.01F, 1.01F}) {
    for (float y : {-1.01F, 1.01F}) {
      const auto ray =
          view.forward + view.right * (x / view.scale_x) + view.up * (y / view.scale_y);
      if (ray.z >= 0) {
        return 0;
      }
      const float t = -(view.eye.z + height) / ray.z;
      const Vec3 bound{ray.x * t, ray.y * t, height};
      radius_sq = std::max(radius_sq, dot(bound, bound));
    }
  }
  // Fade both at the height threshold and at the edge of the safe footprint.
  const float margin = 3.3F - std::sqrt(radius_sq);
  const float weight = std::clamp(std::min(clearance * .5F, margin), 0.F, 1.F);
  return static_cast<unsigned>(std::lround(62.F * weight));
}

void viewport(VkCommandBuffer cmd, VkExtent2D size) {
  const VkViewport view{0, 0, static_cast<float>(size.width), static_cast<float>(size.height),
                        0, 1};
  const VkRect2D bounds{{}, size};
  vkCmdSetViewport(cmd, 0, 1, &view);
  vkCmdSetScissor(cmd, 0, 1, &bounds);
}

bool supports_msaa(VkPhysicalDevice device) {
  auto resolve = info<VkPhysicalDeviceDepthStencilResolveProperties>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES);
  auto properties =
      info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
  properties.pNext = &resolve;
  vkGetPhysicalDeviceProperties2(device, &properties);
  constexpr VkResolveModeFlags required = VK_RESOLVE_MODE_MIN_BIT | VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
  if ((resolve.supportedDepthResolveModes & required) != required) {
    return false;
  }
  for (const auto format : {rgba8, VK_FORMAT_R32_UINT, depth_format, hdr}) {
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
  const auto bytes = buffer.size_bytes / 14;
  result.resize(bytes / sizeof(T));
  std::memcpy(result.data(), static_cast<const std::byte*>(buffer.mapped) + index * bytes, bytes);
}
} // namespace

ScenePass::ScenePass(Device& device)
    : gpu(device), colors{Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu)},
      shadow(gpu), sky(gpu), contacts(gpu), visibility(gpu), final_color(gpu), lighting(gpu),
      radiance(gpu), coefficients(gpu), staging(gpu), froxels(gpu), bloom(gpu), stabilized(gpu),
      exposure(gpu), meter_readback(gpu),
      msaa_colors_{Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu), Image(gpu)},
      msaa_depth_(gpu), frames_{Resources(gpu), Resources(gpu)} {}

ScenePass::~ScenePass() {
  for (auto pipeline :
       {cliff_,       cliff_shadow_,  cliff_mirror_,   classify_,      recover_,    reduce_,
        river_depth_, lake_pipeline_, water_pipeline_, mist_pipeline_, shade_,      sun_,
        reflect_,     cull_,          sky_pipeline_,   projection_,    ao_,         gi_,
        gi_resolve_,  composite_,     temporal_,       contact_,       grass_draw_, grass_shadow_,
        grass_cull_,  grass_compact_, wind_field_,     fog_,           down_,       up_,
        meter_,       display_}) {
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
  if (cluster_bindings_) {
    vkDestroyDescriptorSetLayout(gpu.handle, cluster_bindings_, nullptr);
  }
  if (bindings_) {
    vkDestroyDescriptorSetLayout(gpu.handle, bindings_, nullptr);
  }
  if (clamp_) {
    vkDestroySampler(gpu.handle, clamp_, nullptr);
  }
  if (linear_) {
    vkDestroySampler(gpu.handle, linear_, nullptr);
  }
  if (sampler_) {
    vkDestroySampler(gpu.handle, sampler_, nullptr);
  }
}

void ScenePass::init(const Options& options) {
  asset_root_ = options.asset_root;
  constexpr VkImageUsageFlags sampled_storage =
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  sky.create(hdr, sampled_storage, sky_extent);
  coefficients.create(sizeof(float) * 11U * 4U, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                      Buffer::Memory::local);
  froxels.create(hdr, sampled_storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, fog_grid,
                 VK_SAMPLE_COUNT_1_BIT, 1, 1, fog_slices);
  exposure.create(8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  Buffer::Memory::local);
  meter_readback.create(VkDeviceSize{8} * (1 + fog_slices + bloom_levels),
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
  shadow.create(depth_format,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                shadow_atlas);
  for (auto& slot : frames_) {
    slot.wind_volume.create(hdr, sampled_storage, {WindObstacles::vol_xy, WindObstacles::vol_xy},
                            VK_SAMPLE_COUNT_1_BIT, 1, 1, WindObstacles::vol_z);
    slot.wind_schedule.create(WindObstacles::schedule_rows * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                              Buffer::Memory::upload);
    slot.wind_probes.create(WindObstacles::max_probes * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                            Buffer::Memory::readback);
  }
  if (!options.single_sample && options.quality != Quality::fast && supports_msaa(gpu.physical)) {
    samples_ = VK_SAMPLE_COUNT_4_BIT;
  }
  gpu.metrics.shadow_edge = shadow_extent.width;
  gpu.metrics.samples = static_cast<std::uint32_t>(samples_);
  create_descriptors();
  pipelines();
}

void ScenePass::reset_scene() {
  history_ = {};
  adapted_ = false;
  for (auto& slot : frames_) {
    slot.mesh.reset();
    slot.mirror.reset();
    slot.water.reset();
  }
}

// Called only after draining both fences. Keep the shader pipelines, mesh
// uploads and fixed-size lighting resources across drawable size changes.
void ScenePass::resize(VkExtent2D size, bool temporal) {
  history_ = {};
  staging.reset();
  adapted_ = false;
  bloom.reset();
  stabilized.reset();
  for (auto& image : colors) {
    image.reset();
  }
  for (auto& image : msaa_colors_) {
    image.reset();
  }
  for (auto* image : {&msaa_depth_, &contacts, &visibility, &final_color, &lighting, &radiance}) {
    image->reset();
  }
  for (auto& slot : frames_) {
    if (slot.mesh && slot.mesh->cliffs) {
      // Rebuild extent-dependent Hi-Z data, retaining the clock of a
      // co-located particle solver until the new mesh adopts it.
      slot.mesh->cliffs.reset();
      slot.mesh->hash.clear();
    }
    slot.depth.reset();
    slot.history.reset();
    slot.classes.reset();
    slot.mirror.reset();
    slot.water.reset();
  }
  extent = size;
  mirror_extent = {std::max(1U, extent.width / 2U), std::max(1U, extent.height / 2U)};
  plane_bytes = VkDeviceSize{extent.width} * extent.height * sizeof(std::uint32_t);
  constexpr VkImageUsageFlags sampled_storage =
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  constexpr VkImageUsageFlags output = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  contacts.create(rgba8, sampled_storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  visibility.create(rgba8, sampled_storage, extent);
  final_color.create(rgba8, output, extent);
  lighting.create(rgba8, output | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent);
  radiance.create(hdr, output | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                  extent);
  const auto cols = (extent.width + 3) / 4, rows = (extent.height + 3) / 4;
  bloom.create(hdr, sampled_storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
               {cols + (cols + 1) / 2, rows + 3});
  if (temporal) {
    stabilized.create(hdr, sampled_storage, extent);
    if (!temporal_) {
      temporal_ = compute_pipeline("taaMain", spirv::taaMain);
    }
    // Both views must exist before rebinding either flight.
    for (auto& slot : frames_) {
      slot.history.create(hdr, sampled_storage, extent);
      slot.classes.create(VK_FORMAT_R32_UINT, sampled_storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          extent);
    }
  }
  for (std::size_t i = 0; i < formats.size(); ++i) {
    VkImageUsageFlags usage = VkImageUsageFlags{VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT} |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (i == 1) {
      usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    colors[i].create(formats[i], usage, extent);
  }
  if (samples_ != VK_SAMPLE_COUNT_1_BIT) {
    for (std::size_t i = 0; i < formats.size(); ++i) {
      msaa_colors_[i].create(formats[i], VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent, samples_);
    }
    msaa_depth_.create(depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent, samples_);
  }
  for (auto& slot : frames_) {
    slot.depth.create(depth_format,
                      VkImageUsageFlags{VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT} |
                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      extent);
    if (slot.mesh) {
      if (slot.mesh->mirror_level) {
        slot.mirror = std::make_unique<Mirror>(gpu, mirror_extent);
      }
      if (slot.mesh->caster_draws < slot.mesh->draw_count) {
        slot.water = std::make_unique<Water>(gpu, extent);
        slot.water->low = slot.mesh->water_low;
        slot.water->high = slot.mesh->water_high;
      }
      if (slot.mesh->bounce) {
        create_bounce(*slot.mesh);
      }
      bind_mesh(slot, *slot.mesh);
    }
  }
  gpu.metrics.render_width = size.width;
  gpu.metrics.render_height = size.height;
}

void ScenePass::create_bounce(Mesh& mesh) {
  mesh.irradiance = std::make_unique<Image>(gpu);
  constexpr VkImageUsageFlags use = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  mesh.irradiance->create(hdr, use | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, extent);
  mesh.bounce = std::make_unique<Image>(gpu);
  const auto stride = extent.height >= 1080 ? 6U : 3U;
  mesh.bounce->create(
      hdr, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
      {(extent.width + stride - 1) / stride, (extent.height + stride - 1) / stride});
}

void ScenePass::prepare(const Frame& frame, bool capture) {
  auto& mesh_ = frames_[gpu.index].mesh;
  auto& water_ = frames_[gpu.index].water;
  auto& mirror_ = frames_[gpu.index].mirror;
  const bool grass = frame.meadow && frame.meadow->capacity() > 0;
  if (capture && !staging.handle) {
    staging.create(14 * plane_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
  }
  const auto* field = frame.terrain.water ? frame.overwash : nullptr;
  const auto* waves = frame.terrain.water ? frame.waves : nullptr;
  const auto lake = waves ? waves->read() : nature::LakeView{};
  if (waves &&
      (lake.tick != frame.motion_tick || lake.grid.columns < 2 || lake.grid.rows < 2 ||
       lake.grid.columns > gpu.properties.limits.maxImageDimension2D ||
       lake.grid.rows > gpu.properties.limits.maxImageDimension2D || lake.droplets.size() > 256)) {
    fail(2, "INVALID_LAKE", "Expected a matching pond tick and at most 256 spray slots");
  }
  const bool pond = waves && !field;
  const bool sph = frame.terrain.water && frame.water_tier != WaterTier::off;
  const auto& r = frame.rapids;
  if (!(r.sediment >= 0 && r.sediment <= 1 && r.current_m_s >= 0 && r.current_m_s <= 4) ||
      (!sph && r != Rapids{}) || (r.tracer && (!r.foam || !frame.water_audit))) {
    fail(2, "INVALID_OVERWASH", "Invalid rapids settings");
  }
  if (frame.flow_queries.size() > gpu.metrics.flow.size() ||
      (!sph && !frame.flow_queries.empty())) {
    fail(2, "INVALID_OVERWASH", "Expected up to eight flow probes on a particle patch");
  }
  if (sph && (!field || field->tick != 0 || field->grid.rows != field->grid.columns ||
              field->grid.rows > 100 || field->grid.cell_m > .13 ||
              !(std::abs(frame.water_sill_m) <= 1000) ||
              !(std::abs(frame.downstream_sill_m.value_or(0.F)) <= 1000) ||
              (frame.water_tier != WaterTier::k64 && frame.water_tier != WaterTier::k128 &&
               frame.water_tier != WaterTier::k250))) {
    fail(2, "INVALID_OVERWASH", "Expected a closed local square patch and tick-zero seed");
  }
  Vec3 grid{};
  nature::WaterGrid surface{};
  if (field) {
    const auto& g = field->grid;
    if (g.columns < 2 || g.rows < 2 || g.rows > nature::ShallowWater::max_cells / g.columns ||
        g.columns > gpu.properties.limits.maxImageDimension2D ||
        g.rows > gpu.properties.limits.maxImageDimension2D ||
        field->cells.size() != g.rows * g.columns || !(g.cell_m >= .1 && g.cell_m <= 100) ||
        !(std::abs(g.origin_m.x) <= 1e8 && std::abs(g.origin_m.y) <= 1e8) ||
        !(std::abs(field->datum_m) <= 101024) || (!sph && field->tick != frame.motion_tick) ||
        field->revision != frame.snapshot.revision) {
      fail(2, "INVALID_OVERWASH", "Expected a matching water grid, revision and tick");
    }
    for (const auto& cell : field->cells) {
      if (!(std::abs(cell.bed) <= 1024 && cell.depth >= 0 && cell.depth <= 1000 &&
            std::abs(cell.last_wetted_height) <= 2024 && cell.wetness_decay >= 0 &&
            cell.wetness_decay <= 1)) {
        fail(2, "INVALID_OVERWASH", "Invalid local water column or film");
      }
    }
    surface = surface_grid(frame);
    grid = {static_cast<float>(surface.origin_m.x), static_cast<float>(surface.origin_m.y),
            static_cast<float>(surface.cell_m)};
  }
  const auto field_rows = static_cast<std::uint32_t>(surface.rows) * (sph ? Sph::layers(r) : 1U);
  const auto& previous =
      frames_[(gpu.index + Device::flight_count - 1) % Device::flight_count].mesh;
  auto solver =
      sph && previous && previous->sph && previous->sph->matches(frame) ? previous->sph : nullptr;
  const bool crests = sph && waves;
  const auto same_cliffs = [&](const Mesh& mesh) {
    return mesh.cliffs ? mesh.cliffs->matches(frame.cliffs) : frame.cliffs.empty();
  };
  if (mesh_ && same_cliffs(*mesh_) && mesh_->horizon == frame.effects.horizon &&
      bool(mesh_->bounce) == frame.effects.gi && mesh_->crests == crests &&
      bool(mesh_->waves) == pond &&
      (!pond || (mesh_->waves->image.dimensions.width == lake.grid.columns &&
                 mesh_->waves->image.dimensions.height == lake.grid.rows &&
                 (!frame.terrain.reflections ||
                  mesh_->mirror_level == static_cast<float>(lake.grid.level_m)))) &&
      mesh_->grid == grid && mesh_->sph == solver && (!sph || solver) &&
      (!field || (mesh_->field->image.dimensions.width == surface.columns &&
                  mesh_->field->image.dimensions.height == field_rows)) &&
      mesh_->model == frame.model && mesh_->robot == frame.robot.asset &&
      mesh_->hash == frame.snapshot.world_hash && mesh_->draw_robot == frame.effects.draw_robot &&
      mesh_->water == frame.terrain.water && mesh_->reflections == frame.terrain.reflections &&
      mesh_->paths == frame.terrain.paths && mesh_->crossings == frame.terrain.crossings &&
      mesh_->bridges == frame.terrain.bridges && bool(mesh_->grass) == grass &&
      (!grass || (mesh_->grass->direct == frame.terrain.direct_grass &&
                  mesh_->grass->capacity == frame.meadow->capacity()))) {
    return;
  }
  // The old resources stay valid until all allocations and uploads succeed.
  if (has_scan(frame.snapshot) && !materials_) {
    load_materials();
  }
  if ((!frame.river_rocks.empty() || !frame.cliffs.empty()) && !river_) {
    load_river();
  }
  if (!frame.river_rocks.empty() && !river_depth_) {
    graphics_pipeline(Pass::river_depth, river_depth_);
  }
  auto scene = geometry(frame, materials_ ? &materials_->package.rock : nullptr,
                        river_ ? std::span<const assets::Rock>(river_->rocks)
                               : std::span<const assets::Rock>{});
  const bool scanned = !scene.relief && has_scan(frame.snapshot);
  if (!scanned && !ground_pack_ &&
      (scene.relief || !frame.river_rocks.empty() || !frame.cliffs.empty() ||
       !frame.snapshot.paths.empty()) &&
      std::filesystem::is_regular_file(asset_root_ / "imported/nature.lock.json") &&
      std::filesystem::is_regular_file(asset_root_ / "pack/package.json")) {
    load_ground_pack();
  }
  if (scene.draws.empty() || scene.draws.size() > gpu.properties.limits.maxDrawIndirectCount ||
      scene.vertices.empty() || scene.indices.empty() || scene.caster_draws == 0) {
    fail(3, "DRAW_LIMIT", "Invalid number of draw commands or vertices");
  }
  auto next = std::make_unique<Mesh>(gpu);
  next->wind_obstacles = std::make_unique<WindObstacles>(gpu);
  next->wind_obstacles->build(frame, materials_ ? &materials_->package.rock : nullptr,
                              river_ ? std::span<const assets::Rock>(river_->rocks)
                                     : std::span<const assets::Rock>{});
  if (!frame.cliffs.empty()) {
    cliff_pipelines();
    if (previous && same_cliffs(*previous)) {
      next->cliffs = previous->cliffs;
    } else {
      auto cliffs = std::make_shared<Cliffs>(gpu);
      cliffs->init(frame.cliffs, river_->rocks, cluster_bindings_, extent);
      next->cliffs = std::move(cliffs);
    }
  }
  if (frame.effects.gi) {
    create_bounce(*next);
    upload_buffer(next->probes,
                  surface_probes(scene, !scene.relief && has_scan(frame.snapshot),
                                 !frame.river_rocks.empty(), frame.cliffs,
                                 river_ ? std::span<const assets::Rock>{river_->rocks}
                                        : std::span<const assets::Rock>{},
                                 next->cliffs ? &next->cliffs->probes() : nullptr),
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  }
  if (scene.caster_draws == scene.draws.size() && !frame.meadow && !next->cliffs) {
    next->static_height = 0.F;
    for (const auto& v : scene.vertices) {
      if (v.moving != 0.F) {
        next->static_height.reset();
        break;
      }
      *next->static_height = std::max(*next->static_height, std::abs(v.position.z));
    }
  }
  next->crests = crests;
  if (field) {
    next->grid = grid;
    next->field = std::make_unique<Texture>(gpu);
    next->field->image.create(sph ? VK_FORMAT_R32G32B32A32_SFLOAT : hdr,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              {static_cast<std::uint32_t>(surface.columns), field_rows});
    if (sph) {
      if (!solver) {
        solver = std::make_shared<Sph>(gpu);
        solver->init(frame, scene);
      }
      next->sph = std::move(solver);
    } else {
      next->field->transfer = std::make_unique<Buffer>(gpu);
      next->field->transfer->create(field->cells.size() * 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    Buffer::Memory::upload);
    }
  }
  if (pond) {
    next->waves = std::make_unique<Texture>(gpu);
    next->waves->image.create(VK_FORMAT_R32_SFLOAT,
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              {static_cast<std::uint32_t>(lake.grid.columns),
                               static_cast<std::uint32_t>(lake.grid.rows)});
    next->waves->transfer = std::make_unique<Buffer>(gpu);
    next->waves->transfer->create(lake.height_m.size() * sizeof(float),
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Buffer::Memory::upload);
    if (scene.caster_draws < scene.draws.size()) {
      scene.mirror_level = static_cast<float>(lake.grid.level_m);
    }
  }
  next->hash = frame.snapshot.world_hash;
  next->model = frame.model;
  if (frame.model) {
    if (mesh_ && mesh_->model && mesh_->model->texture_hash == frame.model->texture_hash) {
      next->texture = mesh_->texture;
    } else {
      auto texture = std::make_shared<Texture>(gpu);
      texture->transfer = std::make_unique<Buffer>(gpu);
      upload_buffer(*texture->transfer, frame.model->rgba, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      texture->image.create(VK_FORMAT_R8G8B8A8_SRGB,
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                            {frame.model->width, frame.model->height});
      next->texture = std::move(texture);
    }
  }
  next->robot = frame.robot.asset;
  if (next->robot) {
    if (mesh_ && mesh_->robot == next->robot) {
      next->robot_maps = mesh_->robot_maps;
    } else {
      auto maps = std::make_shared<Texture>(gpu);
      maps->transfer = std::make_unique<Buffer>(gpu);
      upload_buffer(*maps->transfer, next->robot->maps, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
      maps->image.create(rgba8, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         {RobotAsset::map_side, RobotAsset::map_side}, VK_SAMPLE_COUNT_1_BIT,
                         RobotAsset::mip_count);
      next->robot_maps = std::move(maps);
    }
  }
  next->draw_count = static_cast<std::uint32_t>(scene.draws.size());
  next->relief = scene.relief;
  next->draw_robot = frame.effects.draw_robot;
  next->horizon = frame.effects.horizon;
  next->water = frame.terrain.water;
  next->paths = frame.terrain.paths;
  next->crossings = frame.terrain.crossings;
  next->bridges = frame.terrain.bridges;
  next->reflections = frame.terrain.reflections;
  if (next->reflections) {
    next->mirror_level =
        field ? std::optional{static_cast<float>(field->datum_m)} : scene.mirror_level;
  }
  const auto& last_caster = scene.draws[scene.caster_draws - 1];
  next->caster_indices = last_caster.first + last_caster.count;
  next->caster_draws = scene.caster_draws;
  const auto ball = std::ranges::find(scene.draws, 1U, &Draw::transform);
  next->ball_draw = static_cast<std::uint32_t>(ball - scene.draws.begin());
  if (ball != scene.draws.end() || !scene.rest.empty()) {
    next->rest = std::move(scene.rest);
    next->transforms.resize(1 + next->rest.size() + (next->robot ? next->robot->joint_count : 0));
    next->poses.create(next->transforms.size() * sizeof(RigidTransform),
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Memory::upload);
  }
  // One revision-local upload for shadow, reflection and scene. The
  // index range follows the vertices in the same device-local block.
  next->transfer = std::make_unique<Buffer>(gpu);
  next->spray_first = static_cast<std::uint32_t>(scene.vertices.size());
  if (scene.caster_draws < scene.draws.size()) {
    for (auto corner : std::array<Vec3, 6>{
             {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, -1, 0}, {1, 1, 0}, {-1, 1, 0}}}) {
      Vertex v{};
      v.position = corner;
      v.object_id = 8;
      scene.vertices.push_back(v);
    }
  }
  if (frame.rapids.falls && scene.caster_draws < scene.draws.size()) {
    for (unsigned i = 0; i < 6; ++i) {
      auto corner = scene.vertices[next->spray_first + i];
      corner.object_id = 10;
      scene.vertices.push_back(corner);
    }
    for (unsigned j = 0; j < Sph::segments; ++j) {
      for (unsigned i = 0; i < 6; ++i) {
        auto corner = scene.vertices[next->spray_first + i];
        corner.object_id = 9;
        const auto row = float(j) + .5F * (1 + corner.position.y);
        corner.position.y = row / float(Sph::segments);
        corner.uv[0] = std::max(0.F, row - 1) / float(Sph::segments - 1);
        scene.vertices.push_back(corner);
      }
    }
  }
  const auto vertices = std::as_bytes(std::span(scene.vertices));
  const auto indices = std::as_bytes(std::span(scene.indices));
  next->index_offset = vertices.size();
  next->transfer->create(vertices.size() + indices.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::upload);
  next->transfer->upload(vertices);
  next->transfer->upload(indices, next->index_offset);
  constexpr VkBufferUsageFlags input =
      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  next->vertices.create(next->transfer->size_bytes, input | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        Buffer::Memory::local);
  upload_buffer(next->bounds, scene.draws, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  // Two float4s for the local water plane and one indexed mirror command.
  next->medium.create(32 + sizeof(VkDrawIndexedIndirectCommand),
                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                      Buffer::Memory::upload);
  next->commands.create(scene.draws.size() * sizeof(VkDrawIndexedIndirectCommand),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                        Buffer::Memory::readback);
  if (next->mirror_level && !mirror_) {
    mirror_ = std::make_unique<Mirror>(gpu, mirror_extent);
  } else if (!next->mirror_level) {
    mirror_.reset();
  }
  if (grass) {
    if (!grass_draw_) {
      graphics_pipeline(Pass::grass, grass_draw_);
    }
    if (!grass_shadow_) {
      graphics_pipeline(Pass::grass_shadow, grass_shadow_);
    }
    if (!frame.terrain.direct_grass) {
      if (!grass_cull_) {
        grass_cull_ = compute_pipeline("grassCull", spirv::grassCull);
      }
      if (!grass_compact_) {
        grass_compact_ = compute_pipeline("grassCompact", spirv::grassCompact);
      }
    }
    next->grass = std::make_unique<GrassBuffers>(gpu, *frame.meadow, frame.terrain.direct_grass);
  }
  if (next->caster_draws < next->draw_count) {
    if (frame.rapids.falls && !mist_pipeline_) {
      graphics_pipeline(Pass::mist, mist_pipeline_);
    }
    if (!reflect_) {
      graphics_pipeline(Pass::reflection, reflect_);
    }
    auto& liquid = field ? water_pipeline_ : lake_pipeline_;
    if (!liquid) {
      graphics_pipeline(field ? Pass::water : Pass::lake, liquid);
    }
    if (!water_) {
      water_ = std::make_unique<Water>(gpu, extent);
    }
    water_->bound(
        std::span(scene.vertices).first(next->spray_first).subspan(scene.caster_vertices));
    next->water_low = water_->low;
    next->water_high = water_->high;
  } else {
    water_.reset();
  }
  bind_mesh(frames_[gpu.index], *next);
  mesh_ = std::move(next);
}

void ScenePass::render_depth(View view) const {
  auto& mesh_ = frames_[gpu.index].mesh;
  const auto target = attachment(shadow);
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea.extent = shadow_atlas;
  rendering.layerCount = 1;
  rendering.pDepthAttachment = &target;
  vkCmdBeginRendering(gpu.cmd(), &rendering);
  const auto flags = view.shadows;
  for (unsigned tile = 0; tile < ((flags & 2U) ? 3U : 1U); ++tile) {
    const auto x = tile * shadow_extent.width;
    const VkViewport region{static_cast<float>(x),
                            0,
                            static_cast<float>(shadow_extent.width),
                            static_cast<float>(shadow_extent.height),
                            0,
                            1};
    const VkRect2D clip{{static_cast<int>(x), 0}, shadow_extent};
    vkCmdSetViewport(gpu.cmd(), 0, 1, &region);
    vkCmdSetScissor(gpu.cmd(), 0, 1, &clip);
    view.shadows = flags | (tile << 8U);
    vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
    vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, sun_);
    // Camera-frustum culling would discard off-screen casters.
    vkCmdDrawIndexed(gpu.cmd(), mesh_->caster_indices, 1, 0, 0, 0);
    if (mesh_->cliffs) {
      mesh_->cliffs->draw(layout_, cliff_shadow_, mesh_->vertices, mesh_->index_offset, true);
    }
    if (mesh_->grass) {
      mesh_->grass->shadows(grass_shadow_);
    }
  }
  view.shadows = flags;
  vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
  vkCmdEndRendering(gpu.cmd());
}

void ScenePass::render_reflection(View view, bool air) {
  auto& slot = frames_[gpu.index];
  auto& mesh_ = slot.mesh;
  auto& water_ = slot.water;
  auto* mirror_ = air ? &water_->air : slot.mirror.get();
  const auto size = mirror_->color.dimensions;
  viewport(gpu.cmd(), size);
  // Keep the reflection independent of the preceding frame's sampled scene depth.
  ImageTransitions targets;
  targets.add(mirror_->color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true);
  targets.add(mirror_->depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, true);
  targets.issue(gpu.cmd());
  const auto color = attachment(mirror_->color);
  auto z = attachment(mirror_->depth);
  z.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea.extent = size;
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &color;
  rendering.pDepthAttachment = &z;
  // Brush controls are unused in optical views. Select the upper hemisphere
  // separately from the reverse mirror, even with reflection disabled.
  view.brush_tool = air ? 1U : 0U;
  const auto region = air || mesh_->field ? VkRect2D{{}, size} : water_->footprint(view, true);
  view.shadows |= view.shadows ? 8U : 0U;
  view.terrain_flags |= 1U << 31U; // Mirror projection only.
  view.eye.z = 2.0F * view.mirror_level - view.eye.z;
  view.up.z = -view.up.z;
  view.scale_x *= mirror_scale;
  view.scale_y *= mirror_scale;
  view.forward.z = -view.forward.z;
  vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
  vkCmdBeginRendering(gpu.cmd(), &rendering);
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, reflect_);
  vkCmdSetScissor(gpu.cmd(), 0, 1, &region);
  if (mesh_->field) {
    // The local particle level only exists on the GPU. Skip the entire
    // river mirror draw above the water without reading it back to the CPU.
    vkCmdDrawIndexedIndirect(gpu.cmd(), mesh_->medium.handle, 32, 1,
                             sizeof(VkDrawIndexedIndirectCommand));
  } else {
    vkCmdDrawIndexed(gpu.cmd(), mesh_->caster_indices, 1, 0, 0, 0);
  }
  if (air && mesh_->sph && mesh_->sph->bands()) {
    // Reuse the current solver strips in the depth-tested air hemisphere.
    vkCmdDrawIndirect(gpu.cmd(), mesh_->sph->bands(), 0, 1, sizeof(VkDrawIndirectCommand));
  }
  if (mesh_->cliffs) {
    mesh_->cliffs->draw(layout_, cliff_mirror_, mesh_->vertices, mesh_->index_offset, true);
  }
  vkCmdEndRendering(gpu.cmd());
  mirror_->color.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void ScenePass::dispatch(VkPipeline pipeline, std::uint32_t x, std::uint32_t y) const {
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  vkCmdDispatch(gpu.cmd(), x, y, 1);
}

void ScenePass::lighting_tables(const View& view) {
  const bool scan = (view.features & 1U) != 0;
  if (sky_light_ == view.toward_light && scan_ground_ == scan) {
    return;
  }
  sky.transition(VK_IMAGE_LAYOUT_GENERAL);
  dispatch(sky_pipeline_, sky_extent.width / 8, sky_extent.height / 8);
  sky.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  buffer_barrier(gpu.cmd(), coefficients,
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  dispatch(projection_, 1, 1);
  buffer_barrier(gpu.cmd(), coefficients, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  sky_light_ = view.toward_light;
  scan_ground_ = scan;
}

void ScenePass::post_process(const Frame& frame, bool contacts_enabled, bool capture) {
  const bool gtao = frame.effects.gtao, gi = frame.effects.gi;
  // All full-resolution kernels use 16 x 8 tiles. Keep the dispatches
  // in step even when the last tile extends past the image.
  const auto groups_x = (extent.width + 15) / 16;
  const auto groups_y = (extent.height + 7) / 8;
  ImageTransitions ao;
  ao.add(frames_[gpu.index].depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  for (auto index : {0U, 1U, 2U, 3U, 4U, 5U}) {
    ao.add(colors[index], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  if (history_.valid) {
    // A slot fence alone cannot retire the other flight's history read.
    // Order both RAW and WAR on the graphics queue, including after a cut.
    ao.add(frames_[1U - gpu.index].history, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ao.add(frames_[gpu.index].history, VK_IMAGE_LAYOUT_GENERAL);
    ao.add(frames_[1U - gpu.index].classes, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ao.add(frames_[gpu.index].classes, VK_IMAGE_LAYOUT_GENERAL);
  }
  if (gtao) {
    ao.add(visibility, VK_IMAGE_LAYOUT_GENERAL);
  }
  ao.issue(gpu.cmd());
  if (gtao) {
    dispatch(ao_, groups_x, groups_y);
  }
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 6);
  if (gi) {
    auto& bounce = *frames_[gpu.index].mesh->bounce;
    bounce.transition(VK_IMAGE_LAYOUT_GENERAL);
    dispatch(gi_, (bounce.dimensions.width + 7) / 8, (bounce.dimensions.height + 7) / 8);
    auto& filtered = *frames_[gpu.index].mesh->irradiance;
    ImageTransitions resolve;
    resolve.add(bounce, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    resolve.add(filtered, VK_IMAGE_LAYOUT_GENERAL);
    resolve.issue(gpu.cmd());
    dispatch(gi_resolve_, groups_x, groups_y);
    filtered.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(),
                       Device::gi_end);
  if (contacts_enabled) {
    contacts.transition(VK_IMAGE_LAYOUT_GENERAL);
    dispatch(contact_, groups_x, groups_y);
  }
  contacts.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(),
                       Device::contact_end);
  if (frame.effects.fog) {
    froxels.transition(VK_IMAGE_LAYOUT_GENERAL);
    dispatch(fog_, (fog_grid.width + 7) / 8, (fog_grid.height + 7) / 8);
  }
  froxels.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(),
                       Device::fog_end);
  ImageTransitions compose;
  compose.add(visibility, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  compose.add(final_color, VK_IMAGE_LAYOUT_GENERAL);
  // Only after GI and contacts have read the unoccluded receiver IDs
  // can composition publish the visible mist ID for TAA and capture.
  compose.add(colors[1], VK_IMAGE_LAYOUT_GENERAL);
  // The composite shader statically references both storage descriptors.
  // Initialize their layouts even on a non-capture frame. Only readback
  // (or a TAA read of radiance) takes them out of GENERAL.
  if (lighting.layout != VK_IMAGE_LAYOUT_GENERAL) {
    compose.add(lighting, VK_IMAGE_LAYOUT_GENERAL);
  }
  if (radiance.layout != VK_IMAGE_LAYOUT_GENERAL) {
    compose.add(radiance, VK_IMAGE_LAYOUT_GENERAL);
  }
  compose.issue(gpu.cmd());
  dispatch(composite_, groups_x, groups_y);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 10);
  if (history_.valid || frame.effects.bloom || frame.effects.auto_exposure) {
    radiance.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  if (history_.valid) {
    colors[1].transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    stabilized.transition(VK_IMAGE_LAYOUT_GENERAL);
    vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(reprojection_), &reprojection_);
    dispatch(temporal_, groups_x, groups_y);
    stabilized.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  if (history_.valid || frame.effects.bloom || frame.effects.auto_exposure) {
    if (!history_.valid && stabilized.handle) {
      stabilized.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    optics(frame, capture);
    dispatch(display_, groups_x, groups_y);
  } else {
    adapted_ = false;
  }
}

namespace {
std::uint32_t jitter(std::uint32_t index, std::uint32_t base) {
  float weight = 1, value = 0;
  while (index) {
    weight /= static_cast<float>(base);
    value += weight * static_cast<float>(index % base);
    index /= base;
  }
  // With 4x MSAA keep the sequence within half a pixel peak-to-peak.
  return static_cast<std::uint32_t>(std::lround((value - .5F) * 128)) & 255U;
}
std::uint64_t hash_bytes(std::uint64_t h, std::span<const std::byte> bytes) noexcept {
  for (const auto b : bytes) {
    h ^= static_cast<std::uint64_t>(b);
    h *= 1099511628211ULL;
  }
  return h;
}

std::uint64_t actor_pose_hash(const Frame& frame) noexcept {
  std::uint64_t h = 14695981039346656037ULL;
  h = hash_bytes(h, std::as_bytes(std::span{&frame.ball, 1U}));
  h = hash_bytes(h, std::as_bytes(frame.robot.joints));
  h = hash_bytes(h, std::as_bytes(frame.planks));
  return h;
}
} // namespace

void ScenePass::temporal_view(View& view, const Frame& frame) {
  if (!frame.effects.taa || frame.freeze_at_preset) {
    history_ = {};
    return;
  }
  auto& previous = history_.view;
  const auto delta = view.eye - previous.eye;
  const bool robot = frame.robot.asset && frame.effects.draw_robot;
  const auto pose_hash = actor_pose_hash(frame);
  const bool actor_moving =
      frame.snapshot.playing || (history_.valid && pose_hash != history_.actor_hash);
  const bool moving = actor_moving || frame.motion_tick != history_.tick;
  const bool camera_motion = view.eye != previous.eye || view.forward != previous.forward;
  const bool changed = moving || camera_motion;
  const bool reuse =
      changed && history_.valid && dot(delta, delta) < 1.F &&
      dot(view.forward, previous.forward) > .94F && view.scale_y == previous.scale_y &&
      dot(view.toward_light, previous.toward_light) > .999998F &&
      view.features == previous.features && view.terrain_flags == previous.terrain_flags &&
      // Preserve history during a gradual fade but reject cuts and mode toggles.
      (view.shadows & 1023U) == (previous.shadows & 1023U) &&
      std::abs(int(view.shadows >> 10U) - int(previous.shadows >> 10U)) <= 4 &&
      frame.snapshot.revision == history_.revision &&
      frames_[1U - gpu.index].mesh->hash == frame.snapshot.world_hash &&
      frame.snapshot.playing == history_.playing && history_.grass == bool(frame.meadow) &&
      history_.robot == robot && frame.motion_tick >= history_.tick &&
      frame.motion_tick - history_.tick <= 8;
  const auto phase = reuse ? history_.phase % 16U + 1U : 0U;
  // Fold inverse current projection, camera delta and previous projection
  // into three rows once per frame. No per-pixel camera buffer fetch.
  const auto row = [&](Vec3 axis) -> Reprojection::Row {
    return {{dot(view.right, axis) / view.scale_x, -dot(view.up, axis) / view.scale_y,
             dot(view.forward, axis)},
            dot(delta, axis)};
  };
  reprojection_ = {row(previous.right * previous.scale_x),
                   row(previous.up * (-previous.scale_y)),
                   row(previous.forward),
                   view.near_clip,
                   view.far_clip,
                   view.image_size,
                   0};
  history_ = {view,
              frame.motion_tick,
              pose_hash,
              frame.snapshot.revision,
              phase,
              true,
              frame.snapshot.playing,
              bool(frame.meadow),
              robot};
  view.features |= 512U | (actor_moving ? 2048U : 0U);
  if (reuse) {
    view.features |= 1024U;
    // At rest MSAA already resolves subpixel coverage. Moving a static
    // silhouette across sample zero would alternate foreground/background
    // depth and reject its own history every Halton cycle.
    const bool split = (view.terrain_flags & (1U << 31U)) &&
                       std::abs(view.eye.z - view.mirror_level) <=
                           near_m * (1.F + 1.F / view.scale_x + 1.F / view.scale_y);
    if (!split && (camera_motion || samples_ == VK_SAMPLE_COUNT_1_BIT)) {
      view.features |= (jitter(phase, 2) << 16U) | (jitter(phase, 3) << 24U);
    }
    ++gpu.metrics.taa_frames;
  } else {
    ++gpu.metrics.taa_resets;
  }
  reprojection_.features = view.features | (!frame.river_rocks.empty() ? 16384U : 0U) |
                           (camera_motion ? 0U : 4096U) |
                           (samples_ == VK_SAMPLE_COUNT_1_BIT ? 8192U : 0U);
}

void ScenePass::record(const Frame& frame, bool capture) {
  auto& mesh_ = frames_[gpu.index].mesh;
  auto& water_ = frames_[gpu.index].water;
  auto& set_ = frames_[gpu.index].descriptors;
  auto view = view_constants(frame, mesh_->draw_count, mesh_->relief);
  view.image_size = (extent.width << 16U) | extent.height;
  view.scale_x =
      view.scale_y * static_cast<float>(extent.height) / static_cast<float>(extent.width);

  capture_water_ = capture && water_ && frame.terrain.water_probe;
  if (water_) {
    if (!mesh_->field) {
      water_->update(frame.motion_tick, frame.terrain.wind);
      if (const auto level = water_->lake_at_eye(frame)) {
        view.terrain_flags |= 1U << 31U; // A lake triangle is available to cullMain.
        view.mirror_level = *level;
      }
    }
    if (capture_water_) {
      water_->probe();
    }
  }
  if (mesh_->grass) {
    if (frame.terrain.transmission) {
      view.terrain_flags |= 16U;
    }
    mesh_->grass->prepare(view, *frame.meadow, capture);
  }
  if (mesh_->crests) {
    view.terrain_flags |= 8192U;
  }
  if (mesh_->waves) {
    view.terrain_flags |= 4096U;
  }
  if ((view.shadows & 2U) && view.shadow_radius == 46.F && mesh_->static_height) {
    view.shadows |= overhead_weight(view, *mesh_->static_height) << 10U;
  }
  if (frame.effects.spray_layer && mesh_->sph && mesh_->sph->bands()) {
    view.terrain_flags |= 1U << 27U;
  }
  if (mesh_->cliffs) {
    view.terrain_flags |= 1U << 30U;
  }
  if (mesh_->cliffs && frame.effects.meshlet_debug) {
    view.terrain_flags |= 1U << 29U;
  }
  temporal_view(view, frame);
  // A first splash changes individual samples, not the camera history.
  // Keep the images resident across that transition, even on dry ticks.
  const bool disturbed = mesh_->waves && water_ && frame.waves->active();
  if (disturbed) {
    view.terrain_flags |= 16384U;
    if (mesh_->ball_draw < mesh_->draw_count && !frame.robot.asset) {
      view.terrain_flags |= 32768U;
    }
  }
  if (view.shadows && (view.terrain_flags & 1U)) {
    // At this azimuth the projected ground spans +/-44.8 m. Keep the
    // .6% PCF guard inside the 46 m radius while following the eye.
    // Quantize the centre, never the individual caster/receiver vertices.
    const auto right = unit(cross(view.toward_light * -1.F, {0, 0, 1}));
    const auto up = cross(right, view.toward_light * -1.F);
    const Vec3 ground{view.eye.x, view.eye.y, 0};
    const auto snap = [&](float distance) {
      const auto step = 2.F * view.shadow_radius / static_cast<float>(shadow_extent.width);
      return static_cast<std::uint32_t>(std::lround(std::clamp(distance, -.85F, .85F) / step)) &
             255U;
    };
    view.shadows |= (snap(dot(ground, right)) << 16U) | (snap(-dot(ground, up)) << 24U);
  }
  if (capture) {
    view.features |= 64U;
  }
  // Reading back depth and IDs must not change the editor's color image.
  view.brush_x = frame.brush.x;
  view.brush_y = frame.brush.y;
  view.brush_radius = frame.brush.radius_m;
  view.brush_tool = static_cast<std::uint32_t>(frame.brush.tool);
  if (mesh_->poses.handle) {
    if (mesh_->ball_draw < mesh_->draw_count && !(frame.ball.radius_or_bend_m > 0)) {
      fail(3, "MISSING_POSE", "A rolling ball requires a sampled rigid transform");
    }
    mesh_->transforms.front() = frame.ball;
    const auto planks = frame.planks.empty() || !mesh_->bridges
                            ? std::span<const RigidTransform>(mesh_->rest)
                            : frame.planks;
    if (planks.size() != mesh_->rest.size()) {
      fail(3, "MISSING_POSE", "Expected one rigid transform per plank");
    }
    std::size_t slot = 1;
    for (auto pose : planks) {
      if (!frame.terrain.bending && pose.radius_or_bend_m > 0) {
        pose.radius_or_bend_m = 0;
      }
      mesh_->transforms[slot++] = pose;
    }
    if (frame.robot.joints.size() != mesh_->transforms.size() - slot) {
      fail(3, "MISSING_POSE", "Incorrect rigid palette size");
    }
    for (const auto& joint : frame.robot.joints) {
      mesh_->transforms[slot++] = joint;
    }
    mesh_->poses.upload(std::as_bytes(std::span(mesh_->transforms)));
  }
  capture_landscape_ = (view.terrain_flags & 1U) != 0;
  gpu.flights[gpu.index].time_fog = frame.effects.fog;
  gpu.flights[gpu.index].time_contacts = (view.shadows & 4U) != 0;
  gpu.flights[gpu.index].time_gi = frame.effects.gi;
  gpu.flights[gpu.index].time_grass = mesh_->grass != nullptr;
  vkCmdResetQueryPool(gpu.cmd(), gpu.times(), 0, Device::query_count);
  // Use the same queue boundary as the final sample. TOP_OF_PIPE can
  // otherwise charge the end of the preceding flight to this frame's cull.
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 0);
  vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
  gpu.flights[gpu.index].profile = !mesh_->sph || capture || frame.water_audit;
  gpu.flights[gpu.index].sph_queries = 0;
  gpu.flights[gpu.index].time_field = mesh_->field || disturbed;
  if (water_) {
    water_->airborne = 0;
    if (disturbed || (frame.waves && mesh_->field)) {
      water_->upload_waves(frame, *mesh_);
    } else if (mesh_->waves && mesh_->waves->image.layout == VK_IMAGE_LAYOUT_UNDEFINED) {
      mesh_->waves->image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (disturbed) {
      vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 14);
    }
  }
  if (mesh_->field) {
    if (mesh_->sph) {
      const auto datum = static_cast<float>(frame.overwash->datum_m);
      const std::array<float, 4> mapping{mesh_->grid.x, mesh_->grid.y, mesh_->grid.z, datum};
      water_->wind.upload(std::as_bytes(std::span(mapping)));
      const std::array<float, 4> control{float(frame.motion_tick % 30) / 30.F,
                                         frame.rapids.sediment, float(frame.motion_tick) / 60.F,
                                         frame.contact_offset_m};
      water_->wind.upload(std::as_bytes(std::span(control)), sizeof(mapping));
      if (!frame.river_rocks.empty()) {
        const std::array<float, 4> solid{
            frame.water_sill_m, frame.downstream_sill_m.value_or(frame.water_sill_m), 0, 0};
        water_->wind.upload(std::as_bytes(std::span(solid)), sizeof(mapping) + sizeof(control));
      }
      water_->low.z = datum - 1024;
      water_->high.z = datum + 2024;
      const std::array sphere{water_->low.x, water_->low.y, datum, 2048.F};
      mesh_->bounds.upload(std::as_bytes(std::span(sphere)), mesh_->caster_draws * sizeof(Draw));
      mesh_->sph->record(frame, mesh_->field->image, capture && frame.water_audit,
                         mesh_->spray_first + 6);
      vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
    } else {
      water_->upload_field(*frame.overwash, *mesh_);
    }
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 14);
  }
  if (mesh_->transfer) {
    const VkBufferCopy copy{0, 0, mesh_->vertices.size_bytes};
    vkCmdCopyBuffer(gpu.cmd(), mesh_->transfer->handle, mesh_->vertices.handle, 1, &copy);
    buffer_barrier(gpu.cmd(), mesh_->vertices, VK_PIPELINE_STAGE_2_COPY_BIT,
                   VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
                   VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT);
  }
  if (mesh_->texture && mesh_->texture->transfer) {
    auto& texture = *mesh_->texture;
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {mesh_->model->width, mesh_->model->height, 1};
    texture.image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(gpu.cmd(), texture.transfer->handle, texture.image.handle,
                           texture.image.layout, 1, &copy);
    texture.image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  if (mesh_->robot_maps && mesh_->robot_maps->transfer) {
    auto& maps = *mesh_->robot_maps;
    std::array<VkBufferImageCopy, RobotAsset::mip_count> copies{};
    VkDeviceSize offset = 0;
    for (std::uint32_t mip = 0; mip < copies.size(); ++mip) {
      const auto side = RobotAsset::map_side >> mip;
      copies[mip].bufferOffset = offset;
      copies[mip].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
      copies[mip].imageExtent = {side, side, 1};
      offset += VkDeviceSize{side} * side * 4;
    }
    maps.image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(gpu.cmd(), maps.transfer->handle, maps.image.handle, maps.image.layout,
                           copies.size(), copies.data());
    maps.image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  upload_materials();
  upload_ground_pack();
  upload_river();
  if (mesh_->wind_obstacles) {
    mesh_->wind_obstacles->upload(gpu.cmd());
  }
  if (materials_) {
    frames_[gpu.index].material_upload = std::move(materials_->transfer);
  }
  auto& slot = frames_[gpu.index];
  slot.wind_probe_count =
      capture ? std::min(frame.wind_probes.size(), WindObstacles::max_probes) : 0U;
  if (mesh_->wind_obstacles) {
    pack_wind_schedule(frame, mesh_->wind_obstacles->domain, slot.wind_schedule,
                       ground_pack_ != nullptr);
  }
  vkCmdBindDescriptorSets(gpu.cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set_, 0,
                          nullptr);
  lighting_tables(view);
  slot.wind_volume.begin_attachment(VK_IMAGE_LAYOUT_GENERAL);
  vkCmdBindPipeline(gpu.cmd(), VK_PIPELINE_BIND_POINT_COMPUTE, wind_field_);
  vkCmdDispatch(gpu.cmd(), WindObstacles::vol_xy / 8, WindObstacles::vol_xy / 8,
                WindObstacles::vol_z / 4);
  slot.wind_volume.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  if (slot.wind_probe_count > 0) {
    buffer_barrier(gpu.cmd(), slot.wind_probes, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                   VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                   VK_ACCESS_2_HOST_READ_BIT);
  }
  if (mesh_->grass) {
    mesh_->grass->upload();
  }
  if (mesh_->cliffs) {
    mesh_->cliffs->classify(view, frame.effects, layout_, classify_,
                            samples_ == VK_SAMPLE_COUNT_1_BIT);
  }
  dispatch(cull_, (mesh_->draw_count + 63) / 64, 1);
  buffer_barrier(gpu.cmd(), mesh_->medium, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                     VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                     VK_ACCESS_2_HOST_READ_BIT);
  const bool local_lake = (view.terrain_flags & (1U << 31U)) != 0;
  view.terrain_flags &= ~(1U << 31U);
  vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
  buffer_barrier(gpu.cmd(), mesh_->commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                 VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);

  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 1);
  if (mesh_->grass) {
    mesh_->grass->cull(grass_cull_, grass_compact_, capture);
    vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 11);
  }
  constexpr VkDeviceSize offset = 0;
  vkCmdBindVertexBuffers(gpu.cmd(), 0, 1, &mesh_->vertices.handle, &offset);
  vkCmdBindIndexBuffer(gpu.cmd(), mesh_->vertices.handle, mesh_->index_offset,
                       VK_INDEX_TYPE_UINT32);
  vkCmdBindDescriptorSets(gpu.cmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0,
                          nullptr);
  if (frame.shadows) {
    shadow.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
    render_depth(view);
  }
  shadow.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 2);
  if (mesh_->mirror_level) {
    if (!local_lake) {
      view.mirror_level = *mesh_->mirror_level;
    }
    view.terrain_flags |= 8U;
    render_reflection(view, false);
  }
  if (water_) {
    // Rivers use the same GPU predicate as the reverse mirror. A dry lake
    // view never samples this map and needs only a valid descriptor layout.
    if (mesh_->field || (local_lake && view.eye.z <= view.mirror_level + view.near_clip)) {
      render_reflection(view, true);
    } else {
      water_->air.color.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    vkCmdPushConstants(gpu.cmd(), layout_, stages, 0, sizeof(view), &view);
  }
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 3);
  for (auto& color : colors) {
    color.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  }
  auto& depth = frames_[gpu.index].depth;
  depth.begin_attachment(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  if (samples_ != VK_SAMPLE_COUNT_1_BIT) {
    for (auto& color : msaa_colors_) {
      color.transition(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    msaa_depth_.transition(VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
  }
  viewport(gpu.cmd(), extent);
  const bool contacts_enabled = (view.shadows & 4U) != 0;
  render_scene(view, capture, frame.effects.gtao || frame.effects.gi || contacts_enabled);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 5);
  if (mesh_->cliffs) {
    mesh_->cliffs->readback();
  }
  post_process(frame, contacts_enabled, capture);
  vkCmdWriteTimestamp2(gpu.cmd(), VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu.times(), 7);
  final_color.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  if (capture) {
    read_optics(frame.effects);
    captured_ = frame.effects;
    captured_.taa = history_.valid;
    if (captured_.taa) {
      auto& decisions = frames_[gpu.index].classes;
      decisions.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      decisions.copy_to(staging, 12 * plane_bytes);
    }
    // RGBA16F needs an eight-byte aligned offset even at odd pixel counts.
    radiance.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    radiance.copy_to(staging, 0);
    if (mesh_->irradiance) {
      mesh_->irradiance->transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      mesh_->irradiance->copy_to(staging, 10 * plane_bytes);
    }
    final_color.copy_to(staging, 2 * plane_bytes);
    if (contacts_enabled) {
      contacts.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      contacts.copy_to(staging, 9 * plane_bytes);
    }
    if (capture_water_) {
      water_->depth.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      water_->ids.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      water_->readback();
    }
    const std::array planes{&colors[1], &colors[2], &colors[3], &lighting, &depth, &colors[4]};
    for (std::size_t i = 0; i < planes.size(); ++i) {
      planes[i]->transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      planes[i]->copy_to(staging, (i + 3) * plane_bytes);
    }
    buffer_barrier(gpu.cmd(), staging, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
}

void ScenePass::finish(const placement::MeadowInstancePacker* meadow, Readback* output) {
  auto& mesh_ = frames_[gpu.index].mesh;
  auto& water_ = frames_[gpu.index].water;
  gpu.metrics.meshlets = mesh_->cliffs ? mesh_->cliffs->results() : MeshletMetrics{};
  gpu.metrics.grass = {};
  mesh_->transfer.reset();
  if (mesh_->wind_obstacles) {
    mesh_->wind_obstacles->transfer.reset();
  }
  if (mesh_->texture) {
    mesh_->texture->transfer.reset();
  }
  if (mesh_->robot_maps) {
    mesh_->robot_maps->transfer.reset();
  }
  frames_[gpu.index].material_upload.reset();
  frames_[gpu.index].ground_upload.reset();
  frames_[gpu.index].river_upload.reset();
  gpu.metrics.visible_draws = 0;
  gpu.metrics.ball_visible = false;
  gpu.metrics.flow_count = 0;
  if (mesh_->sph) {
    mesh_->sph->collect_flow(gpu.metrics);
  }
  if (!gpu.current().profile) {
    return;
  }
  mesh_->commands.invalidate();
  const auto* bytes = static_cast<const std::byte*>(mesh_->commands.mapped);
  for (std::uint32_t i = 0; i < mesh_->draw_count; ++i) {
    VkDrawIndexedIndirectCommand command{};
    std::memcpy(&command, bytes + i * sizeof(command), sizeof(command));
    if (command.instanceCount != 0 && command.indexCount != 0) {
      ++gpu.metrics.visible_draws;
      gpu.metrics.ball_visible |= mesh_->ball_draw == i;
    }
  }
  if (!output) {
    if (mesh_->grass) {
      mesh_->grass->finish(meadow, nullptr);
    }
    return;
  }
  if (mesh_->sph) {
    mesh_->sph->unpack(*output);
  }
  output->wind_probes.clear();
  if (frames_[gpu.index].wind_probe_count > 0) {
    frames_[gpu.index].wind_probes.invalidate();
    output->wind_probes.resize(frames_[gpu.index].wind_probe_count);
    std::memcpy(output->wind_probes.data(), frames_[gpu.index].wind_probes.mapped,
                output->wind_probes.size() * sizeof(std::array<float, 4>));
  }
  output->cols = extent.width;
  output->rows = extent.height;
  staging.invalidate();
  output->far_clip = captured_.horizon ? horizon_m : far_m;
  mesh_->medium.invalidate();
  const auto* medium = static_cast<const float*>(mesh_->medium.mapped);
  output->water_level_m = medium[3] > 0 ? std::optional{medium[0]} : std::nullopt;
  output->taa_classes.clear();
  output->taa_decisions.clear();
  if (captured_.taa) {
    const auto* tags = static_cast<const std::uint32_t*>(staging.mapped) + 3 * plane_bytes;
    output->taa_decisions.resize(plane_bytes / sizeof(std::uint32_t));
    output->taa_classes.assign(tags, tags + output->taa_decisions.size());
    std::ranges::transform(std::span(tags, output->taa_decisions.size()),
                           output->taa_decisions.begin(),
                           [](auto v) { return static_cast<std::uint8_t>(v & 127U); });
  }
  meter_readback.invalidate();
  // Count dispatched levels only when their terminal samples reached
  // readback. A missing slice or a non-finite transmittance cannot pass.
  const auto* optics_data = static_cast<const std::uint16_t*>(meter_readback.mapped);
  output->fog_froxels = output->bloom_levels = 0;
  if (captured_.fog) {
    for (unsigned i = 1; i <= fog_slices; ++i) {
      if (optics_data[4 * i + 3] <= 0x3c00U) {
        output->fog_froxels += fog_grid.width * fog_grid.height;
      }
    }
    if (optics_data[7] != 0x3c00U || optics_data[4 * fog_slices + 3] >= 0x3c00U) {
      fail(3, "FOG_INACTIVE", "Missing extinction in volume readback");
    }
  }
  if (captured_.bloom) {
    for (unsigned i = 1; i <= bloom_levels; ++i) {
      output->bloom_levels += optics_data[4 * (fog_slices + i) + 3] == 0x3c00U ? 1U : 0U;
    }
  }
  output->exposure = 1;
  output->exposure_samples = 0;
  if (captured_.auto_exposure) {
    const auto* values = static_cast<const float*>(meter_readback.mapped);
    output->exposure = values[0];
    output->exposure_samples = static_cast<std::uint32_t>(values[1]);
  }
  output->gi_pixels = 0;
  if (mesh_->irradiance) {
    const auto* samples = static_cast<const std::uint16_t*>(staging.mapped) + 5 * plane_bytes;
    for (std::size_t i = 0; i < plane_bytes; i += 4) {
      output->gi_pixels +=
          (samples[i] != 0 || samples[i + 1] != 0 || samples[i + 2] != 0) ? 1U : 0U;
    }
  }
  read_plane(staging, 2, output->rgba);
  read_plane(staging, 3, output->ids);
  if (mesh_->grass) {
    mesh_->grass->finish(meadow, output);
  } else {
    output->grass = {};
    output->grass_ids.clear();
    output->grass_rows.clear();
    output->grass_tips.clear();
    output->grass_drawn.clear();
    output->grass_reference.clear();
    output->grass_detail_drawn.clear();
    output->grass_detail_reference.clear();
  }
  // Placement IDs always have bit 30 set. The two fixed surface IDs leave
  // room for sample-matched diagnostics without a seventh MSAA attachment.
  output->opaque_ids.clear();
  output->opaque_depth_m.clear();
  output->water_optics.clear();
  if (capture_water_) {
    water_->unpack(*output);
  }
  if (gpu.flights[gpu.index].time_contacts) {
    read_plane(staging, 9, output->contacts);
  } else {
    output->contacts.clear();
  }
  output->thin_spray_contacts = 0;
  output->terrain.clear();
  output->cluster_coverage.clear();
  if (mesh_->cliffs) {
    output->cluster_coverage.resize(output->ids.size());
  }
  if (capture_landscape_ || water_ || mesh_->cliffs) {
    output->terrain.resize(output->ids.size());
    for (std::size_t i = 0; i < output->ids.size(); ++i) {
      auto& id = output->ids[i];
      if ((id & 0x40000000U) == 0) {
        const auto mask = static_cast<std::uint8_t>(id >> 8U);
        const auto rock = static_cast<std::uint8_t>(id >> 16U);
        const auto raw = id;
        id &= 0xffU;
        if (id == rock_id && mesh_->cliffs) {
          const auto instance = (raw >> 8U) & 1023U;
          output->cluster_coverage[i] =
              static_cast<std::uint16_t>((instance << 3U) | ((raw >> 24U) & 7U));
        }
        if (id == 0x82U) {
          id = water_id;
        }
        if (id == terrain_id || id == rock_id || id == 10U) {
          if (id == rock_id && mesh_->cliffs) {
            output->terrain[i] = {0, 255, 0};
          } else {
            output->terrain[i] = {mask, rock, 0};
          }
          // Compose marks accumulated alpha in [0.0007, 0.05) on capture.
          if (id == 10U && (raw & (1U << 24U)) && !output->contacts.empty() &&
              (output->contacts[i] >> 24U) < 255U) {
            ++output->thin_spray_contacts;
          }
        } else if (id == water_id) {
          output->terrain[i].reactive = (raw & 0x80U) ? 255 : 0;
          output->terrain[i].reflection = (raw & 0x80000000U) ? 255 : 0;
          if (capture_water_) {
            output->water_optics[i] = raw & ~0x80U;
          }
        }
      }
    }
  }
  read_plane(staging, 4, output->albedo_roughness);
  read_plane(staging, 5, output->normals);
  read_plane(staging, 6, output->lighting);
  read_plane(staging, 7, output->depth_m);
  read_plane(staging, 8, output->geometry);
  output->linear_rgba.resize(output->ids.size() * 4);
  std::memcpy(output->linear_rgba.data(), staging.mapped, 2 * plane_bytes);
  // Invert the camera projection on the *actual* D32 samples. Zero is reserved for sky.
  const auto* spray = static_cast<const std::byte*>(staging.mapped) + 13 * plane_bytes;
  for (std::size_t i = 0; i < output->depth_m.size(); ++i) {
    auto& z = output->depth_m[i];
    if (output->ids[i] == 10U) {
      // The visible particle owns the ID, while the D32 sample still
      // represents the occluder behind this translucent layer.
      std::memcpy(&z, spray + i * sizeof(float), sizeof(float));
    } else {
      z = z == 1.0F
              ? 0.0F
              : near_m * output->far_clip / (output->far_clip - z * (output->far_clip - near_m));
    }
  }
}

} // namespace wind::render::detail
