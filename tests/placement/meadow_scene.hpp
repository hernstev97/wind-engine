#pragma once

#include "test.hpp"

#include <span>
#include <vector>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/meadow_packer.hpp>

namespace wind::placement::test {

// Eye at standing height on the north edge. Horizontal view, 60 degree vertical FOV, 16:9.
inline GrassFrustum camera(float forward = -1) {
  constexpr float slope = 0.577350269F;
  const auto plane = [forward](float x, float along, float z, float offset = 0) {
    const float y = forward * along;
    return GrassPlane{{x, y, z}, offset - 32 * y - 1.65F * z};
  };
  return {{plane(0, 1, 0, -0.1F), plane(0, -1, 0, 60), plane(1, slope * 16 / 9, 0),
           plane(-1, slope * 16 / 9, 0), plane(0, slope, 1), plane(0, slope, -1)},
          {0, 32, 1.65F},
          48};
}

struct MeadowScene {
  std::shared_ptr<const world::Snapshot> terrain;
  std::array<PathSpline, 1> paths;
  MeadowInstancePacker packer;
  std::vector<std::uint32_t> ids;

  explicit MeadowScene(GrassScatter rules = {}) {
    world::World world;
    checked(world.load(R"({"schema":1,"commands":[
      {"schema":1,"id":"hill","op":"terrain.stroke","center_mm":[-19000,-11000],
       "radius_mm":8900,"delta_mm":3600,"falloff":"smooth"},
      {"schema":1,"id":"crag","op":"terrain.stroke","center_mm":[-19000,-11000],
       "radius_mm":3200,"delta_mm":7000,"falloff":"smooth"},
      {"schema":1,"id":"lake","op":"lake","center_mm":[13500,-9000],
       "radius_mm":7500,"depth_mm":1900,"level_mm":-450,"falloff":"smooth"},
      {"schema":1,"id":"road","op":"path","width_mm":1800,
       "points_mm":[[-27000,7500],[-9000,6200],[8400,10000],[27000,7500]]}
    ]})"));
    terrain = world.snapshot();
    checked(paths.front().build(*terrain, terrain->paths.at(0)));
    checked(packer.build(*terrain, paths, rules));
    require(packer.instances().size() >= 100000, "insufficient grass coverage");
    ids.resize(packer.instances().size());
  }

  [[nodiscard]] std::span<const std::uint32_t> visible() {
    const auto result = GrassFrustumCuller::cull(packer, camera(), ids);
    checked(result.status);
    require(result.visible_count >= 25000, "insufficient near grass");
    return std::span(ids).first(result.visible_count);
  }
};

struct ActiveMeadow {
  static constexpr nature::MeadowConfig grid{256, 256, {-32, -32}, 0.25};
  nature::WindField wind;
  nature::Meadow field;
  GrassTrackHistory tracks;

  ActiveMeadow() {
    nature::WindProfile profile{{5, 1.5}};
    profile.front = {{}, {0.09, 0}, 0, 16, 0.85};
    const std::array gusts{nature::Gust{{-24, 16, 0.3}, {4, 0, 0}, {2, 1, 0}, 9, -1, 16}};
    checked(wind.reset(profile, gusts));
    checked(field.reset(grid));
    checked(tracks.reset(grid));
  }

  void advance() {
    // Roll at 6 m/s, reversing at x = +/-10 m. Never jump between endpoints.
    const auto x = [](std::uint64_t tick) {
      return 10 - std::abs(static_cast<double>(tick % 400) - 200) / 10;
    };
    const auto t = wind.tick();
    const std::array ball{nature::Track{{x(t), 18.125}, {x(t + 1), 18.125}, 0.28, 85}};
    wind.step();
    checked(field.step(wind, ball));
  }

  [[nodiscard]] nature::MeadowView read_tracks() {
    auto result = tracks.step(field.read());
    checked(result.status);
    return result.value;
  }
};

} // namespace wind::placement::test
