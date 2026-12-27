#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <wind/nature/surface_loads.hpp>
#include <wind/world/terrain.hpp>

namespace wind::placement {

struct BridgeSpec {
  double plank_width_m{0.20}, thickness_m{0.04}, gap_m{};
  double young_pa{10.0e9}, strength_pa{18.0e6};
  double clearance_m{0.20}, abutment_length_m{0.20};
  // A positive approach replaces the crossbar below each end with a
  // flush landing from the dry bank to the clear span.
  double approach_m{};
  std::size_t sacrificial{6};
  double intact_young_pa{nature::Beam{}.young_pa};
};

// Six dressed beams, five reinforced. At midspan the scored beam reaches
// its bending strength under a 5 N s normal impulse over one 60 Hz tick.
[[nodiscard]] BridgeSpec timber_spec(world::Vec3 a, world::Vec3 b) noexcept;

// Local X runs between the abutments. Local Y is Z cross X. The deck is level.
struct ColliderBox {
  nature::Vec3 center_m{}, half_extents_m{}, axis_x{};
};

struct PlankCollider {
  std::size_t plank{}; // stable index 0..5 across the deck, from negative to positive local Y
  ColliderBox box{};
};

struct MovingLoad {
  // World contact on the nominal deck top, e.g. sphere centre minus radius along Z.
  nature::Vec3 contact_m{};
  double mass_kg{}, impulse_ns{}; // additional downward impulse integrated over one 60 Hz tick
};

struct PlankResponse {
  nature::BeamResponse beam{};
  double deflection_mm{}; // positive down at midspan, zero when unsupported
  bool broken{};
};

struct Fracture {
  std::uint64_t tick{};
  std::size_t plank{};
  nature::BeamResponse at_failure{};
  ColliderBox released{};
};

class BridgeAssembly {
public:
  static constexpr std::size_t plank_count = 6;
  BridgeAssembly() noexcept;
  ~BridgeAssembly();
  BridgeAssembly(BridgeAssembly&&) noexcept;
  BridgeAssembly& operator=(BridgeAssembly&&) noexcept;

  // Ground pivots come from the two banks. Raise the lower abutment to support a level span.
  // Setup owns all storage. Rejection retains the current bridge, tick and events.
  [[nodiscard]] nature::Status reset(world::Vec3 left_foot_m, world::Vec3 right_foot_m,
                                     BridgeSpec spec = {}) noexcept;
  [[nodiscard]] nature::Status step(std::span<const MovingLoad> loads = {}) noexcept;
  [[nodiscard]] std::uint64_t tick() const noexcept;
  [[nodiscard]] std::span<const ColliderBox> abutments() const noexcept;
  [[nodiscard]] std::span<const PlankResponse> planks() const noexcept;
  // Borrowed until the next successful step/reset. A broken plank disappears immediately
  // from the active set. Use its event ID to retire the corresponding static physics body.
  [[nodiscard]] std::span<const PlankCollider> colliders() const noexcept;
  [[nodiscard]] std::span<const Fracture> events() const noexcept;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace wind::placement
