#include "heap_counter.hpp"
#include "meadow_scene.hpp"

int main() {
  using namespace wind::placement;
  using test::checked;
  using test::require;
#if __has_feature(address_sanitizer)
  const auto installed = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { ++calls; }, [](const volatile void*) {});
  require(installed > 0, "missing ASan allocation hook");
#endif
  const auto baseline = calls.load();
  test::MeadowScene scene;
  test::ActiveMeadow meadow;
  const auto before = calls.load();
  require(before > baseline, "allocation counter missed setup");
  std::size_t updates = 0, culls = 0, history = 0;
  for (int tick = 0; tick < 120; ++tick) {
    meadow.advance();
    const auto start = calls.load();
    auto view = meadow.read_tracks();
    history += calls.load() - start;
    // Include first attachment and two geometry changes without reallocating the weights.
    if (tick == 60) {
      view.grid.origin_m.x += 1;
    }
    const auto sample = calls.load();
    checked(scene.packer.update_from_meadow(view));
    updates += calls.load() - sample;
    const auto compact = calls.load();
    const auto ids = scene.visible();
    const auto tiny =
        GrassFrustumCuller::cull(scene.packer, test::camera(), std::span(scene.ids).first(1));
    culls += calls.load() - compact;
    require(tiny.status.code == wind::nature::Error::capacity && tiny.visible_count == ids.size(),
            "inactive short buffer test");
  }
  const auto after = calls.load();
  require(after == before && updates == 0 && culls == 0 && history == 0, "steady heap allocation");
  require(std::ranges::any_of(scene.packer.instances(),
                              [](const auto& blade) {
                                return blade.bend_x_m > 0.01F && blade.trample_depth_m > 0.01F;
                              }),
          "inactive allocation test");
  std::cout << "setup_allocations=" << before - baseline
            << " ticks=120 instances=" << scene.packer.instances().size()
            << " history_allocations=" << history << " update_allocations=" << updates
            << " cull_allocations=" << culls << '\n';
}
