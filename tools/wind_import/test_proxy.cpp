#include "scan.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>

#if __has_feature(address_sanitizer)
#include <atomic>
#include <sanitizer/allocator_interface.h>
namespace {
std::atomic_size_t calls{};
}
#endif

int main(int argc, char** argv) {
  if (argc != 2) {
    return 1;
  }
#if __has_feature(address_sanitizer)
  if (__sanitizer_install_malloc_and_free_hooks(
          [](const volatile void*, std::size_t) { calls.fetch_add(1, std::memory_order_relaxed); },
          [](const volatile void*) {}) <= 0) {
    return 1;
  }
#endif
  const std::filesystem::path imported(argv[1]);
  wind::assets::Rock rock;
  for (const auto* id : {"rock_07", "rock_09", "namaqualand_boulder_03", "namaqualand_boulder_04",
                         "namaqualand_boulder_06", "boulder_01"}) {
#if __has_feature(address_sanitizer)
    const auto baseline = calls.load();
#endif
    if (const auto status = wind::assets::load_rock(imported, id, rock); !status) {
      std::fprintf(stderr, "%s: %s\n", id, status.message.c_str());
      return 1;
    }
#if __has_feature(address_sanitizer)
    const auto before = calls.load();
    if (before == baseline) {
      return 1;
    }
#endif
    const auto& proxy = rock.proxy;
    const auto rebuilt = wind::assets::make_proxy(rock.levels[0]);
    using Bytes = std::array<std::byte, sizeof(proxy)>;
    if (std::bit_cast<Bytes>(proxy) != std::bit_cast<Bytes>(rebuilt) ||
        !(proxy.distance(proxy.center) < 0) ||
        !(proxy.distance({proxy.high.x + 1, proxy.center.y, proxy.center.z}) >= .999F) ||
        !rock.lod(3).empty()) {
      return 1;
    }
    for (std::size_t level = 0; level < 3; ++level) {
      auto view = rock.lod(level);
      if (view.empty()) {
        return 1;
      }
      for (const auto& corner : view) {
        const auto p = corner.position;
        const float x = p.x - proxy.center.x, y = p.y - proxy.center.y, z = p.z - proxy.center.z;
        if (!(proxy.distance(p) <= 0 && std::sqrt(x * x + y * y + z * z) <= proxy.radius)) {
          return 1;
        }
      }
    }
#if __has_feature(address_sanitizer)
    if (calls.load() != before) {
      return 1;
    }
    std::printf("%s: %zu load allocations, no runtime allocations\n", id, before - baseline);
#endif
  }
  const auto* previous = rock.lod(0).data();
  return wind::assets::load_rock(imported, "../missing", rock) || previous != rock.lod(0).data()
             ? 1
             : 0;
}
