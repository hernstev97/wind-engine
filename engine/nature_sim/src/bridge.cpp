#include "domain.hpp"

#include <wind/nature/bridge.hpp>

namespace wind::nature {

Status Bridge::reset(Beam beam, double strength_pa, std::size_t sacrificial,
                     double intact_young_pa) noexcept {
  const auto unloaded = SurfaceLoads::evaluate(beam, {});
  if (!unloaded) {
    return unloaded.status;
  }
  if (!detail::within(strength_pa, 1.0, 1.0e12) || sacrificial > plank_count) {
    return {Error::invalid_input, "Invalid plank bending strength"};
  }
  auto intact = beam;
  if (sacrificial < plank_count) {
    intact.young_pa = intact_young_pa;
    if (const auto result = SurfaceLoads::evaluate(intact, {}); !result) {
      return result.status;
    }
  }
  beams_.fill(intact);
  if (sacrificial < plank_count) {
    beams_[sacrificial] = beam;
  }
  strength_pa_ = strength_pa;
  sacrificial_ = sacrificial;
  tick_ = 0;
  planks_ = {};
  event_count_ = 0;
  return {};
}

Status Bridge::step(const Loads& loads) noexcept {
  std::array<BeamResponse, plank_count> responses{};
  for (std::size_t i = 0; i < plank_count; ++i) {
    const auto result = SurfaceLoads::evaluate(beams_[i], loads[i]);
    if (!result) {
      return result.status;
    }
    responses[i] = result.value;
  }
  ++tick_;
  event_count_ = 0;
  for (std::size_t i = 0; i < plank_count; ++i) {
    auto& plank = planks_[i];
    if (plank.broken) {
      continue;
    }
    if ((sacrificial_ == plank_count || sacrificial_ == i) &&
        responses[i].peak_stress_pa >= strength_pa_) {
      events_[event_count_++] = {tick_, i, responses[i]};
      plank = {{}, true};
    } else {
      plank.response = responses[i];
    }
  }
  return {};
}

} // namespace wind::nature
