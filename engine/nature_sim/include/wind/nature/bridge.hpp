#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <wind/nature/surface_loads.hpp>

namespace wind::nature {

struct PlankState {
  BeamResponse response{};
  bool broken{};
};

struct BreakEvent {
  std::uint64_t tick{};
  std::size_t plank{};
  BeamResponse at_failure{};
};

class Bridge {
public:
  static constexpr std::size_t plank_count = 6;
  using Loads = std::array<BeamLoads, plank_count>;

  // The default tests every beam. A reinforced deck has one sacrificial span,
  // the other five have the intact section's stiffness and still carry loads.
  [[nodiscard]] Status reset(Beam beam, double strength_pa, std::size_t sacrificial = plank_count,
                             double intact_young_pa = Beam{}.young_pa) noexcept;
  // An empty load set unloads intact planks. Rejected steps do not consume events or time.
  [[nodiscard]] Status step(const Loads& loads = {}) noexcept;
  [[nodiscard]] std::uint64_t tick() const noexcept {
    return tick_;
  }
  [[nodiscard]] std::span<const PlankState, plank_count> planks() const noexcept {
    return planks_;
  }
  // One event per new fracture, ordered by plank index, valid until the next successful step/reset.
  [[nodiscard]] std::span<const BreakEvent> events() const noexcept {
    return std::span(events_).first(event_count_);
  }

private:
  std::array<Beam, plank_count> beams_{};
  double strength_pa_{18.0e6};
  std::size_t sacrificial_{plank_count};
  std::uint64_t tick_{};
  std::array<PlankState, plank_count> planks_{};
  std::array<BreakEvent, plank_count> events_{};
  std::size_t event_count_{};
};

} // namespace wind::nature
