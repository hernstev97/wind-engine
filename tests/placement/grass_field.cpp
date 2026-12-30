#include "heap_counter.hpp"
#include "test.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <span>
#include <vector>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/layout.hpp>
#include <wind/placement/wind_shelter.hpp>
#include <wind/sim/ball.hpp>

namespace {
using namespace wind;
using namespace placement::test;

void wind_schedule() {
  nature::WindField wind;
  constexpr nature::Vec3 probe{2, -9.6, .3};
  const auto outside = wind.sample(probe).value;
  require(outside.x == 0 && outside.y == 0, "Default field should be calm");
  const auto before = calls.load();
  checked(placement::wind_at(wind, 0));
  const auto mean = wind.sample(probe).value;
  checked(placement::wind_at(wind, 120));
  const auto peak = wind.sample(probe).value;
  const auto distant = wind.sample({-32, 32, .3}).value;
  checked(placement::wind_at(wind, 600));
  const auto repeat = wind.sample(probe).value;
  require(calls.load() == before && mean.x > mean.y && mean.y > 0 && distant.x == mean.x &&
              distant.y == mean.y && peak.x > 2 * mean.x && peak.y > 2 * mean.y &&
              repeat.x == peak.x && repeat.y == peak.y,
          "Wind seek, direction, spatial falloff or allocation regression");
}

void scatter(const world::Snapshot& scene, const placement::GrassField& grass) {
  const auto rows = grass.meadow().instances();
  require(rows.size() >= 100000, "Insufficient meadow density");
  require(!scene.lakes.empty(), "Missing water mask");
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
    for (const auto& water : scene.lakes) {
      require(p.z > water.center.z + .05F ||
                  std::hypot(p.x - water.center.x, p.y - water.center.y) > water.radius,
              "Grass below water");
    }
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

// Compare the native editor with an independent run that steps Jolt every
// tick but packs on a different schedule. Read files outside the heap probe.
std::vector<char> readback(const std::filesystem::path& film, const char* step, std::size_t bytes) {
  if (film.empty()) {
    return {};
  }
  std::ifstream input(film / step / "grass.std430.bin", std::ios::binary);
  std::vector<char> data(bytes);
  require(input.read(data.data(), static_cast<std::streamsize>(bytes)) &&
              input.peek() == std::char_traits<char>::eof(),
          "Missing, short or oversized grass readback");
  return data;
}

void compare(std::span<const char> captured, const placement::GrassField& grass) {
  require(captured.empty() || std::ranges::equal(std::as_bytes(captured),
                                                 std::as_bytes(grass.meadow().instances())),
          "Captured grass differs from tick-by-tick playback");
}

void traverse(const world::Snapshot& scene, const std::filesystem::path& film = {}) {
  sim::BallRun ball;
  checked(ball.start(scene, scene.placements.at(0).position));
  placement::GrassField grass;
  checked(grass.build(scene, {}, true));
  scatter(scene, grass);
  const auto bytes = grass.meadow().instances().size_bytes();
  compare(readback(film, "opening", bytes), grass);
  const auto outward = readback(film, "first", bytes);
  const auto returning = readback(film, "second", bytes);
  const auto before = calls.load();
  require(before > 0, "Allocation hooks not active");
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
    // Also cover a sustained run with a fresh upload on every tick.
    if ((tick >= 110 && tick < 170) || tick == 240 || tick == 500) {
      checked(grass.pack());
    }
    if (tick == 240 || tick == 500) {
      compare(tick == 240 ? outward : returning, grass);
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

void anchors(const world::Snapshot& scene) {
  placement::GrassField grass;
  checked(grass.build(scene, {}, false));
  scatter(scene, grass);
  // Check every root on the unpartitioned generator-2 snapshot. Split
  // read-only rays between workers, independently of the scatter bins.
  const auto rows = grass.meadow().instances();
  std::array<std::future<float>, 8> jobs;
  for (std::size_t i = 0; i < jobs.size(); ++i) {
    const auto first = i * rows.size() / jobs.size();
    const auto last = (i + 1) * rows.size() / jobs.size();
    jobs[i] = std::async(std::launch::async, [&scene, batch = rows.subspan(first, last - first)] {
      float error = 0;
      for (const auto& blade : batch) {
        const auto p = blade.anchor_m;
        const auto hit = scene.surface_below({p.x, p.y, 64}, 128);
        if (!hit || hit->normal != blade.normal) {
          require(false, "Wrong terrain triangle");
          return -1.F;
        }
        error = std::max(error, std::abs(hit->position.z - p.z));
      }
      return error;
    });
  }
  float worst = 0;
  for (auto& job : jobs) {
    const auto error = job.get();
    require(error >= 0, "Missing terrain support");
    worst = std::max(worst, error);
  }
  std::cout << "max_anchor_error_mm=" << 1000 * worst << '\n';
  require(worst == 0, "Floating root");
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

void wind_shelter_lee() {
  // Flat open world with one solid 4K boulder WindObstacle at (0, 0, 0) in the path
  // of the prevailing northeast-bound wind (placement::wind_at blows toward +X/+Y).
  world::World world;
  checked(world.load(R"({"schema":1,"generator":2,"seed":77,"commands":[]})"));
  const auto snap = world.snapshot();
  require(snap != nullptr, "Empty flat world snapshot failed");
  const std::array<placement::WindObstacle, 1> boulder{
      {{world::Vec3{0.0F, 0.0F, 0.0F}, 2.4F, 3.2F}}};

  nature::WindField wind;
  checked(placement::wind_at(wind, 120));
  const auto v0 = wind.sample({0.0, 0.0, 0.3}).value;
  const double v_mag = std::hypot(v0.x, v0.y);
  require(v_mag > 1.0, "Prevailing wind too weak for shelter probe");
  const float ux = static_cast<float>(v0.x / v_mag);
  const float uy = static_cast<float>(v0.y / v_mag);

  placement::WindShelterGrid grid;
  checked(grid.build(*snap, boulder));
  const float s_luv = grid.sample(-4.5F * ux, -4.5F * uy, 0.3F, {v0.x, v0.y});
  const float s_lee = grid.sample(3.4F * ux, 3.4F * uy, 0.3F, {v0.x, v0.y});
  const float s_aloft = grid.sample(3.4F * ux, 3.4F * uy, 4.8F, {v0.x, v0.y});
  std::cout << "shelter luv=" << s_luv << " lee=" << s_lee << " aloft=" << s_aloft << '\n';
  require(s_luv > 0.98F && s_lee < 0.65F && s_aloft > 0.98F,
          "Boulder wind-shadow grid failed Luv/Lee/Aloft check");

  // Compare GrassField blade deflection in Luv vs Lee with shelter ON vs negative control OFF.
  const auto run_field = [&](bool use_shelter) {
    placement::GrassField field;
    checked(field.build(*snap, {}, true, use_shelter, boulder));
    const auto alloc_before = calls.load();
    for (int tick = 1; tick <= 120; ++tick) {
      checked(field.step({}, 0.0F));
    }
    checked(field.pack());
    require(calls.load() == alloc_before, "Wind-sheltered grass step allocated");
    double sum_luv = 0.0, sum_lee = 0.0;
    std::size_t n_luv = 0, n_lee = 0;
    const float lx = -4.5F * ux, ly = -4.5F * uy;
    const float rx = 3.4F * ux, ry = 3.4F * uy;
    for (const auto& blade : field.meadow().instances()) {
      const float bend = std::hypot(blade.bend_x_m, blade.bend_y_m);
      if (std::hypot(blade.anchor_m.x - lx, blade.anchor_m.y - ly) < 1.2F) {
        sum_luv += bend;
        ++n_luv;
      } else if (std::hypot(blade.anchor_m.x - rx, blade.anchor_m.y - ry) < 1.2F) {
        sum_lee += bend;
        ++n_lee;
      }
    }
    require(n_luv > 20 && n_lee > 20, "Insufficient Luv/Lee grass blades");
    return std::pair{sum_luv / static_cast<double>(n_luv), sum_lee / static_cast<double>(n_lee)};
  };

  const auto [luv_on, lee_on] = run_field(true);
  const auto [luv_off, lee_off] = run_field(false);
  std::cout << "grass_bend_m shelter_on luv=" << luv_on << " lee=" << lee_on
            << " ratio=" << (lee_on / luv_on) << " shelter_off luv=" << luv_off
            << " lee=" << lee_off << " ratio=" << (lee_off / luv_off) << '\n';
  require(luv_on > 0.02 && lee_on < 0.55 * luv_on,
          "Lee grass deflection not attenuated behind boulder");
  require(std::abs(lee_off / luv_off - 1.0) < 0.20 && lee_off > lee_on * 1.6,
          "Negative control (--no-wind-shelter) did not restore Lee deflection");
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
  require(argc == 3 || (argc == 4 && std::string_view(argv[2]) == "evidence"),
          "Expected scene and test or evidence directory");
  world::World world;
  checked(world.load_file(argv[1]));
  if (std::string_view(argv[2]) == "roll") {
    traverse(*world.snapshot());
  } else if (std::string_view(argv[2]) == "anchors") {
    anchors(*world.snapshot());
  } else if (std::string_view(argv[2]) == "controls") {
    wind_schedule();
    controls(*world.snapshot());
    wind_shelter_lee();
  } else {
    require(argc == 4, "Unknown grass test");
    traverse(*world.snapshot(), argv[3]);
    anchors(*world.snapshot());
  }
}
