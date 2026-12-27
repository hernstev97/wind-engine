#include "test.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <wind/replay/camera_sync.hpp>
#include <wind/replay/replay_tape.hpp>
#include <wind/replay/save_package.hpp>

#if __has_feature(address_sanitizer)
#include <atomic>
#include <sanitizer/allocator_interface.h>
#endif

namespace wind::replay::test {
namespace {

constexpr std::uint64_t seed = 0xfedcba9876543210ULL;
constexpr std::size_t steps = 300;
constexpr std::uint32_t release = 1;
constexpr std::string_view hillside =
    R"({"schema":1,"commands":[{"schema":1,"op":"terrain.stroke","id":"slope",)"
    R"("center_mm":[-14000,-8000],"radius_mm":12000,"delta_mm":600,"falloff":"smooth"}]})";

#if __has_feature(address_sanitizer)
std::atomic_size_t allocations{};
#endif

template <class T> T result(sim::Result<T> value) {
  checked(value.status);
  return std::move(value.value);
}

// A removable hatch above the actual terrain. Its height comes from a
// recorded place transaction, its release from a single button press.
world::TerrainChunkMesh hatch(world::Vec3 p) {
  world::TerrainChunkMesh mesh;
  mesh.id = 42;
  mesh.positions = {{p.x - 2, p.y - 2, p.z},
                    {p.x + 2, p.y - 2, p.z},
                    {p.x + 2, p.y + 2, p.z},
                    {p.x - 2, p.y + 2, p.z}};
  mesh.normals.assign(4, {0, 0, 1});
  mesh.triangles = {{{0, 1, 2}, 1}, {{2, 3, 0}, 1}};
  return mesh;
}

struct Sample {
  sim::BodyState body;
  CameraRigSync cameras;
  bool contact{}, on_ground{};
  std::int64_t elapsed_ns{};
};

void report(const fs::path& output, std::span<const Sample> frames) {
  std::ofstream trace(output / "trace.jsonl");
  std::vector<std::int64_t> durations;
  for (const auto& frame : frames) {
    std::string manifest;
    checked(frame.cameras.manifest(manifest));
    const auto& p = frame.body.position;
    const auto& v = frame.body.velocity;
    trace << "{\"tick\":" << frame.body.tick << ",\"bits\":[";
    for (const auto value : {p.x, p.y, p.z, v.x, v.y, v.z}) {
      trace << std::bit_cast<std::uint32_t>(value) << ',';
    }
    trace << frame.body.active << ',' << frame.contact << ',' << frame.on_ground
          << "],\"rig\":" << std::string_view(manifest).substr(0, manifest.size() - 1) << "}\n";
    durations.push_back(frame.elapsed_ns);
  }
  trace.close();
  expect(trace.good(), "could not write trace");
  std::string views;
  checked(frames.back().cameras.capture_views(views));
  checked(world::save_atomic(output / "views.json", views));
  std::ranges::sort(durations);
  std::cout << frames.size() << " Jolt ticks, playback + simulation + camera P95 "
            << durations[(durations.size() * 95 + 99) / 100 - 1] << " ns\n";
}

} // namespace

void record(const fs::path& file, bool loaded) {
  world::World world;
  checked(world.load(hillside));
  ReplayTape tape;
  checked(tape.begin(world, seed));
  for (std::size_t tick = 1; tick <= steps; ++tick) {
    std::string_view command;
    switch (tick) {
    case 1:
      command =
          R"({"schema":1,"id":"hatch","op":"place","prefab":"hatch","position_mm":[-9000,-8000,2000]})";
      break;
    case 2:
      command = play;
      break;
    case 60:
      command =
          R"({"schema":1,"id":"flag","op":"place","prefab":"flag","position_mm":[-8000,-7000,0]})";
      break;
    case 90:
      command = R"({"schema":1,"op":"undo","id":"back"})";
      break;
    case 150:
      command = R"({"schema":1,"op":"redo","id":"again"})";
      break;
    default:
      break;
    }
    checked(tape.record(tick, tick == (loaded ? 268U : 24U) ? release : 0U, command));
  }
  checked(tape.save_file(file));
}

void run(const fs::path& tape, const fs::path& output) {
#if __has_feature(address_sanitizer)
  const auto installed = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) {
        allocations.fetch_add(1, std::memory_order_relaxed);
      },
      [](const volatile void*) {});
  expect(installed > 0, "could not install ASan hook");
  const auto initial = allocations.load();
  std::size_t cursor_calls = 0;
  std::size_t cursor_allocations = 0;
#endif
  world::World world;
  checked(world.load(hillside));
  ReplayTape recording;
  checked(recording.load_file(tape));
  Playback playback;
  checked(recording.prepare(world, seed, playback));
  expect(recording.events().size() == steps, "wrong sample count");
  auto physics = result(sim::Simulation::create());
  const auto next_frame = [&] {
#if __has_feature(address_sanitizer)
    const auto before = allocations.load();
#endif
    const auto frame = present(playback.next());
#if __has_feature(address_sanitizer)
    cursor_allocations += allocations.load() - before;
    ++cursor_calls;
#endif
    return frame;
  };
  const auto first = next_frame();
  expect(first.revision && first.revision->placements.size() == 1, "missing hatch");
  const auto center = first.revision->placements.front().position;
  const auto terrain = result(physics->add_terrain(*first.revision->chunks.front()));
  const auto platform = result(physics->add_terrain(hatch(center)));
  const auto offset = static_cast<float>(recording.start_seed() % 97U) / 1000;
  const auto ball = result(physics->add_sphere({center.x + offset, center.y, 5}, 0.5F));

  CameraRigSync cameras;
  std::array<Sample, steps> frames{};
  bool opened = false;
  std::size_t contacts = 0;
#if __has_feature(address_sanitizer)
  const auto setup = allocations.load();
  expect(setup > initial, "ASan missed initialization");
  std::size_t warmup = 0;
  std::size_t loaded_removal = 0;
#endif
  for (std::size_t i = 0; i < steps; ++i) {
    const auto begin = std::chrono::steady_clock::now();
    const auto frame = i == 0 ? first : next_frame();
    expect(frame.sim_tick == i + 1 && frame.events.size() == 1, "missed event");
    if (frame.sim_tick == 60 || frame.sim_tick == 90 || frame.sim_tick == 150) {
      expect(frame.revision && frame.revision->tick == frame.sim_tick &&
                 frame.revision->placements.size() == (frame.sim_tick == 90 ? 1U : 2U),
             "command not published at its tick");
    }
    if ((frame.input_bits & release) != 0) {
      expect(!opened, "duplicate release");
#if __has_feature(address_sanitizer)
      const auto before_remove = allocations.load();
#endif
      checked(physics->remove(platform));
#if __has_feature(address_sanitizer)
      // Only a loaded hatch wakes a sleeping body. Report the external
      // neighbor query separately and include it in the full loop count.
      if (i > 0 && contacts > 0 && !frames[i - 1].body.active) {
        loaded_removal = allocations.load() - before_remove;
      }
#endif
      opened = true;
    }
#if __has_feature(address_sanitizer)
    const auto before_step = allocations.load();
#endif
    checked(physics->step());
#if __has_feature(address_sanitizer)
    // Only the first two Jolt updates warm broad-phase scratch.
    if (i < 2) {
      warmup += allocations.load() - before_step;
    }
#endif
    auto& sample = frames[i];
    sample.body = result(physics->sample(ball));
    sample.contact = !opened && result(physics->in_contact(platform, ball));
    sample.on_ground = result(physics->in_contact(terrain, ball));
    contacts += (sample.contact || sample.on_ground) ? 1U : 0U;
    expect(sample.body.tick == frame.sim_tick, "Jolt and playback clocks diverged");
    checked(cameras.advance(sample.body));
    sample.cameras = cameras;
    sample.elapsed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - begin)
                            .count();
  }
#if __has_feature(address_sanitizer)
  const auto total = allocations.load() - setup;
  std::cout << "ASan positive control " << setup - initial << ", playback calls " << cursor_calls
            << ", playback allocations " << cursor_allocations << ", Jolt warmup " << warmup
            << ", loaded removal " << loaded_removal << ", total after warmup " << total - warmup
            << '\n';
  expect(cursor_calls == steps && cursor_allocations == 0, "incomplete or allocating cursor");
  expect(total == warmup + loaded_removal, "allocation in steady-state playback");
  expect(loaded_removal <= 1, "new allocations in loaded Jolt removal");
#endif
  expect(contacts > 0 && !playback.next() && playback.completed_world() &&
             world.snapshot()->placements.empty(),
         "inactive physics, extra tick or mutated source");
  SavePackage final;
  const std::array bodies{SavedBody{1, 0.5F, frames.back().body}};
  checked(final.capture(*playback.completed_world(), recording.start_seed(), bodies));
  checked(final.save_file(output / "end.json"));
  report(output, frames);
}

} // namespace wind::replay::test
