#include "meadow_scene.hpp"

#include <chrono>

namespace wind::placement::test {
namespace {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

double ms(Time start, Time end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

template <std::size_t N> double p95(std::array<double, N>& samples) {
  std::ranges::sort(samples);
  return samples[(N * 95 + 99) / 100 - 1];
}

int benchmark() {
  MeadowScene scene;
  auto& packer = scene.packer;
  std::array<double, 30> build{}, from_snapshot{};
  for (std::size_t i = 0; i < build.size(); ++i) {
    const auto start = Clock::now();
    checked(packer.build(*scene.terrain, scene.paths));
    const auto ready = Clock::now();
    build[i] = ms(start, ready);
    require(packer.instances().size() == scene.ids.size(), "incomplete cached-mask rebuild");
    const auto fresh = Clock::now();
    checked(packer.build(*scene.terrain));
    from_snapshot[i] = ms(fresh, Clock::now());
    require(packer.instances().size() == scene.ids.size(), "incomplete rebuild");
  }

  ActiveMeadow meadow;
  constexpr std::size_t warmup = 120, samples = 600;
  std::array<double, samples> history{}, update{}, cull{}, combined{}, prep{}, settled{};
  std::vector<float> prior(packer.instances().size());
  const auto frustum = camera();
  std::size_t moving = 0, marked = 0;
  std::uint32_t visible = 0;
  for (std::size_t i = 0; i < warmup + samples; ++i) {
    if (i == warmup + samples - 1) {
      std::ranges::transform(packer.instances(), prior.begin(), &PackedGrassInstance::bend_y_m);
    }
    meadow.advance();
    const auto start = Clock::now();
    const auto field = meadow.read_tracks();
    const auto mapped = Clock::now();
    checked(packer.update_from_meadow(field));
    const auto packed = Clock::now();
    const auto result = GrassFrustumCuller::cull(packer, frustum, scene.ids);
    const auto end = Clock::now();
    checked(result.status);
    visible = result.visible_count;
    require(visible >= 25000, "underfilled frustum");
    if (i >= warmup) {
      history[i - warmup] = ms(start, mapped);
      update[i - warmup] = ms(mapped, packed);
      cull[i - warmup] = ms(packed, end);
      combined[i - warmup] = ms(mapped, end);
      prep[i - warmup] = ms(start, end);
    }
  }
  for (std::size_t i = 0; i < prior.size(); ++i) {
    const auto& blade = packer.instances()[i];
    if (std::abs(blade.bend_y_m - prior[i]) > 1e-6F) {
      ++moving;
    }
    if (blade.trample_depth_m > 0.001F) {
      ++marked;
    }
  }
  require(moving >= 25000 && marked >= 100, "inactive wind or contact mask");

  checked(meadow.wind.reset({}));
  for (std::size_t i = 0; i < 3600 + samples; ++i) {
    meadow.wind.step();
    checked(meadow.field.step(meadow.wind));
    const auto field = meadow.read_tracks();
    const auto start = Clock::now();
    checked(packer.update_from_meadow(field));
    const auto end = Clock::now();
    if (i >= 3600) {
      settled[i - 3600] = ms(start, end);
    }
  }
  for (const auto& blade : packer.instances()) {
    require(blade.bend_x_m == 0 && blade.bend_y_m == 0, "residual motion after decay");
    for (const auto value : {blade.trample_depth_m, blade.lay_x, blade.lay_y}) {
      require(value == 0 || std::isnormal(value), "invalid or subnormal imprint");
    }
  }

  const double build_ms = p95(build), update_ms = p95(update), cull_ms = p95(cull);
  const double combined_ms = p95(combined), settled_ms = p95(settled),
               fresh_ms = p95(from_snapshot);
  std::cout << "instances=" << prior.size() << " visible=" << visible << " moving=" << moving
            << " marked=" << marked << " builds=" << build.size() << " warmup=" << warmup
            << " samples=" << samples << " build_p95_ms=" << build_ms
            << " build_with_spline_p95_ms=" << fresh_ms << " history_p95_ms=" << p95(history)
            << " update_p95_ms=" << update_ms << " cull_p95_ms=" << cull_ms
            << " update_cull_p95_ms=" << combined_ms << " history_update_cull_p95_ms=" << p95(prep)
            << " quiet_ticks=3600 settled_update_p95_ms=" << settled_ms
            << " settled_ratio=" << settled_ms / update_ms << " residuals=0 subnormals=0\n";
  return build_ms <= 100 && fresh_ms <= 250 && update_ms <= 2 && cull_ms <= 1 && combined_ms <= 3 &&
                 settled_ms <= 2 * update_ms
             ? 0
             : 4;
}

} // namespace
} // namespace wind::placement::test

int main() {
  return wind::placement::test::benchmark();
}
