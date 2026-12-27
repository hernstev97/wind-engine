#include "test.hpp"

#include <chrono>

namespace {

using namespace wind::placement;
using Clock = std::chrono::steady_clock;

double measure(BridgeAssembly& deck, bool active) {
  constexpr std::size_t samples = 10000;
  constexpr std::size_t warmup = 500;
  constexpr auto count = wind::nature::SurfaceLoads::max_points;
  std::array<MovingLoad, BridgeAssembly::plank_count * count> loads{};
  std::array<double, samples> timing{};
  std::size_t moving = 0;
  double previous = 0;
  for (std::size_t i = 0; i < samples + warmup; ++i) {
    for (const auto& item : deck.colliders()) {
      for (std::size_t j = 0; j < count; ++j) {
        auto p = test::top(item.box);
        p.x += static_cast<double>((i + j * 7) % 191) / 100 - 0.95;
        loads[item.plank * count + j] = {p, 4};
      }
    }
    const auto contacts =
        active ? std::span<const MovingLoad>(loads) : std::span<const MovingLoad>{};
    const auto start = Clock::now();
    const auto status = deck.step(contacts);
    const auto stop = Clock::now();
    test::checked(status);
    if (i >= warmup) {
      timing[i - warmup] = std::chrono::duration<double, std::milli>(stop - start).count();
    }
    for (const auto& plank : deck.planks()) {
      const auto sag = plank.deflection_mm;
      test::require(!plank.broken && (active ? std::isnormal(sag) && sag > 0 : sag == 0),
                    "wrong benchmark state");
      if (sag != previous) {
        ++moving;
      }
    }
    previous = deck.planks().front().deflection_mm;
  }
  test::require(active ? moving > 5 * samples : moving == 0, "inactive motion benchmark");
  std::ranges::sort(timing);
  const double p95 = timing[95 * samples / 100 - 1];
  std::cout << "contacts=" << (active ? loads.size() : 0) << " samples=" << samples
            << " changed_planks=" << moving << " p95_ms=" << p95
            << " p99_ms=" << timing[99 * samples / 100 - 1] << " limit_ms=0.5\n";
  return p95;
}

void mask() {
  const auto scene = test::ground();
  const std::array curve{PathPoint{-14000, 0}, PathPoint{-4000, 4000}, PathPoint{14000, 0}};
  PathSpline path;
  test::checked(path.build(scene, curve, 1500, {50}));
  std::size_t cleared = 0;
  const auto start = Clock::now();
  for (int i = 0; i < 100000; ++i) {
    if (path.excludes_vegetation((i % 400) * 80 - 16000, (i / 400) * 80 - 10000)) {
      ++cleared;
    }
  }
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
  test::require(cleared > 5000 && cleared < 10000, "inactive path mask");
  std::cout << "mask_queries=100000 segments=" << path.samples().size() - 1
            << " cleared=" << cleared << " total_ms=" << ms << '\n';
}

} // namespace

int main() {
  BridgeAssembly deck;
  test::checked(deck.reset({}, {2, 0, 0}));
  const auto moving = measure(deck, true);
  const auto resting = measure(deck, false);
  mask();
  return moving < 0.5 && resting < 0.5 ? 0 : 4;
}
