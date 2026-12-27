#include "test.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <wind/replay/camera_sync.hpp>
#include <wind/replay/replay_tape.hpp>

namespace wind::replay::test {

void cameras() {
  CameraRigSync rig;
  std::string text = "untouched";
  expect(rig.manifest(text).code == Error::invalid_camera && text == "untouched", "empty rig");
  sim::BodyState body{};
  checked(rig.advance(body));
  expect(present(rig.frame()).sim_time_ns == 0, "initial time");
  body.position = {4, -8, 2};
  body.tick = 1;
  checked(rig.advance(body));
  const auto frame = present(rig.frame());
  expect(frame.player.target_m == world::Vec3{1, -2, 0.5F} &&
             frame.observer.target_m == frame.player.target_m &&
             frame.observer.eye_m == world::Vec3{8, -2, 1.5F} &&
             frame.player.eye_m == world::Vec3{1, 3, 2.5F},
         "wrong follow response or axes");
  expect(rig.advance(body).code == Error::invalid_timeline, "duplicate tick");
  body.tick = 3;
  expect(rig.advance(body).code == Error::invalid_timeline, "missed tick");
  body.tick = 2;
  body.position.x = std::numeric_limits<float>::quiet_NaN();
  expect(rig.advance(body).code == Error::invalid_camera && present(rig.frame()) == frame,
         "bad pose committed");
  body.position.x = 33;
  expect(rig.advance(body).code == Error::invalid_camera, "outside action volume");

  // Match the capture contract's 16:9 frustum and 0.1..100 m depth range.
  const auto& camera = frame.overview;
  const auto eye = camera.eye_m;
  expect(camera.target_m == world::Vec3{} && eye.x == 0 && eye.y > 0 && eye.z > eye.y &&
             camera.vertical_fov_deg > 0 && camera.vertical_fov_deg <= 140,
         "overview direction");
  const auto length = std::hypot(eye.y, eye.z);
  const auto tangent =
      std::tan(static_cast<float>(camera.vertical_fov_deg) * std::numbers::pi_v<float> / 360);
  for (const int x : {-32, 32}) {
    for (const float y : {-32.0F, 32.0F}) {
      for (const float z : {-32.0F, 32.0F}) {
        const auto depth = (eye.y * (eye.y - y) + eye.z * (eye.z - z)) / length;
        const auto up = (eye.z * y - eye.y * z) / length;
        expect(depth > 0.1F && depth < 100 && std::abs(up) < depth * tangent &&
                   std::abs(static_cast<float>(x)) < depth * tangent * 16 / 9,
               "corner outside overview");
      }
    }
  }

  for (body.tick = 2; body.tick <= 216'000; ++body.tick) {
    body.position.x = static_cast<float>(body.tick % 32);
    checked(rig.advance(body));
    const auto sample = present(rig.frame());
    const auto ns = body.tick / 60 * 1'000'000'000 + body.tick % 60 * 1'000'000'000 / 60;
    expect(sample.sim_tick == body.tick && sample.sim_time_ns == ns && sample.overview == camera &&
               sample.observer.target_m == sample.player.target_m,
           "clock or camera drift");
  }
  CameraRigSync late;
  body.tick = std::numeric_limits<std::uint32_t>::max();
  checked(late.advance(body));
  expect(present(late.frame()).sim_time_ns == 71'582'788'250'000'000ULL, "late clock overflow");
  ++body.tick;
  expect(late.advance(body).code == Error::invalid_timeline, "world tick overflow");
  std::cout << "3 poses, one 60 Hz clock, 216000 steps and UINT32_MAX, all corners in frame\n";
}

void tape_tests() {
  world::World world;
  ReplayTape tape;
  Playback playback;
  expect(tape.begin(world, 7).code == Error::invalid_world && !playback.next(), "unloaded world");
  checked(world.load(R"({"schema":1,"commands":[],"tick":40})"));
  const auto start = world.snapshot();
  checked(tape.begin(world, 7));
  checked(tape.prepare(world, 7, playback));
  expect(!playback.next() && playback.completed_world()->snapshot() == start, "empty tape");
  expect(tape.record(40, 0).code == Error::invalid_timeline, "start tick repeated");
  checked(tape.record(42, 3, play));
  checked(tape.record(42, 5, R"({"schema":1,"op":"stop","id":"halt"})"));
  checked(tape.record(44, 0));
  expect(tape.record(43, 3).code == Error::invalid_timeline, "backwards tick");
  expect(tape.record(1ULL << 32U, 0).code == Error::invalid_timeline, "overflowing tick");
  expect(tape.record(45, 0, R"({"op":"play","op":"stop"})").code == Error::duplicate_key,
         "duplicate command key");
  std::string text;
  checked(tape.serialize(text));
  ReplayTape copy;
  checked(copy.load(text));
  expect(copy.start_seed() == 7 && copy.start_world_hash() == start->world_hash &&
             copy.start_tick() == 40 && std::ranges::equal(copy.events(), tape.events()),
         "lossy command bytes");
  checked(copy.prepare(world, 7, playback));
  expect(!playback.completed_world(), "exposed future world");
  expect(copy.prepare(world, 8, playback).code == Error::wrong_start, "wrong seed");
  world::World wrong(world);
  checked(wrong.apply(play));
  expect(copy.prepare(wrong, 7, playback).code == Error::wrong_start, "same tick, different world");
  checked(wrong.apply(R"({"schema":1,"id":"revert","op":"undo"})"));
  expect(wrong.snapshot()->world_hash == start->world_hash &&
             copy.prepare(wrong, 7, playback).code == Error::wrong_start,
         "same visible world, different command history");
  checked(copy.record(45, 1, play));
  expect(copy.prepare(world, 7, playback).code == Error::invalid_world && world.snapshot() == start,
         "duplicate ID changed source or partial playback");
  auto changed = text;
  changed.at(changed.find("\"start_seed\":7") + 13) = '8';
  expect(tape.load(changed).code == Error::integrity, "altered seed accepted");
  expect(tape.load(text.substr(0, text.size() - 1)).code == Error::malformed, "truncated tape");
  std::string after;
  checked(tape.serialize(after));
  expect(after == text, "failed loads altered the tape");
  checked(world.apply(play));
  checked(copy.begin(world, 11));
  const auto first = playback.next();
  expect(first && first->sim_tick == 41 && first->events.empty() && !first->revision &&
             first->input_bits == 0,
         "gap before first command");
  const auto pair = playback.next();
  expect(pair && pair->sim_tick == 42 && pair->events.size() == 2 &&
             pair->events.front().command_payload == play && pair->input_bits == 5 &&
             pair->revision && !pair->revision->playing && pair->revision->tick == 42,
         "simultaneous events reordered");
  const auto held = playback.next();
  expect(held && held->sim_tick == 43 && held->input_bits == 5 && held->events.empty(),
         "input not held");
  const auto end = playback.next();
  expect(end && end->sim_tick == 44 && end->revision && end->input_bits == 0 && !playback.next() &&
             playback.completed_world()->snapshot().get() == end->revision,
         "final world");
  std::cout << "Tape round-trip, ordered ties, sparse masks, start checks, staged rollback OK\n";
}

} // namespace wind::replay::test

int main(int argc, char** argv) {
  using namespace wind::replay::test;
  expect(argc >= 2, "missing suite");
  const std::string_view mode = argv[1];
  if (mode == "cameras") {
    cameras();
  } else if (mode == "tape") {
    tape_tests();
  } else if (mode == "save" && argc == 3) {
    save_tests(argv[2]);
  } else if ((mode == "record" || mode == "record-loaded") && argc == 3) {
    record(argv[2], mode == "record-loaded");
  } else if (mode == "play" && argc == 4) {
    run(argv[2], argv[3]);
  } else {
    expect(false, "unknown test or missing arguments");
  }
}
