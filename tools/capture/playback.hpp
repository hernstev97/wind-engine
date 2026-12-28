#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/layout.hpp>
#include <wind/render/renderer.hpp>
#include <wind/sim/ball.hpp>

namespace wind::capture {

// Overrides belong to the preview, never to the renderer or the saved draft.
// Zero selects the original launch mass (32 kg on the bridge route).
struct PreviewMaterials {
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
  [[nodiscard]] world::Status advance(std::uint32_t ticks);
  [[nodiscard]] render::RigidTransform transform() const;
  [[nodiscard]] bool has_ball() const {
    return id != 0;
  }

  [[nodiscard]] std::span<const sim::PlankPose> planks() const {
    return run_.planks();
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
  sim::BallRun run_;
  bool track_{};
};

} // namespace wind::capture
