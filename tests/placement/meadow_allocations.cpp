#include "meadow_scene.hpp"

#include <atomic>
#include <new>
#if __has_feature(address_sanitizer)
#include <sanitizer/allocator_interface.h>
#endif

namespace {
std::atomic_size_t calls{};
}

#if !__has_feature(address_sanitizer)
// Count direct heap calls from the executable and its static archives in Release.
// The independent ASan hook below additionally covers shared-library allocations.
// Keep linker-specific names in symbol labels, outside the C++ identifier space.
extern "C" {
void* real_malloc(std::size_t n) asm("__real_malloc");
void* count_malloc(std::size_t n) asm("__wrap_malloc");
void* count_malloc(std::size_t n) {
  ++calls;
  return real_malloc(n);
}

void* real_calloc(std::size_t n, std::size_t size) asm("__real_calloc");
void* count_calloc(std::size_t n, std::size_t size) asm("__wrap_calloc");
void* count_calloc(std::size_t n, std::size_t size) {
  ++calls;
  return real_calloc(n, size);
}

void* real_realloc(void* p, std::size_t n) asm("__real_realloc");
void* count_realloc(void* p, std::size_t n) asm("__wrap_realloc");
void* count_realloc(void* p, std::size_t n) {
  ++calls;
  return real_realloc(p, n);
}

void* real_aligned_alloc(std::size_t alignment, std::size_t n) asm("__real_aligned_alloc");
void* count_aligned_alloc(std::size_t alignment, std::size_t n) asm("__wrap_aligned_alloc");
void* count_aligned_alloc(std::size_t alignment, std::size_t n) {
  ++calls;
  return real_aligned_alloc(alignment, n);
}

void* real_allocate(std::size_t n) asm("__real__Znwm");
void* count_allocate(std::size_t n) asm("__wrap__Znwm");
void* count_allocate(std::size_t n) {
  ++calls;
  return real_allocate(n);
}

void* real_array(std::size_t n) asm("__real__Znam");
void* count_array(std::size_t n) asm("__wrap__Znam");
void* count_array(std::size_t n) {
  ++calls;
  return real_array(n);
}

void* real_aligned(std::size_t n, std::align_val_t alignment) asm("__real__ZnwmSt11align_val_t");
void* count_aligned(std::size_t n, std::align_val_t alignment) asm("__wrap__ZnwmSt11align_val_t");
void* count_aligned(std::size_t n, std::align_val_t alignment) {
  ++calls;
  return real_aligned(n, alignment);
}

void* real_aligned_array(std::size_t n,
                         std::align_val_t alignment) asm("__real__ZnamSt11align_val_t");
void* count_aligned_array(std::size_t n,
                          std::align_val_t alignment) asm("__wrap__ZnamSt11align_val_t");
void* count_aligned_array(std::size_t n, std::align_val_t alignment) {
  ++calls;
  return real_aligned_array(n, alignment);
}
}
#endif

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
