#include "test.hpp"

#include <limits>

namespace wind::placement::test {
namespace {

void moving_contact() {
  BridgeAssembly deck;
  require(!deck.step() && deck.colliders().empty() && deck.planks().empty() && deck.tick() == 0,
          "uninitialized deck stepped");
  // A 3-4-5 span translated and rotated in XY, with unequal bank elevations.
  checked(deck.reset({-2, 6, 1}, {1, 10, 0.5F}, {.gap_m = 0.02}));
  require(deck.abutments().size() == 2 && deck.colliders().size() == 6, "incomplete assembly");
  for (std::size_t i = 0; i < deck.abutments().size(); ++i) {
    const auto& box = deck.abutments()[i];
    near(box.center_m.z - box.half_extents_m.z, i == 0 ? 1 : 0.5, 1e-14);
    near(box.center_m.z + box.half_extents_m.z, 1.2, 1e-14);
    near(box.half_extents_m.y, 0.65, 1e-14);
  }
  for (std::size_t i = 0; i < 6; ++i) {
    const auto& [id, box] = deck.colliders()[i];
    require(id == i, "unstable plank ID");
    near(box.half_extents_m.x, 2.5, 1e-14);
    near(box.half_extents_m.y, 0.1, 1e-14);
    near(box.half_extents_m.z, 0.02, 1e-14);
    near(box.axis_x.x, 0.6, 1e-14);
    near(box.axis_x.y, 0.8, 1e-14);
    const double offset = (static_cast<double>(i) - 2.5) * 0.22;
    near(box.center_m.x, -0.5 - 0.8 * offset, 1e-14);
    near(box.center_m.y, 8 + 0.6 * offset, 1e-14);
    near(box.center_m.z, 1.22, 1e-14);
    for (int j = 0; j <= 20; ++j) {
      const double t = j / 20.0;
      const std::array load{
          MovingLoad{{-2 + 3 * t - 0.8 * offset, 6 + 4 * t + 0.6 * offset, 1.24}, 20}};
      checked(deck.step(load));
      const auto& response = deck.planks()[i].beam;
      near(response.left_n, 196.133 * (1 - t), 1e-10);
      near(response.right_n, 196.133 * t, 1e-10);
      near(response.peak_moment_nm, 196.133 * 5 * t * (1 - t), 1e-10);
      for (std::size_t k = 0; k < 6; ++k) {
        require(!deck.planks()[k].broken && (i == k || deck.planks()[k].deflection_mm == 0),
                "moving load leaked to another plank");
      }
    }
  }
  const std::array miss{MovingLoad{{-0.5, 8, 1.24}, 10000}, // central gap
                        MovingLoad{{-0.5, 8.15, 2}, 10000}, MovingLoad{{-0.5, 8.15, 0}, 10000},
                        MovingLoad{{3, 10, 1.24}, 10000}, MovingLoad{{-2.9, 5, 1.24}, 10000}};
  checked(deck.step(miss));
  for (const auto& state : deck.planks()) {
    require(state.beam.left_n == 0 && state.beam.right_n == 0 && !state.broken,
            "off-deck, below-deck, gap or airborne load supported");
  }
}

void forces_and_breaks() {
  BridgeAssembly deck;
  checked(deck.reset({0, 0, 0}, {2, 0, 0}));
  const std::array load{MovingLoad{{1, 0.3, 0.24}, 75}};
  for (int i = 0; i < 120; ++i) {
    checked(deck.step(load));
    require(deck.events().empty() && deck.colliders().size() == 6, "underload fractured");
  }
  // Independent SI oracle. F = mg, I = b h^3 / 12, M = FL/4, sag = FL^3/(48 EI).
  const auto& plank = deck.planks()[4];
  constexpr double force = 735.49875;
  constexpr double inertia = 0.2 * 0.04 * 0.04 * 0.04 / 12;
  oracle("reaction sum N", plank.beam.left_n + plank.beam.right_n, force);
  oracle("midspan deflection mm", plank.deflection_mm, 1000 * force * 8 / (48 * 1e10 * inertia));
  oracle("peak stress Pa", plank.beam.peak_stress_pa, force * 0.5 * 0.02 / inertia);

  const std::array overload{MovingLoad{{1, 0.3, 0.24}, 200}};
  checked(deck.step(overload));
  require(deck.tick() == 121 && deck.events().size() == 1 && deck.events()[0].tick == 121 &&
              deck.events()[0].plank == 4 && deck.colliders().size() == 5 &&
              deck.planks()[4].broken && deck.planks()[4].deflection_mm == 0,
          "wrong fracture tick, ID or support");
  const auto& event = deck.events().front();
  near(event.released.center_m.y, 0.3, 1e-14);
  oracle("fracture stress Pa", event.at_failure.peak_stress_pa, 1961.33 * 0.5 * 0.02 / inertia);
  require(std::ranges::none_of(deck.colliders(), [](const auto& item) { return item.plank == 4; }),
          "broken box retained");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  for (auto invalid : {MovingLoad{{1, 0, 0.24}, -1}, MovingLoad{{1, 0, 0.24}, 1, -1},
                       MovingLoad{{nan, 0, 0.24}, 1}, MovingLoad{{1, 0, 0.24}, nan}}) {
    const std::array bad{MovingLoad{{1, 0, 0.24}, 500}, invalid};
    require(!deck.step(bad), "invalid load accepted");
  }
  std::array<MovingLoad, nature::SurfaceLoads::max_points + 1> excess{};
  excess.fill({{1, 0, 0.24}, 1});
  require(deck.step(excess).code == nature::Error::capacity && !deck.reset({}, {}) &&
              !deck.reset({}, {1, 0, 0}, {.gap_m = -1}) &&
              !deck.reset({}, {1, 0, 0}, {.young_pa = nan}) && deck.tick() == 121 &&
              deck.events().size() == 1 && deck.events()[0].plank == 4 &&
              deck.colliders().size() == 5 && !deck.planks()[3].broken,
          "rejection changed state or lost event");
  checked(deck.step(overload));
  require(deck.events().empty() && deck.planks()[4].beam.left_n == 0 &&
              deck.planks()[4].beam.right_n == 0 && deck.colliders().size() == 5,
          "duplicate event or phantom support");
  std::array<MovingLoad, 5> rest{};
  for (std::size_t i = 0; i < rest.size(); ++i) {
    rest[4 - i] = {top(deck.colliders()[i].box), 250};
  }
  checked(deck.step(rest));
  require(deck.colliders().empty() && deck.events().size() == 5 && deck.events()[4].plank == 5 &&
              std::ranges::is_sorted(deck.events(), {}, &Fracture::plank),
          "simultaneous detach order");
  checked(deck.reset({}, {2, 0, 0}));
  require(deck.tick() == 0 && deck.events().empty() && deck.colliders().size() == 6,
          "reset left stale damage");
}

void impulse_threshold() {
  // For this 2 m specimen a 5 N s central impulse over 1/60 s gives 300 N,
  // hence 3 F L / (2 b h^2) = 2.8125 MPa. No mass or uniform pressure is added.
  BridgeAssembly deck;
  checked(deck.reset({}, {2, 0, 0}, {.strength_pa = 2812500}));
  const std::array below{MovingLoad{{1, -0.1, 0.24}, 0, 4.9}};
  const std::array above{MovingLoad{{1, -0.1, 0.24}, 0, 5.1}};
  const std::array near_support{MovingLoad{{0.1, -0.1, 0.24}, 0, 5.1}};
  checked(deck.step(near_support));
  require(deck.events().empty(), "impulse alone broke the plank");
  checked(deck.step(below));
  require(deck.events().empty() && deck.colliders().size() == 6, "4.9 N s fractured");
  oracle("4.9 N s stress Pa", deck.planks()[2].beam.peak_stress_pa, 2756250);
  checked(deck.step(above));
  require(deck.events().size() == 1 && deck.events()[0].plank == 2 && deck.events()[0].tick == 3 &&
              deck.colliders().size() == 5,
          "5.1 N s did not release exactly plank 2");
  oracle("5.1 N s stress Pa", deck.events()[0].at_failure.peak_stress_pa, 2868750);
  checked(deck.step(above));
  require(deck.events().empty() && deck.colliders().size() == 5, "repeat impulse double-fired");
}

void superposition() {
  BridgeAssembly deck;
  checked(deck.reset({}, {2, 0, 0}));
  // Two contacts on the centre seam must load plank 3 exactly once each.
  std::array pair{MovingLoad{{0.25, 0, 0.24}, 10, 2.5}, MovingLoad{{1.5, 0, 0.24}, 20}};
  checked(deck.step(pair));
  const auto first = deck.planks()[3].beam;
  constexpr double a = 98.0665 + 150;
  constexpr double b = 196.133;
  near(first.left_n + first.right_n, a + b, 1e-10);
  near(first.right_n * 2, 0.25 * a + 1.5 * b, 1e-10);
  require(deck.planks()[2].beam.left_n == 0 && deck.planks()[2].beam.right_n == 0,
          "shared edge double counted");
  std::ranges::reverse(pair);
  checked(deck.step(pair));
  const auto second = deck.planks()[3].beam;
  require(second.left_n == first.left_n && second.right_n == first.right_n &&
              second.midspan_deflection_m == first.midspan_deflection_m &&
              second.peak_stress_pa == first.peak_stress_pa,
          "submission order affected beam response");
}

} // namespace

void bridge() {
  moving_contact();
  forces_and_breaks();
  impulse_threshold();
  superposition();
  std::cout << "75 kg intact for 120 ticks, 200 kg plank=4 tick=121. 4.9/5.1 N s plank=2 tick=3, "
               "one release\n";
}

void rest() {
  BridgeAssembly deck;
  checked(deck.reset({}, {2, 0, 0}));
  std::array<MovingLoad, 6> weights{};
  for (const auto& collider : deck.colliders()) {
    weights[collider.plank] = {top(collider.box), 75};
  }
  checked(deck.step(weights));
  for (const auto& plank : deck.planks()) {
    require(std::isnormal(plank.deflection_mm) && plank.deflection_mm > 10, "inactive rest test");
  }
  constexpr int ticks = 60 * 60 * 60;
  for (int tick = 0; tick < ticks; ++tick) {
    checked(deck.step());
    for (const auto& plank : deck.planks()) {
      const auto& r = plank.beam;
      for (double value : {plank.deflection_mm, r.left_n, r.right_n, r.peak_stress_pa,
                           r.peak_moment_nm, r.peak_position_m, r.midspan_deflection_m}) {
        require(std::fpclassify(value) == FP_ZERO, "nonzero, nonfinite or subnormal residual");
      }
      require(!plank.broken, "rest fracture");
    }
  }
  require(deck.tick() == ticks + 1, "rest ticks missing");
  std::cout << "rest_ticks=" << ticks << " nonfinite=0 subnormal=0 residual_mm=0\n";
}

} // namespace wind::placement::test
