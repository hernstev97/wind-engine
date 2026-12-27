#include "error.hpp"
#include "scene_pass.hpp"
#include "shaders/cullMain.hpp"
#include "shaders/pixelMain.hpp"
#include "shaders/shadowMain.hpp"
#include "shaders/vertexMain.hpp"

#include <array>
#include <cstddef>
#include <span>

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

void ScenePass::create_descriptors() {
  constexpr std::array<VkDescriptorSetLayoutBinding, 4> spec{{
      {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
      {3, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
  }};
  auto binding =
      info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
  binding.bindingCount = spec.size();
  binding.pBindings = spec.data();
  check(vkCreateDescriptorSetLayout(gpu.handle, &binding, nullptr, &bindings_), "Scene bindings");
  constexpr std::array<VkDescriptorPoolSize, 3> sizes{{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
                                                       {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1},
                                                       {VK_DESCRIPTOR_TYPE_SAMPLER, 1}}};
  auto pool = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
  pool.maxSets = 1;
  pool.poolSizeCount = sizes.size();
  pool.pPoolSizes = sizes.data();
  check(vkCreateDescriptorPool(gpu.handle, &pool, nullptr, &pool_), "Scene descriptor pool");
  auto allocate = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
  allocate.descriptorPool = pool_;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &bindings_;
  check(vkAllocateDescriptorSets(gpu.handle, &allocate, &set_), "Scene descriptor set");
  auto sampler = info<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
  sampler.magFilter = VK_FILTER_LINEAR;
  sampler.minFilter = VK_FILTER_LINEAR;
  sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler.compareEnable = VK_TRUE;
  sampler.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
  check(vkCreateSampler(gpu.handle, &sampler, nullptr, &sampler_), "Comparison sampler");
}

void ScenePass::bind_mesh(const Mesh& mesh) const {
  const VkDescriptorBufferInfo bounds{mesh.bounds.handle, 0, VK_WHOLE_SIZE};
  const VkDescriptorBufferInfo commands{mesh.commands.handle, 0, VK_WHOLE_SIZE};
  const VkDescriptorImageInfo image{VK_NULL_HANDLE, shadow.view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo sample{sampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
  std::array<VkWriteDescriptorSet, 4> writes{};
  for (std::uint32_t i = 0; i < writes.size(); ++i) {
    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[i].dstSet = set_;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
  }
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  writes[0].pBufferInfo = &bounds;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  writes[1].pBufferInfo = &commands;
  writes[2].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  writes[2].pImageInfo = &image;
  writes[3].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
  writes[3].pImageInfo = &sample;
  vkUpdateDescriptorSets(gpu.handle, writes.size(), writes.data(), 0, nullptr);
}

void ScenePass::pipelines() {
  auto pipeline = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
  const VkPushConstantRange range{stages, 0, sizeof(View)};
  pipeline.setLayoutCount = 1;
  pipeline.pSetLayouts = &bindings_;
  pipeline.pushConstantRangeCount = 1;
  pipeline.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(gpu.handle, &pipeline, nullptr, &layout_), "Scene pipeline layout");
  const Shader shader(gpu.handle, spirv::cullMain);
  const VkComputePipelineCreateInfo compute{
      .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .stage = shader.stage(VK_SHADER_STAGE_COMPUTE_BIT, "cullMain"),
      .layout = layout_,
      .basePipelineHandle = VK_NULL_HANDLE,
      .basePipelineIndex = -1};
  check(vkCreateComputePipelines(gpu.handle, VK_NULL_HANDLE, 1, &compute, nullptr, &cull_),
        "Culling pipeline");
  graphics_pipeline(true, sun_);
  graphics_pipeline(false, shade_);
}

void ScenePass::graphics_pipeline(bool shadow_only, VkPipeline& target) const {
  const auto code = shadow_only ? std::span<const std::uint32_t>(spirv::shadowMain)
                                : std::span<const std::uint32_t>(spirv::vertexMain);
  const Shader vs(gpu.handle, code);
  const Shader fs(gpu.handle, spirv::pixelMain);
  const std::array shaders{
      vs.stage(VK_SHADER_STAGE_VERTEX_BIT, shadow_only ? "shadowMain" : "vertexMain"),
      fs.stage(VK_SHADER_STAGE_FRAGMENT_BIT, "pixelMain")};
  constexpr VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
  constexpr std::array<VkVertexInputAttributeDescription, 6> attributes{{
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
      {4, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pivot)},
      {5, 0, VK_FORMAT_R32_SFLOAT, offsetof(Vertex, moving)},
      {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
      {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, surface)},
      {3, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, object_id)},
  }};
  auto input = info<VkPipelineVertexInputStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
  input.vertexBindingDescriptionCount = 1;
  input.pVertexBindingDescriptions = &binding;
  input.vertexAttributeDescriptionCount = shadow_only ? 3U : 6U;
  input.pVertexAttributeDescriptions = attributes.data();

  auto assembly = info<VkPipelineInputAssemblyStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  const auto dimensions = shadow_only ? shadow_extent : extent;
  const VkViewport viewport{
      0,    0,   static_cast<float>(dimensions.width), static_cast<float>(dimensions.height),
      0.0F, 1.0F};
  const VkRect2D scissor{{0, 0}, dimensions};
  auto view = info<VkPipelineViewportStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
  view.viewportCount = 1;
  view.pViewports = &viewport;
  view.scissorCount = 1;
  view.pScissors = &scissor;
  auto raster = info<VkPipelineRasterizationStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.lineWidth = 1.0F;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkPipelineMultisampleStateCreateInfo msaa{
      .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
      .pNext = nullptr,
      .flags = 0,
      .rasterizationSamples = shadow_only ? VK_SAMPLE_COUNT_1_BIT : samples_,
      .sampleShadingEnable = VK_FALSE,
      .minSampleShading = 0.0F,
      .pSampleMask = nullptr,
      .alphaToCoverageEnable = VK_FALSE,
      .alphaToOneEnable = VK_FALSE};
  auto test = info<VkPipelineDepthStencilStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
  test.depthTestEnable = VK_TRUE;
  test.depthWriteEnable = VK_TRUE;
  test.depthCompareOp = VK_COMPARE_OP_LESS;

  std::array<VkPipelineColorBlendAttachmentState, formats.size()> blend{};
  for (auto& color : blend) {
    color.colorWriteMask = VkColorComponentFlags{VK_COLOR_COMPONENT_R_BIT} |
                           VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
  }
  auto color = info<VkPipelineColorBlendStateCreateInfo>(
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
  color.attachmentCount = shadow_only ? 0U : static_cast<std::uint32_t>(blend.size());
  color.pAttachments = blend.data();
  auto rendering =
      info<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
  rendering.colorAttachmentCount = color.attachmentCount;
  rendering.pColorAttachmentFormats = formats.data();
  rendering.depthAttachmentFormat = depth_format;
  auto pipeline =
      info<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
  pipeline.pNext = &rendering;
  pipeline.stageCount = shadow_only ? 1U : 2U;
  pipeline.pStages = shaders.data();
  pipeline.pVertexInputState = &input;
  pipeline.pInputAssemblyState = &assembly;
  pipeline.pViewportState = &view;
  pipeline.pRasterizationState = &raster;
  pipeline.pDepthStencilState = &test;
  pipeline.pMultisampleState = &msaa;
  pipeline.pColorBlendState = &color;
  pipeline.layout = layout_;
  check(vkCreateGraphicsPipelines(gpu.handle, VK_NULL_HANDLE, 1, &pipeline, nullptr, &target),
        "Dynamic rendering pipeline");
}
} // namespace wind::render::detail
