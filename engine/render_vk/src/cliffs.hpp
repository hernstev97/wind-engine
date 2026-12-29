#pragma once

#include "device.hpp"
#include "geometry.hpp"

namespace wind::render::detail {

// One immutable revision shared by both flights. Only the depth pyramid
// crosses flight boundaries, strictly ordered on the graphics queue.
class Cliffs final {
public:
  explicit Cliffs(Device& gpu);
  ~Cliffs();
  Cliffs(const Cliffs&) = delete;
  Cliffs& operator=(const Cliffs&) = delete;
  static VkDescriptorSetLayout bindings(Device& gpu);
  void init(std::span<const RiverRock> instances, std::span<const assets::Rock> rocks,
            VkDescriptorSetLayout layout, VkExtent2D extent);
  [[nodiscard]] bool matches(std::span<const RiverRock> instances) const;
  [[nodiscard]] CliffProbes& probes() {
    return probes_;
  }
  void classify(const View& view, const Effects& effects, VkPipelineLayout layout,
                VkPipeline pipeline, bool single_sample);
  void recover(const View& view, VkPipelineLayout layout, VkPipeline reduce, VkPipeline pipeline);
  void draw(VkPipelineLayout layout, VkPipeline pipeline, const Buffer& restore,
            VkDeviceSize offset, bool auxiliary, unsigned pass = 0) const;
  void readback() const;
  [[nodiscard]] MeshletMetrics results() const;
  [[nodiscard]] bool two_pass() const {
    return build_;
  }

private:
  struct Flight {
    explicit Flight(Device& gpu)
        : parameters(gpu), counts(gpu), draws(gpu), deferred(gpu), host(gpu) {}
    VkDescriptorSet set{};
    Buffer parameters, counts, draws, deferred, host;
  };
  Device& gpu_;
  std::array<Flight, Device::flight_count> slots_;
  Buffer vertices_, indices_, placements_, clusters_, pyramid_, auxiliary_, materials_;
  VkDescriptorPool pool_{};
  std::vector<RiverRock> instances_;
  CliffProbes probes_;
  View previous_{};
  bool build_{};
  unsigned count_{}, triangles_{};
};

} // namespace wind::render::detail
