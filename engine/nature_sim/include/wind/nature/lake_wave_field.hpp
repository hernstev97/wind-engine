#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <wind/nature/types.hpp>

namespace wind::nature {
class WindField;

struct LakeGrid {
  std::size_t columns{}, rows{};
  Vec2 origin_m{}; // southwest corner
  double cell_m{0.25}, level_m{}, damping_per_s{1.5};
  std::size_t splash_capacity{256}; // zero disables spray
  std::uint32_t seed{1};
  double air_drag_per_s{1.2};
  bool secondary_waves{true};
  Vec2 current_m_s{}; // maintained through-flow, separate from perturbation flux
};

struct BodyContact {
  Vec2 position_m{}, travel_m_s{};
  double radius_m{}, area_m2{}, mass_kg{}, entry_m_s{}; // positive down
  Vec2 reaction_ns{}; // opposite of the actual horizontal rigid-body impulse
  double duration_s{step_s}, immersion_m{};
};

struct WaterSample {
  Vec2 flow_m_s{};
  double elevation_m{}, depth_m{};
};

struct Droplet {
  Vec3 position_m{}, velocity_m_s{};
  double remaining_s{}; // zero marks an inactive ring slot
};

struct LakeView {
  LakeGrid grid{};
  std::uint64_t tick{};
  std::size_t substeps{}, landings{};
  double courant{};
  std::span<const double> water_depth_m, height_m, velocity_m_s, foam;
  std::span<const Droplet> droplets;
  std::span<const BodyContact> contacts; // last completed tick
};

class LakeWaveField {
public:
  LakeWaveField() = default;
  LakeWaveField(const LakeWaveField&) = delete;
  LakeWaveField& operator=(const LakeWaveField&) = delete;
  LakeWaveField(LakeWaveField&&) noexcept = default;
  LakeWaveField& operator=(LakeWaveField&&) noexcept = default;

  // Copies the row-major (+X fastest) still-water depth. Zero is a sealed shore.
  [[nodiscard]] Status reset(LakeGrid grid, std::span<const double> water_depth_m) noexcept;
  [[nodiscard]] WaterSample sample(Vec2 position_m) const noexcept;
  [[nodiscard]] bool active() const noexcept {
    return active_;
  }
  // Position ends the swept interval. Submit entry only on crossing.
  // The result counts emitted drops.
  [[nodiscard]] Result<std::size_t> add_body_contact(BodyContact contact) noexcept;
  // The caller owns and advances the shared wind clock.
  [[nodiscard]] Status step(const WindField& wind) noexcept;
  [[nodiscard]] LakeView read() const noexcept;
  [[nodiscard]] double energy_j() const noexcept;

private:
  struct Faces {
    std::vector<double> depth, speed;
  };
  [[nodiscard]] std::size_t cell(Vec2 position) const noexcept;
  void kick(Vec2 position, double radius, double speed, double foam) noexcept;
  void propagate(double dt) noexcept;
  void fly(const WindField& wind) noexcept;
  double random_unit() noexcept;

  LakeGrid grid_{};
  std::uint64_t tick_{};
  std::size_t substeps_{}, cursor_{}, landings_{};
  double courant_{};
  std::uint32_t state_{};
  std::vector<double> depth_, height_, velocity_, foam_;
  Faces east_, north_;
  std::vector<Droplet> drops_;
  std::array<BodyContact, 128> pending_{}, completed_{};
  std::size_t pending_count_{}, completed_count_{};
  bool active_{};
};

} // namespace wind::nature
