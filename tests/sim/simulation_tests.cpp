#include <algorithm>
#include <array>
#include <barrier>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <source_location>
#include <string>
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

struct Crossing {
  std::string_view name, center;
  Vec3 start, direction;
  unsigned entry, exit;
};

void roll_over_edit(const Crossing& route) {
  wind::world::World world;
  require(static_cast<bool>(world.load(R"({"schema":1,"generator":2,"commands":[]})")),
          "initial mesh");
  auto simulation = checked(Simulation::create());
  std::array<BodyHandle, Simulation::terrain_capacity> ground;
  const auto flat = world.snapshot();
  for (const auto& mesh : flat->chunks) {
    ground.at(mesh->id) = checked(simulation->add_terrain(*mesh));
  }

  const auto slope = std::string(R"({"schema":1,"id":"slope","op":"terrain.stroke","center_mm":)") +
                     std::string(route.center) +
                     R"(,"delta_mm":3200,"radius_mm":12000,"falloff":"linear"})";
  require(static_cast<bool>(world.apply(slope)), "inclined ramp");
  const auto hill = world.snapshot();
  for (const auto& mesh : hill->chunks) {
    checked(simulation->replace_terrain(ground.at(mesh->id), *mesh));
  }
  require(simulation->replace_terrain(ground[0], *hill->chunks[1]).code == Error::invalid_mesh,
          "replaced the wrong chunk");
  auto invalid = *hill->chunks[0];
  invalid.triangles.front().indices[0] = 999999;
  require(simulation->replace_terrain(ground[0], invalid).code == Error::invalid_mesh,
          "replaced valid terrain with invalid geometry");
  const auto ball = checked(simulation->add_sphere(route.start, 0.4F));
  const auto along = [&](Vec3 p) { return p.x * route.direction.x + p.y * route.direction.y; };
  auto previous = route.start;
  bool left = false;
  bool right = false;
  float slowest = 100.0F;
  float peak_error = 0;
  float peak_slip = 0;
  unsigned crossing = 0;
  unsigned samples = 0;
  for (unsigned tick = 1; tick <= 210; ++tick) {
    checked(simulation->step());
    const auto body = checked(simulation->sample(ball));
    const auto p = body.position;
    const float distance = along(p);
    const float speed = along(body.velocity);
    if (tick == 6) {
      require(body.velocity.z < -0.9F && speed == 0, "missing initial free fall");
    }
    if (distance < -1 && p.z > 2.0F && checked(simulation->in_contact(ground[route.entry], ball))) {
      left = true;
    }
    if (std::abs(distance) < 0.45F) {
      require(speed > 1.0F && body.active && distance > along(previous),
              "stalled at chunk boundary");
      require(std::ranges::any_of(
                  ground,
                  [&](const BodyHandle& h) { return checked(simulation->in_contact(h, ball)); }),
              "no supporting contact at seam");
      slowest = std::min(slowest, speed);
      const auto under = hill->surface_below(p, 1.0F);
      if (!under) {
        fail("fell through the updated mesh");
      }
      peak_error = std::max(peak_error, std::abs(under->distance * under->normal.z - 0.4F));
      // Tangential speed of the point in contact is v + omega x (-r * normal).
      const auto spin = checked(simulation->angular_velocity(ball));
      const auto n = under->normal;
      const Vec3 spin_cross_normal{spin.y * n.z - spin.z * n.y, spin.z * n.x - spin.x * n.z, 0};
      peak_slip = std::max(peak_slip, std::abs(speed - 0.4F * along(spin_cross_normal)));
      ++samples;
    }
    if (distance >= 0 && !crossing) {
      crossing = tick;
      if (route.direction.x != 0 && route.direction.y != 0) {
        const float t = -along(previous) / (distance - along(previous));
        const float miss = std::hypot(std::lerp(previous.x, p.x, t), std::lerp(previous.y, p.y, t));
        require(miss < .08F, "diagonal missed the four-way junction");
        std::cout << route.name << " distance to junction " << 1000 * miss << " mm\n";
      }
    }
    previous = p;
    if (distance > 1.5F && p.z > 1.0F &&
        checked(simulation->in_contact(ground[route.exit], ball))) {
      right = true;
      break;
    }
  }
  std::cout << "Jolt edited slope " << route.name << " crossing tick " << crossing
            << ", minimum forward speed " << slowest << " m/s, peak contact error "
            << 1000.0F * peak_error << " mm, peak forward slip " << peak_slip << " m/s in "
            << samples << " seam samples\n";
  require(left && right && crossing && samples >= 8 && peak_error < 0.008F && peak_slip < 0.1F,
          "no continuous rolling contact across edited chunks");
  checked(simulation->remove(ground[0]));
  require(simulation->replace_terrain(ground[0], *flat->chunks[0]).code == Error::stale_handle,
          "stale terrain replacement");
}

void lake_replaces_support(std::string_view scene) {
  wind::world::World world;
  require(static_cast<bool>(world.load(scene)), "initial bed");
  auto simulation = checked(Simulation::create());
  const auto ground = checked(simulation->add_terrain(*world.snapshot()->chunks[0]));
  const auto ball = checked(simulation->add_sphere({-12, -12, 1.5F}, 0.4F));
  for (int tick = 0; tick < 180; ++tick) {
    checked(simulation->step());
  }
  require(!checked(simulation->sample(ball)).active, "ball never settled");
  require(static_cast<bool>(world.apply(
              R"({"schema":1,"id":"dig","op":"lake","center_mm":[-12000,-12000],)"
              R"("radius_mm":8000,"depth_mm":1950,"water_level_mm":-650,"falloff":"smooth"})")),
          "excavate under sleeping sphere");
  const auto bed = world.snapshot()->chunks[0];
  require(!bed->water.empty(), "lake missing");
  checked(simulation->replace_terrain(ground, *bed));
  require(checked(simulation->sample(ball)).active, "replacement did not wake the sphere");
  bool touched = false;
  unsigned elapsed = 0;
  while (elapsed < 1200 && checked(simulation->sample(ball)).active) {
    checked(simulation->step());
    ++elapsed;
    touched |= checked(simulation->in_contact(ground, ball));
  }
  const auto rest = checked(simulation->sample(ball));
  require(touched && !rest.active && std::abs(rest.position.z + 2.2F) < 0.01F,
          "the sphere must rest on the lowered solid bed, below the free surface");
  std::cout << "Jolt lake edit: woken sphere settled at " << rest.position.z << " m at tick "
            << elapsed << ", water -0.65 m, bed -2.6 m\n";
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
  require(!checked(simulation->sample(upper)).active && !checked(simulation->sample(lower)).active,
          "support removal requires sleeping neighbors");
#if __has_feature(address_sanitizer)
  const auto before_remove = heap_allocations;
#endif
  checked(simulation->remove(surface));
#if __has_feature(address_sanitizer)
  const auto allocations = heap_allocations - before_remove;
  std::cout << "Heap allocations removing support with two sleepers: " << allocations << '\n';
  require(allocations == 0, "heap allocation waking sleeping neighbors");
#endif
  require(checked(simulation->sample(upper)).active && checked(simulation->sample(lower)).active,
          "did not wake all supported bodies");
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
  require(checked(sim->angular_velocity(original)) == Vec3{}, "new sphere already spinning");
  auto other = checked(Simulation::create());
  const auto foreign = checked(other->add_sphere({}, 1));
  require(sim->sample(foreign).status.code == Error::stale_handle, "accepted foreign handle");
  require(sim->angular_velocity(foreign).status.code == Error::stale_handle,
          "queried foreign spin");
  other.reset();
  require(sim->remove(foreign).code == Error::stale_handle, "accepted expired handle");
  checked(sim->remove(original));
  require(sim->remove(original).code == Error::stale_handle, "removed a body twice");
  for (int i = 0; i < 300; ++i) {
    const auto next = checked(sim->add_sphere({1, 2, 3}, 1));
    require(sim->sample(original).status.code == Error::stale_handle, "revived stale generation");
    require(sim->angular_velocity(original).status.code == Error::stale_handle,
            "queried stale spin");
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

int main(int argc, char** argv) {
#if __has_feature(address_sanitizer)
  const auto hooks = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { ++heap_allocations; }, [](const volatile void*) {});
  require(hooks > 0, "could not install allocation counter");
#endif
  require(argc <= 2, "expected one physics suite name");
  const std::string_view suite = argc == 2 ? argv[1] : "all";
  if (suite == "all" || suite == "fixed_step") {
    deterministic_drop();
    lake_replaces_support(R"({"schema":1,"commands":[]})");
    lake_replaces_support(R"({"schema":1,"generator":2,"commands":[]})");
    stacked_surfaces();
    handles_and_validation();
    if (suite == "fixed_step") {
      return 0;
    }
  }
  constexpr float diagonal = 0.70710678F;
  constexpr std::array<Crossing, 4> routes{{
      {"SW-SE", "[-6000,-2700]", {-3.25F, -2.7F, 3.2F}, {1, 0, 0}, 0, 1},
      {"SW-NW", "[-2700,-6000]", {-2.7F, -3.25F, 3.2F}, {0, 1, 0}, 0, 2},
      {"SW-NE", "[-4500,-4500]", {-2.3F, -2.3F, 3.2F}, {diagonal, diagonal, 0}, 0, 3},
      {"SE-NW", "[4500,-4500]", {2.3F, -2.3F, 3.2F}, {-diagonal, diagonal, 0}, 1, 2},
  }};
  bool ran = false;
  for (const auto& route : routes) {
    if (suite == "all" || suite == route.name) {
      roll_over_edit(route);
      ran = true;
    }
  }
  require(ran, "unknown physics suite");
}
