#include <algorithm>
#include <barrier>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <source_location>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <wind/sim/simulation.hpp>
#include <wind/world/world.hpp>

#if __has_feature(address_sanitizer)
#include <sanitizer/allocator_interface.h>
#endif

namespace {

#if __has_feature(address_sanitizer)
thread_local std::size_t heap_allocations{};
#endif

using wind::sim::BodyHandle;
using wind::sim::BodyState;
using wind::sim::Error;
using wind::sim::Simulation;
using wind::world::TerrainChunkMesh;
using wind::world::Vec3;

[[noreturn]] void fail(std::string_view message,
                       std::source_location where = std::source_location::current()) {
  std::cerr << "Physics test failed at line " << where.line() << ": " << message << '\n';
  std::abort();
}

void require(bool ok, std::string_view message,
             std::source_location where = std::source_location::current()) {
  if (!ok) {
    fail(message, where);
  }
}

template <typename T>
T checked(wind::sim::Result<T> result,
          std::source_location where = std::source_location::current()) {
  require(static_cast<bool>(result), result.status.message, where);
  return std::move(result.value);
}

void checked(wind::sim::Status status,
             std::source_location where = std::source_location::current()) {
  require(static_cast<bool>(status), status.message, where);
}

struct Frame {
  BodyState falling;
  BodyState outside;
  bool contact{};
  bool operator==(const Frame&) const = default;
};

struct Drop {
  std::unique_ptr<Simulation> sim = checked(Simulation::create());
  BodyHandle ground, falling, outside;

  Drop() {
    constexpr Vec3 start{-4.25F, -2.5F, 3.0F};
    wind::world::World world;
    const auto loaded = world.load(R"({"schema":1,"commands":[]})");
    require(static_cast<bool>(loaded), loaded.message);
    const auto scene = world.snapshot();
    require(scene != nullptr, "missing snapshot");
    static_assert(std::tuple_size_v<decltype(scene->chunks)> == Simulation::terrain_capacity);
    const auto surface = scene->surface_below(start, 5);
    if (!surface || surface->position.z != 0) {
      fail("missing terrain under sphere");
    }
    for (const auto& chunk : scene->chunks) {
      require(chunk != nullptr, "missing physics chunk");
      const auto collider = checked(sim->add_terrain(*chunk));
      if (chunk->id == surface->chunk_id) {
        ground = collider;
      }
    }
    auto overflow = *scene->chunks.front();
    overflow.id = Simulation::terrain_capacity;
    require(sim->add_terrain(overflow).status.code == Error::capacity, "unbounded terrain count");
    falling = checked(sim->add_sphere(start, 0.5F));
    outside = checked(sim->add_sphere({40, 0, 3}, 0.5F));
    require(checked(sim->sample(falling)).position == start, "wrong initial position");
    // Both World and Snapshot die here. Collision data must have its own lifetime.
  }

  Frame advance() {
#if __has_feature(address_sanitizer)
    const auto before = heap_allocations;
#endif
    checked(sim->step());
    const Frame frame{checked(sim->sample(falling)), checked(sim->sample(outside)),
                      checked(sim->in_contact(ground, falling))};
#if __has_feature(address_sanitizer)
    // Broad-phase scratch warms once for each of the two collision layers.
    if (frame.falling.tick > 2) {
      require(before == heap_allocations, "heap allocation during steady-state update");
    }
#endif
    return frame;
  }
};

void deterministic_drop() {
  static_assert(Simulation::ticks_per_second == 60);
  constexpr std::uint64_t steps = 180;
  std::barrier exchange(2);
  Frame mailbox;
  std::jthread worker([&] {
    exchange.arrive_and_wait();
    Drop replay;
    for (std::uint64_t i = 0; i < steps; ++i) {
      mailbox = replay.advance();
      exchange.arrive_and_wait();
      exchange.arrive_and_wait();
    }
  });
  exchange.arrive_and_wait();
#if __has_feature(address_sanitizer)
  const auto before_load = heap_allocations;
#endif
  Drop control;
#if __has_feature(address_sanitizer)
  require(heap_allocations > before_load, "allocator hook did not see scene initialization");
#endif
  std::uint64_t first_contact = 0;
  float peak_penetration = 0.0F;
  for (std::uint64_t tick = 1; tick <= steps; ++tick) {
    const auto expected = control.advance();
    exchange.arrive_and_wait();
    const Frame observed = mailbox;
    exchange.arrive_and_wait();
    require(observed == expected, "independent simulations diverged");
    const auto& ball = observed.falling;
    require(ball.tick == tick && observed.outside.tick == tick, "incorrect fixed step count");

    // Independent semi-implicit Euler oracle in double precision, with damping disabled.
    const auto n = static_cast<double>(tick);
    const double z = 3.0 - 9.81 * n * (n + 1.0) / (2.0 * 60.0 * 60.0);
    require(std::abs(observed.outside.position.z - z) < 0.0001, "unexpected floor outside mesh");
    if (tick <= 42) {
      require(ball.active && !observed.contact, "premature contact or sleep");
      require(std::abs(ball.position.z - z) < 0.00001, "wrong free fall trajectory");
      require(std::abs(ball.velocity.z + 9.81 * n / 60.0) < 0.00001, "wrong acceleration");
    }
    if (observed.contact && first_contact == 0) {
      first_contact = tick;
    }
    peak_penetration = std::max(peak_penetration, 0.5F - ball.position.z);
  }
  worker.join();
  const auto& rest = mailbox.falling;
  require(first_contact >= 43 && first_contact <= 45, "no contact with ray-selected chunk");
  require(peak_penetration < 0.003F, "excessive penetration during impact");
  require(!rest.active && rest.velocity == Vec3{} && std::abs(rest.position.z - 0.5F) < 0.003F,
          "sphere did not come to rest on terrain");
  std::cout << "Jolt: 2 independent runs x " << steps << " ticks at 60 Hz, first contact "
            << first_contact << ", rest z " << rest.position.z << " m, peak penetration "
            << peak_penetration << " m, free sphere z " << mailbox.outside.position.z << " m\n";
}

void stacked_surfaces() {
  TerrainChunkMesh mesh;
  for (const float z : {-1.0F, 1.5F}) {
    const auto i = static_cast<std::uint32_t>(mesh.positions.size());
    mesh.positions.insert(mesh.positions.end(), {{-3, -3, z}, {3, -3, z}, {3, 3, z}, {-3, 3, z}});
    mesh.normals.insert(mesh.normals.end(), 4, {0, 0, 1});
    mesh.triangles.push_back({{i, i + 1, i + 2}, 1200});
    mesh.triangles.push_back({{i, i + 2, i + 3}, 1300});
  }
  auto simulation = checked(Simulation::create());
  const auto surface = checked(simulation->add_terrain(mesh));
  require(simulation->add_terrain(mesh).status.code == Error::invalid_mesh,
          "accepted duplicate terrain chunk");
  const auto upper = checked(simulation->add_sphere({0, 0, 4}, 0.5F));
  const auto lower = checked(simulation->add_sphere({0, 0, 0.5F}, 0.5F));
  for (int i = 0; i < 180; ++i) {
    checked(simulation->step());
  }
  require(std::abs(checked(simulation->sample(upper)).position.z - 2.0F) < 0.003F,
          "missed upper mesh");
  require(std::abs(checked(simulation->sample(lower)).position.z + 0.5F) < 0.003F,
          "missed lower mesh at identical XY");
  checked(simulation->remove(surface));
  for (int i = 0; i < 10; ++i) {
    checked(simulation->step());
  }
  require(checked(simulation->sample(upper)).position.z < 1.9F &&
              checked(simulation->sample(lower)).position.z < -0.6F,
          "removed surface left sleeping bodies suspended");

  const auto rejects = [&](const TerrainChunkMesh& input) {
    require(simulation->add_terrain(input).status.code == Error::invalid_mesh, "accepted bad mesh");
  };
  rejects({});
  auto invalid = mesh;
  invalid.triangles.front().indices[1] = 100;
  rejects(invalid);
  invalid = mesh;
  invalid.triangles.front().indices[1] = 0;
  rejects(invalid);
  invalid = mesh;
  invalid.triangles.push_back(mesh.triangles.front());
  rejects(invalid);
  invalid = mesh;
  invalid.normals.pop_back();
  rejects(invalid);
  invalid = mesh;
  invalid.positions.front().z = std::numeric_limits<float>::quiet_NaN();
  rejects(invalid);
}

void handles_and_validation() {
  auto sim = checked(Simulation::create());
  for (float radius : {0.0F, -1.0F, std::numeric_limits<float>::infinity(),
                       std::numeric_limits<float>::quiet_NaN()}) {
    require(sim->add_sphere({}, radius).status.code == Error::invalid_sphere,
            "accepted bad radius");
  }
  require(sim->add_sphere({0, 0, std::numeric_limits<float>::infinity()}, 1).status.code ==
              Error::invalid_sphere,
          "accepted bad position");
  const auto original = checked(sim->add_sphere({}, 1));
  auto other = checked(Simulation::create());
  const auto foreign = checked(other->add_sphere({}, 1));
  require(sim->sample(foreign).status.code == Error::stale_handle, "accepted foreign handle");
  other.reset();
  require(sim->remove(foreign).code == Error::stale_handle, "accepted expired handle");
  checked(sim->remove(original));
  require(sim->remove(original).code == Error::stale_handle, "removed a body twice");
  for (int i = 0; i < 300; ++i) {
    const auto next = checked(sim->add_sphere({1, 2, 3}, 1));
    require(sim->sample(original).status.code == Error::stale_handle, "revived stale generation");
    require(sim->in_contact(original, next).status.code == Error::stale_handle,
            "queried stale contact");
    checked(sim->remove(next));
  }
  // Deliberately overlap every pair to exercise contact capacity, even in Debug.
  const auto first = checked(sim->add_sphere({}, 0.5F));
  for (std::uint32_t i = 1; i < Simulation::body_capacity; ++i) {
    checked(sim->add_sphere({0.005F * static_cast<float>(i), 0, 0}, 0.5F));
  }
  require(sim->add_sphere({}, 1).status.code == Error::capacity, "unexpected capacity behavior");
  checked(sim->remove(first));
  const auto reused = checked(sim->add_sphere({}, 0.5F));
  checked(sim->step());
  require(checked(sim->sample(reused)).position.x < 0, "missing separation at full capacity");
}

} // namespace

int main() {
#if __has_feature(address_sanitizer)
  const auto hooks = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { ++heap_allocations; }, [](const volatile void*) {});
  require(hooks > 0, "could not install allocation counter");
#endif
  deterministic_drop();
  stacked_surfaces();
  handles_and_validation();
}
