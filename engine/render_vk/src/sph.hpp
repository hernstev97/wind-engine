#pragma once
#include "device.hpp"
#include "geometry.hpp"

#include <wind/nature/overwash.hpp>

namespace wind::render::detail {
[[nodiscard]] nature::WaterGrid surface_grid(const Frame& frame);

struct SphDomain {
  using Pair = std::array<float, 2>;
  using Cell = std::array<float, 4>;
  std::vector<Pair> seeds;
  std::vector<Cell> ground;
  float volume{};
};
[[nodiscard]] SphDomain rasterize_water(const Frame& frame, const Geometry& scene);

// Shared by the two flights on one ordered graphics/compute queue. Descriptors
// are immutable. Old revisions stay alive until their last flight retires.
class Sph final {
public:
  // Base field plus eight RGBA rows of vertical film samples per surface row.
  static constexpr std::uint32_t planes = 9;
  static constexpr std::uint32_t segments = 32;
  static constexpr std::uint32_t layers(const Rapids& r) {
    return planes + (r.foam || r.sediment > 0 ? 3U : 0U);
  }
  [[nodiscard]] VkBuffer bands() const {
    return jets.handle;
  }
  explicit Sph(Device& gpu);
  ~Sph();
  Sph(const Sph&) = delete;
  Sph& operator=(const Sph&) = delete;
  void init(const Frame& frame, const Geometry& scene);
  void record(const Frame& frame, Image& image, bool audit, std::uint32_t first);
  void collect_flow(Metrics& metrics) const;
  void unpack(Readback& output) const;
  [[nodiscard]] bool matches(const Frame& frame) const;

private:
  struct Params {
    std::uint32_t count{}, stride{};
    float inverse_radius{};
    std::uint32_t side{};
    float radius{}, volume{}, dx{}, dt{};
    std::uint32_t reset{}, blocks{}, contacts{}, flags{};
    float current{};
    std::uint32_t tick_mod{};
  } p;
  Device& device;
  Buffer seeds, ground, particles, incoming, counts, starts, sums, gather, blurred, film, flow,
      read, impulses, flight_state, jets, impact, coordinates;
  Image froth;
  Rapids rapids{};
  bool channel{};
  struct Samples {
    std::unique_ptr<Buffer> buffer;
    std::array<FlowProbe, 8> probes{};
    std::size_t count{};
    std::uint64_t tick{};
  };
  std::array<Samples, Device::flight_count> samples;
  VkDescriptorSetLayout bindings{};
  VkDescriptorPool pool{};
  VkDescriptorSet set{};
  VkPipelineLayout layout{};
  std::array<VkPipeline, 15> passes{};
  std::uint32_t steps{}, revision{};
  std::string hash;
  nature::Vec2 origin{};
  double datum{};
  float sill{}, downstream_sill{};
  bool audited{};
  std::optional<std::uint64_t> tick;
  void descriptors();
};
} // namespace wind::render::detail
