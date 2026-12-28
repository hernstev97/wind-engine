#include "controls.hpp"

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

Input Controls::poll(const capture::Event* sample) {
  layout_.gesture = {};
  if (pending_.action != Action::none) {
    return std::exchange(pending_, {});
  }
  if (sample) {
    return handle(inject(*sample));
  }
  SDL_Event event{};
  while (SDL_PollEvent(&event)) {
    // Restore the position on the edge itself, even after focus loss.
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
      ImGui::GetIO().AddMousePosEvent(event.button.x, event.button.y);
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    auto input = handle(event);
    if (input.action != Action::none) {
      return input;
    }
  }
  return {};
}

Input Controls::handle(const SDL_Event& event) {
  if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
    base_.reset();
    trail_.clear();
    return {Action::close};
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
    return {Action::close};
  case SDLK_SPACE:
    if (!state_.paused) {
      return {Action::play_stop};
    }
    break;
  case SDLK_P:
    return {Action::toggle_gpu};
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
    tab(Panel::path);
    break;
  case SDLK_E:
    tab(Panel::place);
    break;
  case SDLK_B:
    tab(Panel::brush);
    break;
  case SDLK_F9:
    return {Action::repro};
  default:
    break;
  }
  return {};
}
} // namespace wind::editor
