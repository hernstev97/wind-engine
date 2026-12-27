#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <wind/nature/bridge.hpp>
#include <wind/placement/bridge_assembly.hpp>
#include <wind/placement/layout.hpp>

namespace wind::placement {
namespace {

using nature::Error;
using nature::Status;
using nature::Vec3;
static_assert(BridgeAssembly::plank_count == nature::Bridge::plank_count);
static_assert(nature::ticks_per_second == 60);

bool valid(Vec3 v) {
  return std::abs(v.x) <= 1e6 && std::abs(v.y) <= 1e6 && std::abs(v.z) <= 1e6;
}

struct Contact {
  std::size_t plank{};
  double along_m{};
};

} // namespace

BridgeSpec timber_spec(world::Vec3 a, world::Vec3 b) noexcept {
  const double span =
      std::hypot(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y) - 2 * landing_m;
  constexpr double width = .44, thickness = .08;
  constexpr double critical_n = 5.0 / nature::step_s;
  const double stress_pa = 1.5 * critical_n * span / (width * thickness * thickness);
  return {.plank_width_m = width,
          .thickness_m = thickness,
          .gap_m = .032,
          .young_pa = 1.15e9,
          .strength_pa = stress_pa,
          .clearance_m = .012,
          .approach_m = landing_m,
          .sacrificial = weak_plank};
}

struct BridgeAssembly::State {
  nature::Bridge bridge;
  nature::Beam beam;
  double gap_m{}, width_m{}, top_m{}, approach_offset_m{};
  std::array<ColliderBox, 2> supports{};
  std::array<PlankResponse, plank_count> response{};
  std::array<PlankCollider, plank_count> active{};
  std::array<Fracture, plank_count> fractures{};
  std::size_t active_count{plank_count}, fracture_count{};

  [[nodiscard]] std::optional<Contact> locate(Vec3 p) const noexcept {
    const auto& left = supports.front();
    const double dx = p.x - left.center_m.x;
    const double dy = p.y - left.center_m.y;
    const auto u = left.axis_x;
    const double x = dx * u.x + dy * u.y - approach_offset_m;
    const double y = -dx * u.y + dy * u.x + width_m * 0.5;
    constexpr double epsilon_m = 1e-9; // shared edges belong to the positive-Y plank
    if (std::abs(p.z - top_m) > 0.001 || x < -epsilon_m || x > beam.span_m + epsilon_m ||
        y < -epsilon_m || y > width_m + epsilon_m) {
      return {};
    }
    const double pitch = beam.width_m + gap_m;
    const auto index = std::min(plank_count - 1, static_cast<std::size_t>((y + epsilon_m) / pitch));
    if (y - static_cast<double>(index) * pitch > beam.width_m + epsilon_m ||
        response[index].broken) {
      return {};
    }
    return Contact{index, std::clamp(x, 0.0, beam.span_m)};
  }
};

BridgeAssembly::BridgeAssembly() noexcept = default;
BridgeAssembly::~BridgeAssembly() = default;
BridgeAssembly::BridgeAssembly(BridgeAssembly&&) noexcept = default;
BridgeAssembly& BridgeAssembly::operator=(BridgeAssembly&&) noexcept = default;

Status BridgeAssembly::reset(world::Vec3 left_foot_m, world::Vec3 right_foot_m,
                             BridgeSpec spec) noexcept try {
  const Vec3 left{left_foot_m.x, left_foot_m.y, left_foot_m.z};
  const Vec3 right{right_foot_m.x, right_foot_m.y, right_foot_m.z};
  const double dx = right.x - left.x;
  const double dy = right.y - left.y;
  const double length = std::hypot(dx, dy);
  if (!valid(left) || !valid(right) || !(spec.gap_m >= 0 && spec.gap_m <= spec.plank_width_m) ||
      !(spec.clearance_m >= 0.001 && spec.clearance_m <= 1000) ||
      !(spec.abutment_length_m >= 0.001 && spec.abutment_length_m <= length)) {
    return {Error::invalid_input, "Invalid bridge anchors, gap or abutment dimensions"};
  }
  auto next = std::make_unique<State>();
  const bool landings = spec.approach_m != 0;
  if (!(spec.approach_m >= 0 && spec.approach_m < length * 0.5)) {
    return {Error::invalid_input, "Invalid landing length"};
  }
  const double span = length - 2 * spec.approach_m;
  next->beam = {span, spec.plank_width_m, spec.thickness_m, spec.young_pa};
  if (const auto status =
          next->bridge.reset(next->beam, spec.strength_pa, spec.sacrificial, spec.intact_young_pa);
      !status) {
    return status;
  }

  const Vec3 along{dx / length, dy / length, 0};
  const double seat = std::max(left.z, right.z) + spec.clearance_m;
  const double pitch = spec.plank_width_m + spec.gap_m;
  next->gap_m = spec.gap_m;
  next->width_m = plank_count * pitch - spec.gap_m;
  next->top_m = seat + spec.thickness_m;
  const double landing_half =
      landings ? (spec.approach_m - spec.gap_m) * 0.5 : spec.abutment_length_m * 0.5;
  if (landing_half <= 0) {
    return {Error::invalid_input, "Landing ends inside the expansion joint"};
  }
  next->approach_offset_m = landings ? spec.approach_m - landing_half : 0;
  const auto support = [&](Vec3 foot, double direction) {
    const auto offset = landings ? direction * landing_half : 0;
    const auto top = landings ? next->top_m : seat;
    return ColliderBox{{foot.x + offset * along.x, foot.y + offset * along.y, (foot.z + top) * 0.5},
                       {landing_half, next->width_m * 0.5, (top - foot.z) * 0.5},
                       along};
  };
  next->supports = {support(left, 1), support(right, -1)};
  for (std::size_t i = 0; i < plank_count; ++i) {
    const double offset = (static_cast<double>(i) - 0.5 * (plank_count - 1)) * pitch;
    const Vec3 center{left.x + dx * 0.5 - along.y * offset, left.y + dy * 0.5 + along.x * offset,
                      seat + spec.thickness_m * 0.5};
    const Vec3 half{span * 0.5, spec.plank_width_m * 0.5, spec.thickness_m * 0.5};
    next->active[i] = {i, {center, half, along}};
  }
  state_ = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate bridge"};
}

Status BridgeAssembly::step(std::span<const MovingLoad> loads) noexcept {
  if (!state_) {
    return {Error::initialization, "Place the bridge before stepping"};
  }
  auto& state = *state_;
  std::array<std::array<nature::PointLoad, nature::SurfaceLoads::max_points>, plank_count>
      storage{};
  nature::Bridge::Loads local{};
  for (const auto& load : loads) {
    if (!valid(load.contact_m)) {
      return {Error::invalid_input, "Invalid world contact"};
    }
    // Only the resultant force enters the point-load model. No uniform pressure is added.
    const auto force = nature::SurfaceLoads::contact(
        load.mass_kg, state.beam.span_m * state.beam.width_m, load.impulse_ns);
    if (!force) {
      return force.status;
    }
    const auto hit = state.locate(load.contact_m);
    if (!hit || force.value.force_n == 0) {
      continue;
    }
    auto& points = local[hit->plank].points;
    auto& buffer = storage[hit->plank];
    if (points.size() == buffer.size()) {
      return {Error::capacity, "Too many contacts on one plank"};
    }
    buffer[points.size()] = {hit->along_m, force.value.force_n};
    points = std::span(buffer).first(points.size() + 1);
  }
  if (const auto status = state.bridge.step(local); !status) {
    return status;
  }
  state.fracture_count = 0;
  for (const auto& event : state.bridge.events()) {
    const auto end = state.active.begin() + static_cast<std::ptrdiff_t>(state.active_count);
    const auto broken = std::find_if(state.active.begin(), end, [&](const PlankCollider& collider) {
      return collider.plank == event.plank;
    });
    state.fractures[state.fracture_count++] = {event.tick, event.plank, event.at_failure,
                                               broken->box};
    std::move(broken + 1, end, broken);
    --state.active_count;
  }
  for (std::size_t i = 0; i < plank_count; ++i) {
    const auto& plank = state.bridge.planks()[i];
    state.response[i] = {plank.response, plank.response.midspan_deflection_m * 1000, plank.broken};
  }
  return {};
}

std::uint64_t BridgeAssembly::tick() const noexcept {
  return state_ ? state_->bridge.tick() : 0;
}

std::span<const ColliderBox> BridgeAssembly::abutments() const noexcept {
  return state_ ? std::span<const ColliderBox>(state_->supports) : std::span<const ColliderBox>{};
}

std::span<const PlankResponse> BridgeAssembly::planks() const noexcept {
  return state_ ? std::span<const PlankResponse>(state_->response)
                : std::span<const PlankResponse>{};
}

std::span<const PlankCollider> BridgeAssembly::colliders() const noexcept {
  if (!state_) {
    return {};
  }
  return std::span(state_->active).first(state_->active_count);
}

std::span<const Fracture> BridgeAssembly::events() const noexcept {
  if (!state_) {
    return {};
  }
  return std::span(state_->fractures).first(state_->fracture_count);
}

} // namespace wind::placement
