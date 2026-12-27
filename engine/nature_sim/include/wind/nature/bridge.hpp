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

  // Six independent spans with the same section and bending strength.
  [[nodiscard]] Status reset(Beam beam, double strength_pa) noexcept;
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
  Beam beam_{};
  double strength_pa_{18.0e6};
  std::uint64_t tick_{};
  std::array<PlankState, plank_count> planks_{};
  std::array<BreakEvent, plank_count> events_{};
  std::size_t event_count_{};
};

} // namespace wind::nature
