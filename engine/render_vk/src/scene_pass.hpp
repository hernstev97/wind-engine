#pragma once

#include "device.hpp"
#include "geometry.hpp"

#include <array>
#include <memory>
#include <string>

namespace wind::render::detail {

inline constexpr VkExtent2D extent{width, height};
inline constexpr VkExtent2D shadow_extent{2048, 2048};
inline constexpr VkFormat rgba8 = VK_FORMAT_R8G8B8A8_UNORM;
inline constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
inline constexpr std::array formats{rgba8, VK_FORMAT_R32_UINT, rgba8, rgba8, rgba8};
inline constexpr VkShaderStageFlags stages = VkShaderStageFlags{VK_SHADER_STAGE_COMPUTE_BIT} |
                                             VK_SHADER_STAGE_VERTEX_BIT |
                                             VK_SHADER_STAGE_FRAGMENT_BIT;

struct ScenePass final {
  explicit ScenePass(Device& device);
  ~ScenePass();
  ScenePass(const ScenePass&) = delete;
  ScenePass& operator=(const ScenePass&) = delete;
  ScenePass(ScenePass&&) = delete;
  ScenePass& operator=(ScenePass&&) = delete;

  void init();
  void prepare(const Frame& frame, bool capture);
  void record(const Frame& frame, bool capture);
  void finish(Readback* output) const;

  Device& gpu;
  std::array<Image, formats.size()> colors;
  Image depth;
  Image shadow;
  Buffer staging;

private:
  VkSampleCountFlagBits samples_{VK_SAMPLE_COUNT_1_BIT};
  std::array<Image, formats.size()> msaa_colors_;
  Image msaa_depth_;
  struct Mesh {
    explicit Mesh(Device& device) : vertices(device), bounds(device), commands(device) {}
    Buffer vertices, bounds, commands;
    std::uint32_t draw_count{}, vertex_count{};
    std::string hash;
  };
  std::unique_ptr<Mesh> mesh_;
  VkSampler sampler_{};
  VkDescriptorSetLayout bindings_{};
  VkDescriptorPool pool_{};
  VkDescriptorSet set_{};
  VkPipelineLayout layout_{};
  VkPipeline shade_{}, sun_{}, cull_{};

  void create_descriptors();
  void bind_mesh(const Mesh& mesh) const;
  void pipelines();
  void graphics_pipeline(bool shadow_only, VkPipeline& target) const;
  void render_depth() const;
  void render_scene() const;
};

} // namespace wind::render::detail
