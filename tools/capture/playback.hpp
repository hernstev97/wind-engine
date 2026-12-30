#pragma once

#include "robot_asset.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/layout.hpp>
#include <wind/render/renderer.hpp>
#include <wind/sim/ball.hpp>

namespace wind::capture {

// Overrides belong to the preview, never to the renderer or the saved draft.
// Zero selects the original launch mass (32 kg on the bridge route).
struct PreviewMaterials {
  std::shared_ptr<const RobotModel> robot;
  std::shared_ptr<const std::vector<sim::RobotInput>> route;
  sim::Movement movement{};
  // Optional subset of the same terrain triangles, for dry banks on a hydraulic patch.
  std::shared_ptr<const world::Snapshot> grass_surface;
  std::optional<placement::MeadowRingConfig> grass_ring;
  world::Vec3 grass_ring_eye{};
  std::vector<placement::WindObstacle> wind_obstacles;
  float ball_mass_kg{};
  float timber_kg_m3{sim::Box{}.density_kg_m3};
};

// A stopped draft only needs the authored transform. Build the actual collider
// set once, when starting a preview or seeking a playing capture.
class Playback final {
public:
  [[nodiscard]] world::Status load(const world::Snapshot& snapshot, std::uint64_t elapsed,
                                   const render::TerrainEffects& effects,
                                   PreviewMaterials materials);
  [[nodiscard]] const placement::MeadowInstancePacker* meadow() const {
    return grass ? &grass->meadow() : nullptr;
  }
  [[nodiscard]] std::optional<placement::MeadowRingStats> grass_ring_stats() const {
    return grass ? grass->ring_stats() : std::nullopt;
  }
  [[nodiscard]] world::Status update_grass_camera(world::Vec3 eye_m);
  [[nodiscard]] world::Status advance(std::uint32_t ticks);
  [[nodiscard]] render::RigidTransform transform() const;
  [[nodiscard]] const nature::LakeWaveField* waves() const {
    return robot_ ? character_.waves() : run_.waves();
  }
  [[nodiscard]] bool has_actor() const {
    return id != 0;
  }
  [[nodiscard]] bool has_ball() const {
    return id != 0 && !robot_;
  }
  [[nodiscard]] bool robot() const {
    return bool(robot_);
  }
  [[nodiscard]] render::RobotFrame robot_frame() const {
    return robot_ ? render::RobotFrame{robot_->asset, joints_} : render::RobotFrame{};
  }
  [[nodiscard]] const sim::RobotPose& robot_pose() const {
    return character_.pose();
  }
  [[nodiscard]] float sight_fraction(world::Vec3 eye) const {
    return character_.sight_fraction(eye);
  }
  [[nodiscard]] std::span<const sim::RobotInput> history() const {
    return inputs_;
  }
  sim::RobotInput drive{};
  [[nodiscard]] world::Vec3 origin() const {
    return spawn_;
  }

  [[nodiscard]] std::span<const sim::PlankPose> planks() const {
    return robot_ ? character_.planks() : run_.planks();
  }
  [[nodiscard]] std::span<const render::RigidTransform> deck() const {
    return std::span(transforms_).first(planks().size());
  }
  std::shared_ptr<const placement::Layout> layout;
  std::unique_ptr<placement::GrassField> grass;
  sim::ContactImpulse ground{};
  std::size_t fractures{};
  double bend_mm{};
  std::uint32_t id{};
  sim::BallPose pose{};
  std::optional<sim::BallPose> at_300;

private:
  std::array<render::RigidTransform,
             placement::max_bridges * placement::BridgeAssembly::plank_count>
      transforms_{};
  [[nodiscard]] world::Status walk(std::uint32_t ticks);
  void sync_deck();
  sim::BallRun run_;
  sim::RobotRun character_;
  std::shared_ptr<const RobotModel> robot_;
  std::shared_ptr<const std::vector<sim::RobotInput>> route_;
  std::vector<sim::RobotInput> inputs_;
  std::array<render::RigidTransform, sim::RobotRig::count> joints_{};
  world::Vec3 spawn_{};
  bool track_{};
};

} // namespace wind::capture
