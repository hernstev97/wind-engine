#include "test.hpp"

#include <array>
#include <limits>
#include <wind/nature/bridge.hpp>
#include <wind/nature/surface_loads.hpp>

namespace wind::nature::test {
namespace {

void pressure_and_forces() {
  const auto light = checked(SurfaceLoads::contact(35.0, 0.025));
  const auto heavy = checked(SurfaceLoads::contact(70.0, 0.025));
  oracle("ground pressure Pa", light.pressure_pa, 13729.31);
  oracle("weight N", heavy.force_n, 686.4655);
  near(heavy.pressure_pa, 2.0 * light.pressure_pa, 1.0e-10);
  const auto landing = checked(SurfaceLoads::contact(78.0, 0.032, 78.0 * 3.37279, 0.14));
  oracle("landing pressure Pa", landing.pressure_pa, (764.9187 + 263.07762 / 0.14) / 0.032);

  const double nan = std::numeric_limits<double>::quiet_NaN();
  require(!SurfaceLoads::contact(-1, 0.1) && !SurfaceLoads::contact(1, 0) &&
              !SurfaceLoads::contact(1, nan) && !SurfaceLoads::contact(1, 1, -2) &&
              !SurfaceLoads::contact(1, 1, 10, 0) && !SurfaceLoads::contact(nan, 1),
          "accepted invalid contact");
}

void superposition() {
  // 2 m simply supported beam. EI = 10 GPa * 0.2 * 0.04^3 / 12 N m^2.
  constexpr Beam beam{2.0, 0.20, 0.04, 10.0e9};
  constexpr double ei = 32000.0 / 3.0;
  const std::array center{PointLoad{1.0, 800.0}};
  const auto point = checked(SurfaceLoads::evaluate(beam, {0, center}));
  oracle("central reaction N", point.left_n, 400.0);
  near(point.right_n, 400.0, 1.0e-12);
  oracle("central moment N m", point.peak_moment_nm, 400.0);
  oracle("central stress Pa", point.peak_stress_pa, 7.5e6);
  oracle("central deflection m", point.midspan_deflection_m, 800.0 * 8.0 / (48.0 * ei));
  const auto area = checked(SurfaceLoads::evaluate(beam, {2000.0, {}}));
  oracle("uniform reaction N", area.right_n, 400.0);
  oracle("uniform moment N m", area.peak_moment_nm, 200.0);
  oracle("uniform deflection m", area.midspan_deflection_m, 5.0 * 400.0 * 16.0 / (384.0 * ei));

  const std::array offset{PointLoad{0.5, 800.0}};
  const auto off = checked(SurfaceLoads::evaluate(beam, {0, offset}));
  near(off.left_n, 600.0, 1.0e-12);
  near(off.right_n, 200.0, 1.0e-12);
  near(off.peak_moment_nm, 300.0, 1.0e-12);
  near(off.peak_position_m, 0.5, 1.0e-12);
  const std::array ends{PointLoad{0, 4000}, PointLoad{2, 1}};
  const auto supported = checked(SurfaceLoads::evaluate(beam, {0, ends}));
  require(supported.peak_moment_nm == 0 && supported.midspan_deflection_m == 0 &&
              supported.left_n == 4000 && supported.right_n == 1,
          "a force directly on a support caused bending");

  // 400 N/m plus 100 N at x=.5 and 200 N at x=1.5. Zero shear is between the loads.
  std::array pair{PointLoad{1.5, 200}, PointLoad{0.5, 100}};
  const auto mixed = checked(SurfaceLoads::evaluate(beam, {2000, pair}));
  near(mixed.left_n + mixed.right_n, 1100, 1.0e-12);
  near(2 * mixed.right_n, 800 + 100 * 0.5 + 200 * 1.5, 1.0e-12);
  oracle("mixed peak x m", mixed.peak_position_m, 1.0625);
  oracle("mixed moment N m", mixed.peak_moment_nm, 275.78125);

  // Independent virtual work quadrature: actual moment times a unit midpoint-load moment / EI.
  double deflection = 0.0;
  constexpr int intervals = 20000;
  constexpr double dx = 2.0 / intervals;
  for (int i = 0; i < intervals; ++i) {
    const double x = (i + 0.5) * dx;
    const double moment =
        525 * x - 200 * x * x - 100 * std::max(0.0, x - 0.5) - 200 * std::max(0.0, x - 1.5);
    deflection += dx * moment * 0.5 * std::min(x, 2.0 - x) / ei;
  }
  oracle("mixed midspan m", mixed.midspan_deflection_m, deflection, 1.0e-8);
  std::swap(pair.front(), pair.back());
  const auto sorted = checked(SurfaceLoads::evaluate(beam, {2000, pair}));
  require(mixed.peak_moment_nm == sorted.peak_moment_nm &&
              mixed.midspan_deflection_m == sorted.midspan_deflection_m,
          "contact order changed the solution");

  Beam thick = beam;
  thick.thickness_m *= 2.0;
  const auto stiff = checked(SurfaceLoads::evaluate(thick, {0, center}));
  near(stiff.midspan_deflection_m, point.midspan_deflection_m / 8.0, 1.0e-15);
  near(stiff.peak_stress_pa, point.peak_stress_pa / 4.0, 1.0e-8);
}

} // namespace

void surface() {
  pressure_and_forces();
  superposition();
  const double inf = std::numeric_limits<double>::infinity();
  for (const Beam bad : {Beam{-1}, Beam{2, 0}, Beam{2, 0.2, -0.5}, Beam{2, 0.2, 0.04, inf}}) {
    require(!SurfaceLoads::evaluate(bad, {}), "invalid beam accepted");
  }
  for (const PointLoad bad :
       {PointLoad{-1, 0}, PointLoad{3, 10}, PointLoad{1, -1}, PointLoad{1, inf}}) {
    require(!SurfaceLoads::evaluate({}, {0, {&bad, 1}}), "invalid point accepted");
  }
  const std::array<PointLoad, SurfaceLoads::max_points + 1> excess{};
  require(SurfaceLoads::evaluate({}, {0, excess}).status.code == Error::capacity &&
              !SurfaceLoads::evaluate({}, {-1, {}}),
          "load limits not enforced");
}

void bridge() {
  static_assert(Bridge::plank_count == 6);
  Bridge deck;
  // Binary-exact geometry: sigma = 3 F L / (2 b h^2) = 3072 F Pa for a central force.
  constexpr Beam plank{1.0, 0.125, 0.0625, 10.0e9};
  constexpr double limit_pa = 3072000.0;
  checked(deck.reset(plank, limit_pa));
  const std::array below{PointLoad{0.5, 999.0}};
  const std::array at{PointLoad{0.5, 1000.0}};
  const std::array above{PointLoad{0.5, 1001.0}};
  Bridge::Loads loads{};
  loads.fill({0, below});
  for (int i = 0; i < 120; ++i) {
    checked(deck.step(loads));
    require(deck.events().empty(), "subcritical load broke plank");
  }
  for (const auto& state : deck.planks()) {
    require(!state.broken && state.response.midspan_deflection_m > 0, "missing elastic load");
  }
  checked(deck.step());
  require(deck.planks()[2].response.midspan_deflection_m == 0, "permanent elastic sag");
  loads[4] = {0, above};
  loads[2] = {0, at};
  checked(deck.step(loads));
  const auto events = deck.events();
  require(events.size() == 2 && events[0].plank == 2 && events[1].plank == 4 &&
              events[0].tick == 122 && events[1].tick == 122,
          "wrong fracture timing/order");
  oracle("fracture threshold Pa", events[0].at_failure.peak_stress_pa, limit_pa);
  oracle("overload Pa", events[1].at_failure.peak_stress_pa, limit_pa + 3072.0);
  for (std::size_t i = 0; i < deck.plank_count; ++i) {
    require(deck.planks()[i].broken == (i == 2 || i == 4), "fracture leaked to another plank");
  }

  auto rejected = loads;
  rejected[0] = {0, above};
  rejected[5].pressure_pa = -1;
  require(!deck.step(rejected) && !deck.reset({-1}, limit_pa) && !deck.reset(plank, 0) &&
              !deck.reset(plank, limit_pa, 0, -1) &&
              !deck.reset(plank, limit_pa, Bridge::plank_count + 1) && deck.tick() == 122 &&
              deck.events().size() == 2 && !deck.planks()[0].broken,
          "rejection changed the bridge or consumed events");
  checked(deck.step(loads));
  require(deck.events().empty() && deck.planks()[4].broken && deck.planks()[4].response.left_n == 0,
          "broken plank supported a load or fired twice");
  checked(deck.reset(plank, limit_pa));
  require(deck.tick() == 0 && deck.events().empty() && !deck.planks()[2].broken, "reset failed");
  // Same total force as the overload, but closer to a support. The bending stress is lower.
  const std::array near_support{PointLoad{0.125, 1001.0}};
  loads.fill({0, near_support});
  checked(deck.step(loads));
  require(deck.events().empty(), "force alone triggered fracture");
  loads[0] = {16000.0, {}}; // 2000 N uniformly distributed gives the same peak as 1000 N at centre.
  checked(deck.step(loads));
  require(deck.events().size() == 1 && deck.events().front().plank == 0,
          "uniform pressure did not trigger fracture");
  checked(deck.reset(plank, limit_pa));
  loads.fill({0, above});
  checked(deck.step(loads));
  require(deck.events().size() == Bridge::plank_count, "simultaneous failures lost");
}

} // namespace wind::nature::test
