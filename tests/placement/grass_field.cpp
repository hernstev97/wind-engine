#include "heap_counter.hpp"
#include "test.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/layout.hpp>
#include <wind/sim/ball.hpp>

namespace {
using namespace wind;
using namespace placement::test;

void scatter(const world::Snapshot& scene, const placement::GrassField& grass) {
  const auto rows = grass.meadow().instances();
  require(rows.size() >= 100000, "Insufficient meadow density");
  const auto& water = scene.lakes.at(0);
  const auto& deck = scene.placements.at(1);
  const auto axis = deck.end.x - deck.position.x;
  const auto rise = deck.end.y - deck.position.y;
  const auto length = std::hypot(axis, rise);
  placement::PathSpline path;
  checked(path.build(scene, scene.paths.at(0)));
  for (const auto& blade : rows) {
    const auto p = blade.anchor_m;
    const auto x = p.x - deck.position.x, y = p.y - deck.position.y;
    const auto along = (x * axis + y * rise) / length;
    require(along < 0 || along > length ||
                std::abs(y * axis - x * rise) / length > placement::deck_half_width_m,
            "Grass on planks");
    require(p.z > water.center.z + .05F ||
                std::hypot(p.x - water.center.x, p.y - water.center.y) > water.radius,
            "Grass below water");
    require(blade.normal.z >= .75F, "Grass on steep face");
    require(!path.excludes_vegetation(static_cast<int>(std::round(p.x * 1000)),
                                      static_cast<int>(std::round(p.y * 1000)), 290),
            "Grass on path");
  }
  std::cout << "valid=" << rows.size() << " water=0 path=0 steep=0 deck=0\n";
}

double mean_depth(const placement::GrassField& field, double y) {
  double sum = 0;
  std::size_t n = 0;
  for (const auto& b : field.meadow().instances()) {
    if (std::abs(b.anchor_m.x) < 2 && std::abs(b.anchor_m.y - y) < .20) {
      sum += b.trample_depth_m;
      ++n;
    }
  }
  require(n > 25, "Empty track probe");
  return sum * 1000 / static_cast<double>(n);
}

void traverse(const world::Snapshot& scene) {
  sim::BallRun ball;
  checked(ball.start(scene, scene.placements.at(0).position));
  placement::GrassField grass;
  checked(grass.build(scene, {}, true));
  scatter(scene, grass);
  const auto before = calls.load();
  std::size_t contacts = 0;
  double first = 0, second = 0, control = 0;
  float cell_first = 0, cell_second = 0;
  const auto start = std::chrono::steady_clock::now();
  for (unsigned tick = 1; tick <= 500; ++tick) {
    const auto hit = ball.advance_tracked();
    checked(hit.status);
    const auto p = hit.value.point_m;
    const auto impulse = hit.value.impulse_ns;
    if (impulse > 0) {
      ++contacts;
      require(std::abs(p.y + 10.5F) < .25F, "Ground contact left the lane");
    }
    checked(grass.step({p.x, p.y}, impulse));
    if (tick == 240 || tick == 500) {
      checked(grass.pack());
      const auto pose = ball.sample();
      checked(pose.status);
      const auto field = grass.read();
      require(field.tick == tick && pose.value.body.tick == tick, "Skipped a contact step");
      // Cell centre (0.125, -10.375) m. Read the accumulated MeadowView directly.
      const float cell = field.depth_m[86 * field.grid.columns + 128];
      const double depth = mean_depth(grass, -10.43);
      control += mean_depth(grass, -8.5);
      if (tick == 240) {
        require(pose.value.body.position.x > 5, "Ball never cleared first pass");
        cell_first = cell;
        first = depth;
      } else {
        require(pose.value.body.position.x < -4, "Ball never returned");
        cell_second = cell;
        second = depth;
      }
    }
  }
  const auto elapsed = std::chrono::steady_clock::now() - start;
  const auto allocations = calls.load() - before;
  std::cout << "contacts=" << contacts << " first_mm=" << first << " second_mm=" << second
            << " control_mm=" << control << " field_mm=" << cell_first * 1000 << ","
            << cell_second * 1000 << " allocations=" << allocations
            << " tick_ms=" << std::chrono::duration<double, std::milli>(elapsed).count() / 500
            << '\n';
  require(!allocations && contacts > 350, "Inactive or allocating tracked playback");
  require(first > 65 && second > first + 20 && control == 0 && cell_first > .08F &&
              cell_second > cell_first + .02F,
          "Missing persistent return track");
}

void controls(world::Snapshot scene) {
  // A standalone bridge still needs the mask when its path is removed.
  scene.paths.clear();
  placement::GrassField field;
  checked(field.build(scene, {}, false));
  const auto rows = field.meadow().instances();
  require(std::ranges::none_of(rows,
                               [](const auto& b) {
                                 return std::abs(b.anchor_m.x) < 4.0F && std::abs(b.anchor_m.y) < 1;
                               }),
          "Bridge mask depends on path");
  sim::BallRun ball;
  checked(ball.start(scene, {0, 0, .6F}));
  for (int i = 0; i < 5; ++i) {
    const auto load = ball.advance_tracked();
    checked(load.status);
    require(load.value.impulse_ns == 0, "Plank load reached terrain");
  }
  checked(field.step({-26, 23}, 5));
  checked(field.step({}, 0));
  checked(field.step({26, 23}, 5));
  checked(field.pack());
  bool west = false, east = false;
  for (const auto& blade : rows) {
    require(blade.bend_x_m == 0 && blade.bend_y_m == 0, "Still air deflected a blade");
    if (blade.trample_depth_m > 0) {
      require(std::abs(blade.anchor_m.y - 23) < 1 && std::abs(std::abs(blade.anchor_m.x) - 26) < 1,
              "Bridged free flight or rescaled the metric field");
      west |= blade.anchor_m.x < 0;
      east |= blade.anchor_m.x > 0;
    }
  }
  require(west && east, "Outer anchors outside simulation");
}
} // namespace

int main(int argc, char** argv) {
  using namespace wind;
  using namespace placement::test;
#if __has_feature(address_sanitizer)
  require(__sanitizer_install_malloc_and_free_hooks(
              [](const volatile void*, std::size_t) { ++calls; }, [](const volatile void*) {}) > 0,
          "Missing ASan allocation hook");
#endif
  require(argc == 3, "Expected scene and test");
  world::World world;
  checked(world.load_file(argv[1]));
  if (std::string_view(argv[2]) == "roll") {
    traverse(*world.snapshot());
  } else {
    controls(*world.snapshot());
  }
}
