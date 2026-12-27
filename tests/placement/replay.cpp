#include "test.hpp"

#include <cstddef>
#include <span>
#include <type_traits>
#if __has_feature(address_sanitizer)
#include <atomic>
#include <sanitizer/allocator_interface.h>
#endif

namespace wind::placement::test {
namespace {

// Write scalar representations, including signed zeros. No padding, addresses or formatted floats.
template <typename T> void scalar(const T& value) {
  static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
  const auto raw = std::as_bytes(std::span(&value, 1));
  std::cout.write(reinterpret_cast<const char*>(raw.data()),
                  static_cast<std::streamsize>(raw.size()));
}

template <typename V> void vector(V v) {
  scalar(v.x);
  scalar(v.y);
  scalar(v.z);
}

void box(const ColliderBox& collider) {
  vector(collider.center_m);
  vector(collider.half_extents_m);
  vector(collider.axis_x);
}

void response(const nature::BeamResponse& r) {
  scalar(r.left_n);
  scalar(r.right_n);
  scalar(r.peak_moment_nm);
  scalar(r.peak_position_m);
  scalar(r.peak_stress_pa);
  scalar(r.midspan_deflection_m);
}

constexpr std::array route{PathPoint{-5000, 0}, PathPoint{-1000, 1500}, PathPoint{4000, 500}};

#if __has_feature(address_sanitizer)
std::atomic_size_t calls{};
#endif

} // namespace

void dump(bool changed) {
  auto scene = ground(-1, 0.125F);
  scene.lakes.push_back({"pond", {0, 1, 0}, 1, 1});
  PathSpline road;
  checked(road.build(scene, route, changed ? 1510 : 1500));
  require(road.crossings().size() == 1 && !road.strip().triangles.empty(), "inactive replay");
  scalar(road.samples().size());
  for (const auto& s : road.samples()) {
    scalar(s.arc_mm);
    vector(s.position_m);
    vector(s.tangent);
    scalar(s.width_mm);
  }
  scalar(road.crossings().size());
  for (const auto& span : road.crossings()) {
    scalar(span.begin_mm);
    scalar(span.end_mm);
    vector(span.begin_m);
    vector(span.end_m);
  }
  scalar(road.strip().positions_m.size());
  for (std::size_t i = 0; i < road.strip().positions_m.size(); ++i) {
    vector(road.strip().positions_m[i]);
    vector(road.strip().normals[i]);
  }
  scalar(road.strip().triangles.size());
  for (const auto& triangle : road.strip().triangles) {
    for (auto index : triangle) {
      scalar(index);
    }
  }
  for (int i = -10; i <= 10; ++i) {
    scalar(road.distance_to_path_mm(557 * i, 780));
    const auto placed = PropPlacer::place(scene, {0.5F * static_cast<float>(i), 1, 8});
    scalar(placed.code);
    vector(placed.anchor.position);
    vector(placed.anchor.normal);
    scalar(placed.anchor.distance);
    scalar(placed.anchor.chunk_id);
    scalar(placed.anchor.material_id);
  }
  BridgeAssembly deck;
  checked(deck.reset({-2, -1, 0}, {1, 3, 1}));
  for (const auto& support : deck.abutments()) {
    box(support);
  }
  const auto target = top(deck.colliders()[2].box);
  std::size_t released = 0;
  for (int i = 0; i < 180; ++i) {
    auto p = target;
    p.x += (i - 90) / 60.0;
    p.y += (i - 90) / 45.0;
    std::array contacts{MovingLoad{p, i == 90 ? 150.0 : 40.0}, MovingLoad{{-0.58, 1.06, 1.24}, 14}};
    checked(deck.step(contacts));
    scalar(deck.tick());
    for (const auto& plank : deck.planks()) {
      response(plank.beam);
      scalar(plank.deflection_mm);
      scalar(plank.broken);
    }
    scalar(deck.colliders().size());
    for (const auto& collider : deck.colliders()) {
      scalar(collider.plank);
      box(collider.box);
    }
    scalar(deck.events().size());
    for (const auto& event : deck.events()) {
      ++released;
      scalar(event.tick);
      scalar(event.plank);
      response(event.at_failure);
      box(event.released);
    }
  }
  require(released == 1 && deck.planks()[2].broken && std::cout.good(), "incomplete replay");
}

#if __has_feature(address_sanitizer)
void allocations() {
  const int hooks = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { calls.fetch_add(1, std::memory_order_relaxed); },
      [](const volatile void*) {});
  require(hooks > 0, "allocation hook unavailable");
  const auto baseline = calls.load();
  BridgeAssembly deck;
  checked(deck.reset({}, {2, 0, 0}));
  const auto scene = ground();
  PathSpline road;
  checked(road.build(scene, route, 1500));
  const auto before = calls.load();
  require(before > baseline, "ASan missed setup allocations");
  std::size_t events = 0;
  double sum = 0;
  std::array<MovingLoad, 6 * nature::SurfaceLoads::max_points> full{};
  for (std::size_t i = 0; i < full.size(); ++i) {
    auto p = top(deck.colliders()[i % 6].box);
    p.x = static_cast<double>((i * 13) % 97) / 50;
    full[i] = {p, 3};
  }
  for (int i = 0; i < 3600; ++i) {
    const std::array loads{MovingLoad{{(i % 60) / 30.0, -0.3, 0.24}, 60},
                           MovingLoad{{1, 0.1, 0.24}, i == 1800 ? 300.0 : 20.0}};
    checked(i % 2 == 0 ? deck.step(loads) : deck.step(full));
    events += deck.events().size();
    sum += deck.planks()[1].deflection_mm + road.distance_to_path_mm(i, -i);
    require(deck.colliders().size() == 6 - events && PropPlacer::place(scene, {0, 0, 1}) &&
                road.excludes_vegetation(-1000, 1500),
            "invalid hot-path query");
  }
  const auto after = calls.load();
  require(events == 1 && deck.planks()[3].broken && sum > 0 && deck.tick() == 3600,
          "inactive allocation test");
  require(after == before, "heap allocation in step or read");
  std::cout << "ASan setup allocations=" << before - baseline
            << " steps=3600 peak_contacts=96 fractures=" << events
            << " steady_allocations=" << after - before << '\n';
}
#endif

} // namespace wind::placement::test
