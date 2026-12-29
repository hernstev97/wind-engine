#include "controls.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using wind::capture::Action;
using wind::capture::State;
using wind::editor::Flight;
using wind::editor::PlayMouse;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void transitions(State state) {
  PlayMouse mouse;
  const auto press = [&] { mouse.click(state, false, 480, 270, 960, 540); };
  press();
  expect(!mouse.captured(), "Edit click captured");
  state.playing = true;
  mouse.click(state, true, 80, 35, 960, 540);
  expect(!mouse.captured(), "Toolbar click captured");
  mouse.click(state, false, 960, 270, 960, 540);
  expect(!mouse.captured(), "Outside click captured");
  state.paused = true;
  press();
  expect(!mouse.captured(), "Paused click captured");
  state.paused = false;
  state.closing = true;
  press();
  expect(!mouse.captured(), "Close dialog click captured");
  state.closing = false;
  press();
  expect(mouse.captured(), "Play click missed");
  expect(mouse.escape() == Action::none && !mouse.captured(), "Escape closed during capture");
  expect(mouse.escape() == Action::close, "Second Escape did not close");

  press();
  mouse.focus(false);
  expect(!mouse.captured(), "Lost focus kept capture");
  press();
  expect(!mouse.captured(), "Unfocused click captured");
  mouse.focus(true);
  expect(!mouse.captured(), "Focus gain recaptured without click");
  for (auto action : {Action::toggle_gpu, Action::play_stop, Action::close, Action::switch_scene}) {
    press();
    expect(mouse.captured(), "Recapture failed");
    expect(mouse.dispatch(action) == action && !mouse.captured(), "Action failed to release");
  }
  PlayMouse rejected(nullptr, [](SDL_Window*, bool) { return false; });
  rejected.click(state, false, 480, 270, 960, 540);
  expect(!rejected.captured(), "Failed mode switch advertised capture");
}

void flight() {
  const wind::render::Camera start{{0, 0, 1}, {0, 4, 1}, 55};
  const auto dive = Flight{.up = -1}.move(start, 300, 4.12F);
  expect(std::abs(dive.eye.z + 3.12F) < 1e-5F && dive.target.z == dive.eye.z,
         "Free camera did not reach the lower pool");
  const auto look = Flight{.dx = 90, .dy = -300}.move(dive, 300, .05F);
  expect(look.eye == dive.eye && look.target.x > 0 && look.target.z > 0,
         "Looking up and right moved the eye or inverted the cursor");
  const auto swim = Flight{.forward = 1}.move(look, 300, 4);
  expect(std::abs(swim.eye.z - look.target.z) < 1e-5F && swim.eye.z > 0,
         "Forward input did not follow the tilted camera out of the pool");
  const auto diagonal = Flight{.forward = 1, .right = 1}.move(start, 300, 1);
  expect(diagonal.eye.x > 0 && diagonal.eye.y > 0 &&
             std::abs(std::hypot(diagonal.eye.x, diagonal.eye.y) - 1) < 1e-5F,
         "Diagonal flight was reversed or unnormalized");
  const auto edge = Flight{.wheel = 360}.move(start, 300, 1);
  expect(edge.eye.y == 99 && edge.target.y == 100, "Out-of-range camera preset");
}

void rotation(State state) {
  state.playing = true;
  state.camera = {{5, 0, 20}, {0, 0, 20}, 45};
  PlayMouse mouse;
  const auto look = [&] { return mouse.look(state, 300); };
  mouse.motion(120, -150);
  mouse.click(state, false, 740, 410, 960, 540);
  mouse.move_to(740, 410);
  expect(look().action == Action::none, "Jump on capture");
  mouse.move_to(760, 420);
  const auto scripted = look();
  expect(scripted.action == Action::camera, "Headless move ignored");
  const auto eye = scripted.camera.eye;
  expect(std::abs(std::atan2(eye.y, eye.x) + .2F) < 1e-5F &&
             std::abs(std::atan2(eye.z - 20, std::hypot(eye.x, eye.y)) - .1F) < 1e-5F,
         "Wrong yaw or pitch");
  mouse.motion(8, 7);
  mouse.motion(12, 3);
  expect(look().camera.eye == eye && look().action == Action::none,
         "Relative deltas lost or reused");
  mouse.motion(std::numeric_limits<float>::quiet_NaN(), 1);
  mouse.motion(1, std::numeric_limits<float>::infinity());
  expect(look().action == Action::none, "Nonfinite delta accepted");
  for (float sign : {-1.F, 1.F}) {
    mouse.motion(0, sign * 10000);
    const auto p = look().camera.eye;
    const auto pitch = std::atan2(p.z - 20, std::hypot(p.x, p.y));
    expect(std::abs(pitch - sign * 1.47F) < 1e-5F, "Pitch limit");
  }
  state.camera = {{5, 0, 1}, {0, 0, 1}, 45};
  mouse.motion(0, -10000);
  const auto p = look().camera.eye;
  const auto ground = state.scene->surface_below({p.x, p.y, 100}, 200);
  expect(ground && std::abs(p.z - ground->position.z - .201F) < 1e-5F, "Terrain clearance");
  mouse.motion(23, 45);
  mouse.release();
  mouse.motion(10, 10);
  mouse.click(state, false, 120, 110, 960, 540);
  mouse.move_to(120, 110);
  expect(look().action == Action::none, "Stale delta on recapture");
}
} // namespace

int main() {
  wind::world::World world;
  expect(static_cast<bool>(world.load(R"({"schema":1,"commands":[]})")), "Scene load failed");
  State state{};
  state.scene = world.snapshot();
  transitions(state);
  rotation(state);
  flight();
}
