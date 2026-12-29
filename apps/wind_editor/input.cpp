#include "controls.hpp"
#include "view.hpp"

#include <SDL3/SDL.h>
#include <imgui_impl_sdl3.h>
#include <utility>

// Reuse the key translation from the pinned SDL backend. Its ProcessEvent
// additionally requires a registered SDL window, which has no offscreen ID.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace wind::editor {
namespace {
using capture::Action;
using capture::Event;
using capture::Input;

SDL_Event inject(const Event& sample) {
  SDL_Event event{};
  auto& io = ImGui::GetIO();
  io.AddKeyEvent(ImGuiMod_Ctrl, sample.ctrl);
  io.AddKeyEvent(ImGuiMod_Shift, sample.shift);
  switch (sample.kind) {
  case Event::Kind::idle:
    break;
  case Event::Kind::move:
  case Event::Kind::down:
  case Event::Kind::up:
  case Event::Kind::wheel:
    io.AddMousePosEvent(static_cast<float>(sample.x), static_cast<float>(sample.y));
    if (sample.kind == Event::Kind::wheel) {
      io.AddMouseWheelEvent(0, static_cast<float>(sample.delta));
    } else if (sample.kind != Event::Kind::move) {
      constexpr std::array buttons{ImGuiMouseButton_Left, ImGuiMouseButton_Middle,
                                   ImGuiMouseButton_Right};
      io.AddMouseButtonEvent(buttons.at(static_cast<std::size_t>(sample.button - 1)),
                             sample.kind == Event::Kind::down);
    }
    break;
  case Event::Kind::focus:
    event.type = sample.focused ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    io.AddFocusEvent(sample.focused);
    break;
  case Event::Kind::key:
  case Event::Kind::key_down:
  case Event::Kind::key_up: {
    event.type = sample.kind == Event::Kind::key_up ? SDL_EVENT_KEY_UP : SDL_EVENT_KEY_DOWN;
    event.key.mod = static_cast<SDL_Keymod>((sample.ctrl ? SDL_KMOD_CTRL : 0) |
                                            (sample.shift ? SDL_KMOD_SHIFT : 0));
    event.key.key = sample.key == "space"    ? SDLK_SPACE
                    : sample.key == "escape" ? SDLK_ESCAPE
                    : sample.key == "shift"  ? SDLK_LSHIFT
                    : sample.key == "f9"     ? SDLK_F9
                                             : static_cast<SDL_Keycode>(sample.key.at(0));
    const auto key = ImGui_ImplSDL3_KeyEventToImGuiKey(event.key.key, SDL_SCANCODE_UNKNOWN);
    io.AddKeyEvent(key, event.type == SDL_EVENT_KEY_DOWN);
    if (sample.kind == Event::Kind::key) {
      io.AddKeyEvent(key, false);
    }
    break;
  }
  }
  return event;
}
} // namespace

void Controls::bind_mouse(SDL_Window* window) {
  mouse_ = PlayMouse(window, [](SDL_Window* target, bool enabled) {
    if (target && !SDL_SetWindowRelativeMouseMode(target, enabled)) {
      SDL_Log("Relative mouse mode: %s", SDL_GetError());
      return false;
    }
    auto& io = ImGui::GetIO();
    const auto flags = static_cast<unsigned>(io.ConfigFlags);
    constexpr auto mask = static_cast<unsigned>(ImGuiConfigFlags_NoMouse);
    io.ConfigFlags = static_cast<ImGuiConfigFlags>(enabled ? flags | mask : flags & ~mask);
    io.ClearInputMouse();
    return true;
  });
}

Input Controls::poll(const capture::Event* sample) {
  layout_.gesture = {};
  if (pending_.action == Action::none) {
    return read_events(sample);
  }
  auto pending = std::exchange(pending_, {});
  if (pending.action == Action::camera && named() && !state_.playing) {
    // Flight can enqueue a camera every frame. Still drain SDL and feed
    // all scripted transitions, especially key-up and button-up.
    auto action = read_events(sample);
    if (action.action != Action::none) {
      return action;
    }
  } else if (pending.action == Action::camera && sample && sample->kind == Event::Kind::move &&
             !mouse_.captured()) {
    // Continuous scripted orbit supplies the next point while consuming
    // the preceding frame's camera action.
    inject(*sample);
  }
  return pending;
}

Input Controls::read_events(const capture::Event* sample) {
  const auto look = [&] {
    return mouse_.look(state_, View(state_.camera, ImGui::GetIO().DisplaySize).focus);
  };
  if (sample) {
    if (mouse_.captured()) {
      if (sample->kind == Event::Kind::move) {
        mouse_.move_to(static_cast<float>(sample->x), static_cast<float>(sample->y));
        return look();
      }
      if (sample->kind == Event::Kind::down || sample->kind == Event::Kind::up ||
          sample->kind == Event::Kind::wheel) {
        return {};
      }
    }
    return handle(inject(*sample));
  }
  SDL_Event event{};
  while (SDL_PollEvent(&event)) {
    if (mouse_.captured()) {
      if (event.type == SDL_EVENT_MOUSE_MOTION) {
        mouse_.motion(event.motion.xrel, event.motion.yrel);
        continue;
      }
      if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_WHEEL) {
        continue;
      }
      // Let the SDL backend clear its button mask for the original press.
      if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        ImGui_ImplSDL3_ProcessEvent(&event);
        continue;
      }
    }
    // Restore the position on the edge itself, even after focus loss.
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
      ImGui::GetIO().AddMousePosEvent(event.button.x, event.button.y);
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    // Resolve the press against this frame's ImGui windows before later keys or motion.
    if (state_.playing && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        event.button.button == SDL_BUTTON_LEFT) {
      break;
    }
    auto input = handle(event);
    if (input.action != Action::none) {
      return input;
    }
  }
  return mouse_.captured() ? look() : Input{};
}

Input Controls::handle(const SDL_Event& event) {
  if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
    base_.reset();
    trail_.clear();
    return {mouse_.dispatch(Action::close)};
  }
  if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
    mouse_.focus(event.type == SDL_EVENT_WINDOW_FOCUS_GAINED);
  }
  if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && (base_ || first_)) {
    cancel();
    return std::exchange(pending_, {});
  }
  if (state_.robot && state_.playing && !state_.paused && !state_.closing) {
    using capture::DriveKey;
    const auto drive = [&](DriveKey key) {
      Input out{Action::drive};
      out.key = key;
      out.pressed = event.type == SDL_EVENT_KEY_DOWN;
      return out;
    };
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
      return drive(DriveKey::reset);
    }
    if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) && !event.key.repeat &&
        (event.type == SDL_EVENT_KEY_UP || !(event.key.mod & SDL_KMOD_CTRL))) {
      switch (event.key.key) {
      case SDLK_W:
        return drive(DriveKey::forward);
      case SDLK_A:
        return drive(DriveKey::left);
      case SDLK_S:
        return drive(DriveKey::back);
      case SDLK_D:
        return drive(DriveKey::right);
      case SDLK_LSHIFT:
        return drive(DriveKey::sprint);
      case SDLK_RSHIFT:
        return drive(DriveKey::sprint_right);
      case SDLK_SPACE:
        return event.type == SDL_EVENT_KEY_DOWN ? Input{Action::jump} : Input{};
      default:
        break;
      }
    }
  }
  if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) {
    return {};
  }
  if (event.key.key == SDLK_ESCAPE && mouse_.captured()) {
    layout_.gesture = "mouse_release";
    return {mouse_.escape()};
  }
  const auto mod = event.key.mod;
  if (state_.closing) {
    if (event.key.key == SDLK_ESCAPE) {
      return {Action::cancel_close};
    }
    if ((mod & SDL_KMOD_CTRL) && event.key.key == SDLK_S) {
      return {Action::save_close};
    }
    return {};
  }
  if (base_) {
    if (event.key.key == SDLK_ESCAPE) {
      cancel();
      return std::exchange(pending_, {});
    }
    return {};
  }
  if (event.key.key == SDLK_ESCAPE && first_) {
    first_.reset();
    return {};
  }
  if (mod & SDL_KMOD_CTRL) {
    if (!editable()) {
      return {};
    }
    switch (event.key.key) {
    case SDLK_Z:
      return {(mod & SDL_KMOD_SHIFT) ? Action::redo : Action::undo};
    case SDLK_Y:
      return {Action::redo};
    case SDLK_S:
      return {Action::save};
    default:
      return {};
    }
  }
  switch (event.key.key) {
  case SDLK_ESCAPE:
    return {mouse_.escape()};
  case SDLK_SPACE:
    if (!state_.paused && state_.preset != capture::Scene::rapids) {
      return {mouse_.dispatch(Action::play_stop)};
    }
    break;
  case SDLK_H:
    if (named()) {
      hidden_ = !hidden_;
      layout_.gesture = hidden_ ? "ui_hide" : "ui_show";
    }
    break;
  case SDLK_P:
    return {mouse_.dispatch(Action::toggle_gpu)};
  case SDLK_G:
    if (!state_.paused) {
      return {Action::toggle_gtao};
    }
    break;
  case SDLK_C:
    if (!state_.paused) {
      return {Action::next_view};
    }
    break;
  case SDLK_W:
    if (!named()) {
      tab(Panel::path);
    }
    break;
  case SDLK_E:
    if (!named()) {
      tab(Panel::place);
    }
    break;
  case SDLK_B:
    if (editable()) {
      hidden_ = false;
      tab(Panel::brush);
    }
    break;
  case SDLK_F9:
    return {Action::repro};
  default:
    break;
  }
  return {};
}
} // namespace wind::editor
