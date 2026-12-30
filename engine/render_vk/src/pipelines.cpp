#include "cliffs.hpp"
#include "error.hpp"
#include "scene_pass.hpp"
#include "shaders/bloomDown.hpp"
#include "shaders/bloomUp.hpp"
#include "shaders/classifyClusters.hpp"
#include "shaders/cliffMirror.hpp"
#include "shaders/cliffPixel.hpp"
#include "shaders/cliffShadow.hpp"
#include "shaders/cliffVertex.hpp"
#include "shaders/composeMain.hpp"
#include "shaders/contactMain.hpp"
#include "shaders/cullMain.hpp"
#include "shaders/displayMain.hpp"
#include "shaders/exposureMain.hpp"
#include "shaders/fogMain.hpp"
#include "shaders/giMain.hpp"
#include "shaders/giResolve.hpp"
#include "shaders/grassCompact.hpp"
#include "shaders/grassCull.hpp"
#include "shaders/grassPixel.hpp"
#include "shaders/grassShadow.hpp"
#include "shaders/grassVertex.hpp"
#include "shaders/gtaoMain.hpp"
#include "shaders/mistMain.hpp"
#include "shaders/pixelMain.hpp"
#include "shaders/projectMain.hpp"
#include "shaders/recoverClusters.hpp"
#include "shaders/reduceDepth.hpp"
#include "shaders/reflectionMain.hpp"
#include "shaders/shadowMain.hpp"
#include "shaders/skyMain.hpp"
#include "shaders/taaMain.hpp"
#include "shaders/vertexMain.hpp"
#include "shaders/waterMain.hpp"
#include "shaders/windFieldMain.hpp"
#include "sph.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>

namespace wind::render::detail {
namespace {

struct Shader final {
  explicit Shader(VkDevice device, std::span<const std::uint32_t> code) : handle(device) {
    auto spec = info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    spec.codeSize = code.size_bytes();
    spec.pCode = code.data();
    check(vkCreateShaderModule(device, &spec, nullptr, &shader), "Create Slang shader module");
  }
  ~Shader() {
    vkDestroyShaderModule(handle, shader, nullptr);
  }
  Shader(const Shader&) = delete;
  Shader& operator=(const Shader&) = delete;
  Shader(Shader&&) = delete;
  Shader& operator=(Shader&&) = delete;
  [[nodiscard]] VkPipelineShaderStageCreateInfo stage(VkShaderStageFlagBits type,
                                                      const char* entry) const {
    return {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage = type,
            .module = shader,
            .pName = entry,
            .pSpecializationInfo = nullptr};
  }
  VkDevice handle;
  VkShaderModule shader{};
};

} // namespace

namespace {
constexpr unsigned material_slots = 32;
constexpr unsigned disp_slots = 4;
static_assert(river_materials.size() <= material_slots);
constexpr auto sampled = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
constexpr auto buffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto sampler_type = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr std::array types{
    buffer,  buffer,  sampled, sampler_type, sampled,      sampled, sampled, sampled, sampler_type,
    storage, sampled, buffer,  buffer,       sampled,      sampled, storage, sampled, sampled,
    sampled, storage, storage, storage,      sampled,      sampled, sampled, buffer,  sampled,
    buffer,  buffer,  buffer,  buffer,       buffer,       buffer,  sampled, sampled, sampled,
    buffer,  sampled, buffer,  sampled,      storage,      sampled, sampled, sampled, buffer,
    sampled, sampled, buffer,  storage,      sampled,      storage, sampled, storage, sampled,
    sampled, storage, storage, sampled,      sampler_type, storage, sampled, buffer,  buffer,
    storage, sampled, storage, buffer,       buffer,       sampled, storage, sampled, sampled,
    sampled, buffer,  buffer,  sampled};
} // namespace

void ScenePass::create_descriptors() {
  std::array<VkDescriptorSetLayoutBinding, types.size()> spec{};
  for (std::uint32_t i = 0; i < types.size(); ++i) {
    VkShaderStageFlags access = VK_SHADER_STAGE_COMPUTE_BIT;
    if ((i == 45 || i == 46 || i == 75) || (i >= 2 && i <= 7) || i == 68 || i == 24 || i == 26 ||
        (i >= 33 && i <= 37)) {
      access = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    if (i == 2 || i == 3) {
      access |= VK_SHADER_STAGE_COMPUTE_BIT;
    }
    if (i == 8 || i == 10 || i == 12 || i == 25) {
      access |= VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    if (i == 8 || i == 25 || i == 27 || i == 28 || i == 29 || i == 38) {
      access |= VK_SHADER_STAGE_VERTEX_BIT;
    }
    if (i == 44) {
      access = VK_SHADER_STAGE_VERTEX_BIT;
    }
    if (i == 43 || i == 36 || i == 58 || i == 67 || i == 70 || i == 73) {
      access = stages;
    }
    const std::uint32_t count = (i == 45 || i == 46) ? material_slots : i == 75 ? disp_slots : 1U;
    spec[i] = {i, types[i], count, access, nullptr};
  }
  auto binding =
      info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  binding.bindingCount = spec.size();
  binding.pBindings = spec.data();
  check(vkCreateDescriptorSetLayout(gpu.handle, &binding, nullptr, &bindings_), "Scene bindings");
  std::array<VkDescriptorPoolSize, 4> sizes{
      {{buffer, 0}, {sampled, 0}, {sampler_type, 0}, {storage, 0}}};
  for (auto& size : sizes) {
    for (const auto& item : spec) {
      if (item.descriptorType == size.type) {
        size.descriptorCount += Device::flight_count * item.descriptorCount;
      }
    }
  }
  auto pool = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  pool.maxSets = Device::flight_count;
  pool.poolSizeCount = sizes.size();
  pool.pPoolSizes = sizes.data();
  check(vkCreateDescriptorPool(gpu.handle, &pool, nullptr, &pool_), "Scene descriptor pool");
  auto allocate = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  allocate.descriptorPool = pool_;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &bindings_;
  for (auto& slot : frames_) {
    check(vkAllocateDescriptorSets(gpu.handle, &allocate, &slot.descriptors),
          "Scene descriptor set");
  }
  auto sampler = info<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
  sampler.magFilter = VK_FILTER_LINEAR;
  sampler.minFilter = VK_FILTER_LINEAR;
  sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.compareEnable = VK_TRUE;
  sampler.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
  check(vkCreateSampler(gpu.handle, &sampler, nullptr, &sampler_), "Comparison sampler");
  sampler.compareEnable = VK_FALSE;
  check(vkCreateSampler(gpu.handle, &sampler, nullptr, &clamp_), "Post sampler");
  sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  sampler.maxLod = static_cast<float>(assets::mip_count - 1);
  sampler.anisotropyEnable = gpu.anisotropy ? VK_TRUE : VK_FALSE;
  sampler.maxAnisotropy = std::min(8.0F, gpu.properties.limits.maxSamplerAnisotropy);
  check(vkCreateSampler(gpu.handle, &sampler, nullptr, &linear_), "Material sampler");
}

void ScenePass::bind_mesh(const Resources& slot, const Mesh& mesh) const {
  auto& water_ = slot.water;
  auto& mirror_ = slot.mirror;
  auto& set_ = slot.descriptors;
  std::array<VkWriteDescriptorSet, types.size()> writes{};
  std::array<VkDescriptorBufferInfo, types.size()> buffers{};
  std::array<VkDescriptorImageInfo, types.size()> images{};
  for (std::uint32_t i = 0; i < writes.size(); ++i) {
    auto& write = writes[i];
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set_;
    write.dstBinding = i;
    write.descriptorCount = 1;
    write.descriptorType = types[i];
    if (types[i] == buffer) {
      write.pBufferInfo = &buffers[i];
    } else {
      write.pImageInfo = &images[i];
    }
  }
  buffers[66] = buffers[67] = {mesh.medium.handle, 0, VK_WHOLE_SIZE};
  buffers[0] = {mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[25] = {mesh.poses.handle ? mesh.poses.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[1] = {mesh.commands.handle, 0, VK_WHOLE_SIZE};
  buffers[27] = {mesh.grass ? mesh.grass->instances.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[38] = {mesh.grass ? mesh.grass->bends.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[28] = {mesh.grass ? mesh.grass->visible.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  const bool indirect = mesh.grass && !mesh.grass->direct;
  buffers[29] = {mesh.grass ? mesh.grass->parameters.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[30] = {indirect ? mesh.grass->runs.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[31] = {indirect ? mesh.grass->command.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[32] = {indirect ? mesh.grass->tips.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  buffers[11] = buffers[12] = {coefficients.handle, 0, VK_WHOLE_SIZE};
  images[3].sampler = sampler_;
  images[8].sampler = linear_;
  const auto image = [&](std::size_t binding, const Image& resource) {
    images[binding].imageView = resource.view;
    images[binding].imageLayout = types[binding] == storage
                                      ? VK_IMAGE_LAYOUT_GENERAL
                                      : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  };
  image(2, shadow);
  image(52, contacts);
  image(53, contacts);
  // When the scan is absent no material maps are allocated or fetched. The
  // statically declared slots must still reference a valid sampled image.
  for (std::size_t i = 0; i < assets::maps.size(); ++i) {
    if (materials_ && materials_->images[i]) {
      image(4 + i, *materials_->images[i]);
    } else if (ground_pack_ && i == 2) {
      image(6, *ground_pack_->path_color);
    } else if (ground_pack_ && i == 3) {
      image(7, *ground_pack_->path_normal);
    } else {
      image(4 + i, sky);
    }
  }
  image(9, sky);
  image(10, sky);
  image(13, slot.depth);
  image(14, colors[4]);
  image(15, visibility);
  image(16, visibility);
  image(17, colors[0]);
  image(18, colors[5]);
  image(19, final_color);
  image(20, lighting);
  image(21, radiance);
  image(22, colors[3]);
  image(23, colors[2]);
  image(26, mesh.texture ? mesh.texture->image : sky);
  image(24, mirror_ ? mirror_->color : sky);
  image(68, water_ ? water_->air.color : sky);
  image(33, water_ ? water_->direct : sky);
  image(34, water_ ? water_->indirect : sky);
  image(35, water_ ? water_->depth : shadow);
  buffers[36] = {water_ ? water_->wind.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  image(37, mesh.robot_maps ? mesh.robot_maps->image : sky);
  buffers[44] = {mesh.sph && mesh.sph->bands() ? mesh.sph->bands() : mesh.bounds.handle, 0,
                 VK_WHOLE_SIZE};
  image(43, mesh.field ? mesh.field->image : mesh.waves ? mesh.waves->image : sky);
  // Fully populate both tables before the slot is submitted. The shader
  // only addresses verified rows. No partially-bound or live updates.
  std::array<std::array<VkDescriptorImageInfo, material_slots>, 2> table{};
  for (unsigned i = 0; i < table.size(); ++i) {
    auto& binding = writes[45 + i];
    binding.descriptorCount = material_slots;
    binding.pImageInfo = table[i].data();
    for (unsigned j = 0; j < material_slots; ++j) {
      const Image* map = &sky;
      if (river_ && j < river_materials.size() && river_->maps[i][j]) {
        map = river_->maps[i][j].get();
      } else if (ground_pack_ && j >= 6 && j < 9) {
        map = (i == 0 ? ground_pack_->color[j - 6] : ground_pack_->normal[j - 6]).get();
      }
      table[i][j] = {VK_NULL_HANDLE, map->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
  }
  buffers[47] = {mesh.probes.handle ? mesh.probes.handle : mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  image(48, mesh.bounce ? *mesh.bounce : radiance);
  image(49, mesh.bounce ? *mesh.bounce : sky);
  image(50, mesh.irradiance ? *mesh.irradiance : radiance);
  image(51, mesh.irradiance ? *mesh.irradiance : sky);
  image(41, radiance);
  image(63, stabilized.handle ? stabilized : radiance);
  image(64, stabilized.handle ? stabilized : radiance);
  image(42, colors[1]);
  image(65, colors[1]);
  image(56, froxels);
  image(57, froxels);
  images[58].sampler = clamp_;
  image(59, bloom);
  image(60, bloom);
  images[60].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  buffers[61] = buffers[62] = {exposure.handle, 0, VK_WHOLE_SIZE};
  if (!mesh.wind_obstacles) {
    fail(3, "WIND_FIELD", "Missing wind obstacle volume");
  }
  image(69, slot.wind_volume);
  image(70, slot.wind_volume);
  image(71, mesh.wind_obstacles->volume);
  image(72, mesh.wind_obstacles->ground);
  buffers[73] = {slot.wind_schedule.handle, 0, VK_WHOLE_SIZE};
  buffers[74] = {slot.wind_probes.handle, 0, VK_WHOLE_SIZE};
  std::array<VkDescriptorImageInfo, disp_slots> disp_table{};
  writes[75].descriptorCount = disp_slots;
  writes[75].pImageInfo = disp_table.data();
  for (unsigned j = 0; j < disp_slots; ++j) {
    const Image& img = ground_pack_ && j < 3 ? *ground_pack_->disp[j] : sky;
    disp_table[j] = {VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }
  if (slot.history.handle) {
    static_assert(Device::flight_count == 2);
    image(39, (&slot == &frames_[0] ? frames_[1] : frames_[0]).history);
    image(40, slot.history);
    image(54, (&slot == &frames_[0] ? frames_[1] : frames_[0]).classes);
    image(55, slot.classes);
  }
  auto end = writes.end();
  if (!slot.history.handle) {
    end = std::remove_if(writes.begin(), end, [](const auto& w) {
      return w.dstBinding == 39 || w.dstBinding == 40 || w.dstBinding == 54 || w.dstBinding == 55;
    });
  }
  vkUpdateDescriptorSets(gpu.handle, static_cast<unsigned>(end - writes.begin()), writes.data(), 0,
                         nullptr);
}

void ScenePass::pipelines() {
  auto pipeline = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
  const VkPushConstantRange range{stages, 0, sizeof(View)};
  cluster_bindings_ = Cliffs::bindings(gpu);
  const std::array sets{bindings_, cluster_bindings_};
  pipeline.setLayoutCount = sets.size();
  pipeline.pSetLayouts = sets.data();
  pipeline.pushConstantRangeCount = 1;
  pipeline.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(gpu.handle, &pipeline, nullptr, &layout_), "Scene pipeline layout");
  cull_ = compute_pipeline("cullMain", spirv::cullMain);
  wind_field_ = compute_pipeline("windFieldMain", spirv::windFieldMain);
  sky_pipeline_ = compute_pipeline("skyMain", spirv::skyMain);
  projection_ = compute_pipeline("projectMain", spirv::projectMain);
  gi_resolve_ = compute_pipeline("giResolve", spirv::giResolve);
  contact_ = compute_pipeline("contactMain", spirv::contactMain);
  fog_ = compute_pipeline("fogMain", spirv::fogMain);
  down_ = compute_pipeline("bloomDown", spirv::bloomDown);
  up_ = compute_pipeline("bloomUp", spirv::bloomUp);
  meter_ = compute_pipeline("exposureMain", spirv::exposureMain);
  display_ = compute_pipeline("displayMain", spirv::displayMain);
  gi_ = compute_pipeline("giMain", spirv::giMain);
  ao_ = compute_pipeline("gtaoMain", spirv::gtaoMain);
  composite_ = compute_pipeline("composeMain", spirv::composeMain);
  graphics_pipeline(Pass::shadow, sun_);
  graphics_pipeline(Pass::scene, shade_);
}

VkPipeline ScenePass::compute_pipeline(const char* name,
                                       std::span<const std::uint32_t> code) const {
  return make_compute(gpu, layout_, name, code);
}
VkPipeline make_compute(Device& gpu, VkPipelineLayout layout_, const char* name,
                        std::span<const std::uint32_t> code) {
  const Shader shader(gpu.handle, code);
  const VkComputePipelineCreateInfo spec{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                         .pNext = nullptr,
                                         .flags = 0,
                                         .stage = shader.stage(VK_SHADER_STAGE_COMPUTE_BIT, name),
                                         .layout = layout_,
                                         .basePipelineHandle = VK_NULL_HANDLE,
                                         .basePipelineIndex = -1};
  VkPipeline result{};
  check(vkCreateComputePipelines(gpu.handle, VK_NULL_HANDLE, 1, &spec, nullptr, &result), name);
  return result;
}

void ScenePass::cliff_pipelines() {
  if (!cliff_) {
    graphics_pipeline(Pass::cliff, cliff_, spirv::cliffVertex, spirv::cliffPixel);
  }
  if (!cliff_shadow_) {
    graphics_pipeline(Pass::cliff_shadow, cliff_shadow_, spirv::cliffShadow, spirv::cliffPixel);
  }
  if (!cliff_mirror_) {
    graphics_pipeline(Pass::cliff_mirror, cliff_mirror_, spirv::cliffVertex, spirv::cliffMirror);
  }
  if (!classify_) {
    classify_ = compute_pipeline("classifyClusters", spirv::classifyClusters);
  }
  if (!recover_) {
    recover_ = compute_pipeline("recoverClusters", spirv::recoverClusters);
  }
  if (!reduce_) {
    reduce_ = compute_pipeline("reduceDepth", spirv::reduceDepth);
  }
}

void ScenePass::reload_shaders(std::span<const ShaderModule> modules) {
  // Reflection covers descriptors, strides, push constants, stage IO and
  // workgroup sizes for *every* emitted entry, including unused passes.
  constexpr std::array names{
      "composeMain",     "gtaoMain",    "cullMain",     "skyMain",        "projectMain",
      "vertexMain",      "shadowMain",  "pixelMain",    "reflectionMain", "grassVertex",
      "grassShadow",     "grassPixel",  "grassCull",    "grassCompact",   "waterMain",
      "taaMain",         "giMain",      "giResolve",    "contactMain",    "fogMain",
      "bloomDown",       "bloomUp",     "exposureMain", "displayMain",    "mistMain",
      "cliffVertex",     "cliffShadow", "cliffPixel",   "cliffMirror",    "classifyClusters",
      "recoverClusters", "reduceDepth", "windFieldMain"};
  constexpr std::array interfaces{
      spirv::composeMain_signature,     spirv::gtaoMain_signature,
      spirv::cullMain_signature,        spirv::skyMain_signature,
      spirv::projectMain_signature,     spirv::vertexMain_signature,
      spirv::shadowMain_signature,      spirv::pixelMain_signature,
      spirv::reflectionMain_signature,  spirv::grassVertex_signature,
      spirv::grassShadow_signature,     spirv::grassPixel_signature,
      spirv::grassCull_signature,       spirv::grassCompact_signature,
      spirv::waterMain_signature,       spirv::taaMain_signature,
      spirv::giMain_signature,          spirv::giResolve_signature,
      spirv::contactMain_signature,     spirv::fogMain_signature,
      spirv::bloomDown_signature,       spirv::bloomUp_signature,
      spirv::exposureMain_signature,    spirv::displayMain_signature,
      spirv::mistMain_signature,        spirv::cliffVertex_signature,
      spirv::cliffShadow_signature,     spirv::cliffPixel_signature,
      spirv::cliffMirror_signature,     spirv::classifyClusters_signature,
      spirv::recoverClusters_signature, spirv::reduceDepth_signature,
      spirv::windFieldMain_signature};
  static_assert(names.size() == ShaderModule::generation_size && interfaces.size() == names.size());
  if (modules.size() != 1 && modules.size() != names.size()) {
    fail(2, "SHADER_LAYOUT", "Incomplete set of entry points");
  }
  std::array<std::span<const std::uint32_t>, names.size()> code{};
  for (std::size_t i = 0; i < modules.size(); ++i) {
    const auto entry = std::ranges::find(modules, names[i], &ShaderModule::entry);
    if (entry == modules.end() || entry->signature != interfaces[i] || entry->code.empty() ||
        entry->code.front() != 0x07230203U) {
      fail(2, "SHADER_LAYOUT", std::string(names[i]) + ": reflected SPIR-V interface changed");
    }
    code[i] = entry->code;
  }
  const std::array targets{&composite_,      &ao_,          &cull_,
                           &sky_pipeline_,   &projection_,  &sun_,
                           &shade_,          &reflect_,     &grass_draw_,
                           &grass_shadow_,   &grass_cull_,  &grass_compact_,
                           &water_pipeline_, &temporal_,    &mist_pipeline_,
                           &lake_pipeline_,  &river_depth_, &gi_,
                           &gi_resolve_,     &contact_,     &fog_,
                           &down_,           &up_,          &meter_,
                           &display_,        &cliff_,       &cliff_shadow_,
                           &cliff_mirror_,   &classify_,    &recover_,
                           &reduce_,         &wind_field_};
  struct Swap {
    VkDevice device;
    std::array<VkPipeline, std::tuple_size_v<decltype(targets)>> handles{};
    ~Swap() {
      for (auto handle : handles) {
        if (handle) {
          vkDestroyPipeline(device, handle, nullptr);
        }
      }
    }
  } pending{gpu.handle};
  auto& next = pending.handles;
  for (std::size_t i = 0; i < std::min(modules.size(), std::size_t{5}); ++i) {
    next[i] = compute_pipeline(names[i], code[i]);
  }
  if (modules.size() > 1) {
    graphics_pipeline(Pass::shadow, next[5], code[6], code[7]);
    graphics_pipeline(Pass::scene, next[6], code[5], code[7]);
    graphics_pipeline(Pass::reflection, next[7], code[5], code[8]);
    graphics_pipeline(Pass::grass, next[8], code[9], code[11]);
    graphics_pipeline(Pass::grass_shadow, next[9], code[10], code[11]);
    next[10] = compute_pipeline(names[12], code[12]);
    next[11] = compute_pipeline(names[13], code[13]);
    graphics_pipeline(Pass::water, next[12], code[5], code[14]);
    graphics_pipeline(Pass::lake, next[15], code[5], code[14]);
    if (river_depth_) {
      graphics_pipeline(Pass::river_depth, next[16], code[5], code[7]);
    }
    if (mist_pipeline_) {
      graphics_pipeline(Pass::mist, next[14], code[5], code[24]);
    }
    for (std::size_t i = 16; i < 24; ++i) {
      next[i + 1] = compute_pipeline(names[i], code[i]);
    }
    graphics_pipeline(Pass::cliff, next[25], code[25], code[27]);
    graphics_pipeline(Pass::cliff_shadow, next[26], code[26], code[27]);
    graphics_pipeline(Pass::cliff_mirror, next[27], code[25], code[28]);
    for (std::size_t i = 29; i < names.size(); ++i) {
      next[i - 1] = compute_pipeline(names[i], code[i]);
    }
    next[13] = compute_pipeline(names[15], code[15]);
    sky_light_ = {};
  }
  history_ = {};
  // Reload drained both submissions before entering this method. No calls that can
  // fail below this point. On creation failure Swap owns only candidates.
  for (std::size_t i = 0; i < targets.size(); ++i) {
    if (next[i]) {
      std::swap(*targets[i], next[i]);
    }
  }
}

void ScenePass::graphics_pipeline(Pass pass, VkPipeline& target,
                                  std::span<const std::uint32_t> vertex,
                                  std::span<const std::uint32_t> fragment) const {
  const bool cliff =
      pass == Pass::cliff || pass == Pass::cliff_shadow || pass == Pass::cliff_mirror;
  const bool shadow_only =
      pass == Pass::cliff_shadow || pass == Pass::shadow || pass == Pass::grass_shadow;
  const bool grass = pass == Pass::grass || pass == Pass::grass_shadow;
  const bool liquid = pass == Pass::lake || pass == Pass::water || pass == Pass::mist;
  const bool main_view = pass == Pass::cliff || pass == Pass::scene || pass == Pass::river_depth ||
                         pass == Pass::grass || liquid;
  const bool reflection = pass == Pass::reflection || pass == Pass::cliff_mirror;
  if (grass && vertex.empty()) {
    vertex = shadow_only ? std::span<const std::uint32_t>(spirv::grassShadow)
                         : std::span<const std::uint32_t>(spirv::grassVertex);
    fragment = spirv::grassPixel;
  }
  if (vertex.empty()) {
    vertex = shadow_only ? std::span<const std::uint32_t>(spirv::shadowMain)
                         : std::span<const std::uint32_t>(spirv::vertexMain);
    fragment = pass == Pass::mist ? std::span<const std::uint32_t>(spirv::mistMain)
               : liquid           ? std::span<const std::uint32_t>(spirv::waterMain)
               : reflection       ? std::span<const std::uint32_t>(spirv::reflectionMain)
                                  : std::span<const std::uint32_t>(spirv::pixelMain);
  }
  const Shader vs(gpu.handle, vertex);
  const Shader fs(gpu.handle, fragment);
  std::array shaders{
      vs.stage(VK_SHADER_STAGE_VERTEX_BIT, cliff   ? (shadow_only ? "cliffShadow" : "cliffVertex")
                                           : grass ? (shadow_only ? "grassShadow" : "grassVertex")
                                                   : (shadow_only ? "shadowMain" : "vertexMain")),
      fs.stage(VK_SHADER_STAGE_FRAGMENT_BIT, cliff ? (reflection ? "cliffMirror" : "cliffPixel")
                                             : pass == Pass::mist ? "mistMain"
                                             : grass              ? "grassPixel"
                                             : liquid
                                                 ? "waterMain"
                                                 : (reflection ? "reflectionMain" : "pixelMain"))};
  constexpr VkBool32 no_field = VK_FALSE;
  constexpr VkSpecializationMapEntry entry{0, 0, sizeof(no_field)};
  const VkSpecializationInfo lake{1, &entry, sizeof(no_field), &no_field};
  if (pass == Pass::lake) {
    for (auto& stage : shaders) {
      stage.pSpecializationInfo = &lake;
    }
  }
  constexpr VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
  constexpr std::array<VkVertexInputAttributeDescription, 11> attributes{{
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
      {4, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pivot)},
      {5, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, moving)},
      {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
      {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, surface)},
      {3, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, object_id)},
      {6, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
      {7, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
      {8, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, metal)},
      {9, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, surface) + offsetof(Surface, emission)},
      {10, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, wetness_or_depth)},
  }};
  auto input = info<VkPipelineVertexInputStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
  input.vertexBindingDescriptionCount = grass ? 0U : 1U;
  input.pVertexBindingDescriptions = &binding;
  input.vertexAttributeDescriptionCount =
      grass ? 0U : (shadow_only ? 3U : static_cast<std::uint32_t>(attributes.size()));
  input.pVertexAttributeDescriptions = attributes.data();
  constexpr VkVertexInputBindingDescription corner{0, sizeof(assets::Corner),
                                                   VK_VERTEX_INPUT_RATE_VERTEX};
  constexpr std::array<VkVertexInputAttributeDescription, 4> scan{
      {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Corner, position)},
       {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(assets::Corner, normal)},
       {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(assets::Corner, uv)},
       {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(assets::Corner, tangent)}}};
  if (cliff) {
    input.pVertexBindingDescriptions = &corner;
    input.vertexAttributeDescriptionCount = shadow_only ? 1U : 4U;
    input.pVertexAttributeDescriptions = scan.data();
  }

  auto assembly = info<VkPipelineInputAssemblyStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
  assembly.topology =
      grass ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  auto view = info<VkPipelineViewportStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
  view.viewportCount = 1;
  view.scissorCount = 1;
  auto raster = info<VkPipelineRasterizationStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.lineWidth = 1.0F;
  // These scans are closed. Rasterize the exit surface for shadows so
  // a simplified caster cannot self-shadow its higher-detail entrance face.
  raster.cullMode = !cliff        ? VK_CULL_MODE_NONE
                    : shadow_only ? VK_CULL_MODE_FRONT_BIT
                                  : VK_CULL_MODE_BACK_BIT;
  // Mirroring the camera across the lake reverses projected winding.
  raster.frontFace = reflection ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkPipelineMultisampleStateCreateInfo msaa{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .rasterizationSamples = main_view && pass != Pass::mist ? samples_ : VK_SAMPLE_COUNT_1_BIT,
      .sampleShadingEnable = VK_FALSE,
      .minSampleShading = 0.0F,
      .pSampleMask = nullptr,
      .alphaToCoverageEnable = VK_FALSE,
      .alphaToOneEnable = VK_FALSE};
  auto test = info<VkPipelineDepthStencilStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
  test.depthTestEnable = VK_TRUE;
  test.depthWriteEnable = pass == Pass::mist ? VK_FALSE : VK_TRUE;
  test.depthCompareOp = VK_COMPARE_OP_LESS;
  constexpr std::array states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                              VK_DYNAMIC_STATE_DEPTH_COMPARE_OP};
  auto dynamic =
      info<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
  dynamic.dynamicStateCount = main_view ? 3U : 2U;
  dynamic.pDynamicStates = states.data();

  std::array<VkPipelineColorBlendAttachmentState, formats.size()> blend{};
  for (auto& color : blend) {
    color.colorWriteMask = VkColorComponentFlags{VK_COLOR_COMPONENT_R_BIT} |
                           VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
  }
  if (pass == Pass::river_depth) {
    for (auto& color : blend) {
      color.colorWriteMask = 0;
    }
  }
  if (pass == Pass::mist) {
    // Keep the receiver's ID and depth intact for contact shadows and GI.
    // Only the radiance and opacity blend. Parcel depth follows the last hit.
    auto& target_color = blend[0];
    target_color.blendEnable = VK_TRUE;
    target_color.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    target_color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    target_color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    target_color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  }
  auto color = info<VkPipelineColorBlendStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
  color.attachmentCount =
      shadow_only ? 0U : (reflection ? 1U : static_cast<std::uint32_t>(blend.size()));
  if (pass == Pass::mist) {
    color.attachmentCount = 2;
  }
  color.pAttachments = blend.data();
  auto rendering =
      info<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
  rendering.colorAttachmentCount = color.attachmentCount;
  constexpr std::array mist_formats{hdr, rgba8};
  rendering.pColorAttachmentFormats = pass == Pass::mist ? mist_formats.data() : formats.data();
  rendering.depthAttachmentFormat = depth_format;
  auto pipeline =
      info<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
  pipeline.pNext = &rendering;
  pipeline.stageCount = (shadow_only || pass == Pass::river_depth) ? 1U : 2U;
  pipeline.pStages = shaders.data();
  pipeline.pVertexInputState = &input;
  pipeline.pInputAssemblyState = &assembly;
  pipeline.pViewportState = &view;
  pipeline.pRasterizationState = &raster;
  pipeline.pDepthStencilState = &test;
  pipeline.pDynamicState = &dynamic;
  pipeline.pMultisampleState = &msaa;
  pipeline.pColorBlendState = &color;
  pipeline.layout = layout_;
  check(vkCreateGraphicsPipelines(gpu.handle, VK_NULL_HANDLE, 1, &pipeline, nullptr, &target),
        "Dynamic rendering pipeline");
}
} // namespace wind::render::detail
