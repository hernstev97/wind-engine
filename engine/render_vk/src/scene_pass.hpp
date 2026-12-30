#pragma once

#include "device.hpp"
#include "geometry.hpp"
#include "grass.hpp"
#include "wind_field.hpp"

#include <array>
#include <memory>
#include <string>

namespace wind::render::detail {

inline constexpr VkExtent2D shadow_extent{2048, 2048};
inline constexpr VkExtent2D shadow_atlas{3 * shadow_extent.width, shadow_extent.height};
inline constexpr VkFormat rgba8 = VK_FORMAT_R8G8B8A8_UNORM;
inline constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
inline constexpr VkFormat hdr = VK_FORMAT_R16G16B16A16_SFLOAT;
inline constexpr float mirror_scale = .84F;
inline constexpr VkExtent2D sky_extent{384, 128};
// Direct radiance, ID, base/roughness, shading normal/AO, geometry/shadow, indirect radiance.
inline constexpr std::array formats{hdr, VK_FORMAT_R32_UINT, rgba8, rgba8, rgba8, hdr};
inline constexpr VkShaderStageFlags stages = VkShaderStageFlags{VK_SHADER_STAGE_COMPUTE_BIT} |
                                             VK_SHADER_STAGE_VERTEX_BIT |
                                             VK_SHADER_STAGE_FRAGMENT_BIT;

[[nodiscard]] VkRenderingAttachmentInfo attachment(const Image& image);

class Sph;
class Cliffs;
struct ScenePass final {
  explicit ScenePass(Device& device);
  ~ScenePass();
  ScenePass(const ScenePass&) = delete;
  ScenePass& operator=(const ScenePass&) = delete;
  ScenePass(ScenePass&&) = delete;
  ScenePass& operator=(ScenePass&&) = delete;

  void init(const Options& options);
  void resize(VkExtent2D size, bool temporal);
  void reset_scene();
  void reload_shaders(std::span<const ShaderModule> modules);
  void prepare(const Frame& frame, bool capture);
  void record(const Frame& frame, bool capture);
  void finish(const placement::MeadowInstancePacker* meadow, Readback* output);

  Device& gpu;
  std::array<Image, formats.size()> colors;
  Image shadow, sky, contacts, visibility, final_color, lighting, radiance;
  Buffer coefficients;
  Buffer staging;
  Image froxels, bloom, stabilized;
  Buffer exposure, meter_readback;
  static constexpr VkExtent2D fog_grid{160, 90};
  static constexpr unsigned fog_slices = 48;
  static constexpr unsigned bloom_levels = 4;
  bool adapted_{};
  Effects captured_{};
  void optics(const Frame& frame, bool capture);
  void read_optics(const Effects& effects);

private:
  VkExtent2D extent{}, mirror_extent{};
  VkDeviceSize plane_bytes{};
  VkSampleCountFlagBits samples_{VK_SAMPLE_COUNT_1_BIT};
  std::array<Image, formats.size()> msaa_colors_;
  Image msaa_depth_;
  struct Texture {
    explicit Texture(Device& device) : image(device) {}
    Image image;
    std::unique_ptr<Buffer> transfer;
  };

  struct Mesh {
    explicit Mesh(Device& device)
        : vertices(device), bounds(device), commands(device), medium(device), poses(device),
          probes(device) {}
    Buffer vertices, bounds, commands, medium, poses, probes;
    std::unique_ptr<Image> bounce, irradiance;
    std::vector<RigidTransform> rest, transforms;
    std::unique_ptr<Buffer> transfer;
    std::shared_ptr<const LiveAsset> model;
    std::unique_ptr<Texture> field, waves;
    std::uint32_t spray_first{};
    std::shared_ptr<Sph> sph;
    std::shared_ptr<Cliffs> cliffs;
    Vec3 grid{}; // first corner XY and spacing
    std::shared_ptr<Texture> texture;
    std::shared_ptr<const RobotAsset> robot;
    std::shared_ptr<Texture> robot_maps;
    std::unique_ptr<GrassBuffers> grass;
    std::unique_ptr<WindObstacles> wind_obstacles;
    VkDeviceSize index_offset{};
    std::uint32_t draw_count{}, caster_indices{}, caster_draws{}, ball_draw{};
    bool horizon{}, crests{}, water{}, reflections{}, relief{}, paths{}, crossings{}, bridges{},
        draw_robot{};
    Vec3 water_low{}, water_high{};
    std::optional<float> static_height;
    std::optional<float> mirror_level;
    std::string hash;
  };
  struct Mirror {
    Mirror(Device& device, VkExtent2D size) : color(device), depth(device) {
      color.create(hdr, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, size);
      depth.create(depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, size);
    }
    Image color, depth;
  };
  struct Water {
    Water(Device& device, VkExtent2D size);
    void bound(std::span<const Vertex> surface);
    [[nodiscard]] VkRect2D footprint(const View& view, bool reflected) const;
    Vec3 low{}, high{};
    void update(std::uint64_t tick, bool windy) const;
    [[nodiscard]] std::optional<float> lake_at_eye(const Frame& frame) const;
    void upload_field(const nature::OverwashView& state, Mesh& mesh);
    void upload_waves(const Frame& frame, Mesh& mesh);
    std::uint32_t airborne{};
    void probe();
    void readback() const;
    void unpack(Readback& output) const;

    Mirror air;
    Image direct, indirect, depth, ids;
    Buffer wind, samples;
  };
  struct Resources {
    explicit Resources(Device& device)
        : depth(device), history(device), classes(device), wind_volume(device),
          wind_schedule(device), wind_probes(device) {}
    Image depth, history, classes, wind_volume;
    Buffer wind_schedule, wind_probes;
    std::size_t wind_probe_count{};
    std::unique_ptr<Mesh> mesh;
    std::unique_ptr<Mirror> mirror;
    std::unique_ptr<Water> water;
    VkDescriptorSet descriptors{};
    std::unique_ptr<Buffer> material_upload, river_upload, ground_upload;
  };
  std::array<Resources, Device::flight_count> frames_;
  struct History {
    View view{};
    std::uint64_t tick{}, actor_hash{};
    std::uint32_t revision{}, phase{};
    bool valid{}, playing{}, grass{}, robot{};
  } history_;
  struct Reprojection {
    struct Row {
      Vec3 axis;
      float translation;
    };
    Row x, y, z;
    float near_clip, far_clip;
    std::uint32_t image_size, features;
  } reprojection_{};
  static_assert(sizeof(Reprojection) == 64);
  void temporal_view(View& view, const Frame& frame);
  bool capture_landscape_{}, capture_water_{};
  struct Materials {
    assets::Package package;
    std::array<std::shared_ptr<Image>, 4> images;
    std::unique_ptr<Buffer> transfer;
    bool shared_path{};
  };
  struct GroundPack {
    // 0 = ganges_river_pebbles (slot 6), 1 = mossy_rock (slot 7), 2 = forest_floor (slot 8)
    std::array<std::shared_ptr<Image>, 3> color, normal;
    std::array<std::unique_ptr<Image>, 3> disp;
    std::shared_ptr<Image> path_color, path_normal;
    std::unique_ptr<Buffer> transfer;
    bool shared_path{};
  };
  struct River {
    std::array<std::array<std::shared_ptr<Image>, river_materials.size()>, 2> maps;
    std::array<assets::Rock, 6> rocks;
    std::unique_ptr<Buffer> transfer;
  };
  std::unique_ptr<GroundPack> ground_pack_;
  std::unique_ptr<River> river_;
  void load_ground_pack();
  void upload_ground_pack();
  void load_river();
  void upload_river();
  std::filesystem::path asset_root_;
  std::unique_ptr<Materials> materials_;
  Vec3 sky_light_{};
  bool scan_ground_{};
  VkSampler sampler_{}, linear_{}, clamp_{};
  VkDescriptorSetLayout bindings_{}, cluster_bindings_{};
  VkDescriptorPool pool_{};
  VkPipelineLayout layout_{};
  VkPipeline river_depth_{}, lake_pipeline_{}, water_pipeline_{}, mist_pipeline_{}, shade_{},
      sun_{}, reflect_{}, cull_{}, sky_pipeline_{}, projection_{}, ao_{}, contact_{}, gi_{},
      gi_resolve_{}, composite_{}, temporal_{}, grass_draw_{}, grass_shadow_{}, grass_cull_{},
      grass_compact_{}, wind_field_{};

  VkPipeline fog_{}, down_{}, up_{}, meter_{}, display_{};

  VkPipeline cliff_{}, cliff_shadow_{}, cliff_mirror_{}, classify_{}, recover_{}, reduce_{};
  void cliff_pipelines();
  void load_materials();
  void upload_materials() const;
  void lighting_tables(const View& view);
  void post_process(const Frame& frame, bool contacts_enabled, bool capture);
  void create_bounce(Mesh& mesh);
  void dispatch(VkPipeline pipeline, std::uint32_t x, std::uint32_t y) const;
  [[nodiscard]] VkPipeline compute_pipeline(const char* name,
                                            std::span<const std::uint32_t> code) const;

  void create_descriptors();
  void bind_mesh(const Resources& slot, const Mesh& mesh) const;
  void pipelines();
  enum class Pass : std::uint8_t {
    shadow,
    reflection,
    scene,
    cliff,
    cliff_shadow,
    cliff_mirror,
    river_depth,
    lake,
    water,
    mist,
    grass,
    grass_shadow
  };
  void graphics_pipeline(Pass pass, VkPipeline& target, std::span<const std::uint32_t> vertex = {},
                         std::span<const std::uint32_t> fragment = {}) const;
  void render_reflection(View view, bool air);
  void render_depth(View view) const;
  void snapshot(VkRect2D area);
  void render_scene(const View& view, bool capture, bool gtao);
};

} // namespace wind::render::detail
