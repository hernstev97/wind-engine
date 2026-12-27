#include "controls.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <imgui_impl_sdl3.h>
#include <string>
#include <utility>

namespace wind::editor {
namespace {
using capture::Action;
using capture::Input;
constexpr ImVec4 mint{0.47F, 0.94F, 0.8F, 1};
constexpr ImVec4 muted{0.68F, 0.77F, 0.8F, 1};
constexpr ImVec4 amber{1, 0.67F, 0.34F, 1};
constexpr ImVec4 ink{0.035F, 0.14F, 0.14F, 1};
constexpr auto flags =
    static_cast<ImGuiWindowFlags>(static_cast<unsigned>(ImGuiWindowFlags_NoDecoration) |
                                  static_cast<unsigned>(ImGuiWindowFlags_NoMove) |
                                  static_cast<unsigned>(ImGuiWindowFlags_NoSavedSettings) |
                                  static_cast<unsigned>(ImGuiWindowFlags_NoNav));

void logo(float scale) {
  const auto pos = ImGui::GetCursorScreenPos();
  auto* painter = ImGui::GetWindowDrawList();
  const auto color = ImGui::GetColorU32(mint);
  const auto p = [&](float x, float y) { return ImVec2{pos.x + x * scale, pos.y + y * scale}; };
  painter->AddLine(p(2, 11), p(12, 11), color, 2 * scale);
  painter->AddBezierCubic(p(12, 11), p(19, 11), p(17, 2), p(12, 6), color, 2 * scale);
  painter->AddLine(p(0, 15), p(19, 15), color, 2 * scale);
  painter->AddBezierCubic(p(19, 15), p(27, 15), p(25, 6), p(20, 10), color, 2 * scale);
  painter->AddLine(p(4, 19), p(14, 19), color, 2 * scale);
  painter->AddBezierCubic(p(14, 19), p(20, 19), p(20, 26), p(15, 24), color, 2 * scale);
  ImGui::Dummy({25 * scale, 30 * scale});
}

void right_label(const char* label, ImVec4 color) {
  ImGui::SameLine();
  const float edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(edge - ImGui::CalcTextSize(label).x);
  ImGui::TextColored(color, "%s", label);
}

void camera_hint(const char* gesture, const char* action) {
  ImGui::TextColored(muted, "%s", gesture);
  right_label(action, muted);
}

void meter(const char* name, int& value, int minimum, int maximum) {
  ImGui::TextUnformatted(name);
  char label[32]{};
  std::snprintf(label, sizeof(label), "%.2f m", value * 0.001);
  right_label(label, mint);
  ImGui::PushID(name);
  ImGui::SetNextItemWidth(-1);
  ImGui::SliderInt("##slider", &value, minimum, maximum, "",
                   ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
  ImGui::PopID();
}
} // namespace

void Controls::theme(std::uint32_t rows) {
  scale_ = static_cast<float>(rows) / 540.0F;
  ImGui::StyleColorsDark();
  auto& style = ImGui::GetStyle();
  ImGui::GetIO().Fonts->AddFontDefaultVector();
  style.FontSizeBase = 15;
  style.FontScaleMain = scale_;
  style.WindowRounding = 10;
  style.WindowBorderSize = 1;
  style.WindowPadding = {10, 9};
  style.FramePadding = {6, 5};
  style.FrameRounding = 6;
  style.ItemSpacing = {5, 6};
  style.GrabRounding = 5;
  style.GrabMinSize = 10;
  style.Colors[ImGuiCol_WindowBg] = {0.041F, 0.081F, 0.102F, 0.965F};
  style.Colors[ImGuiCol_Border] = {0.35F, 0.5F, 0.56F, 0.54F};
  style.Colors[ImGuiCol_Text] = {0.93F, 0.96F, 0.98F, 1};
  style.Colors[ImGuiCol_Button] = {0.105F, 0.185F, 0.212F, 1};
  style.Colors[ImGuiCol_ButtonHovered] = {0.17F, 0.34F, 0.37F, 1};
  style.Colors[ImGuiCol_ButtonActive] = {0.23F, 0.42F, 0.43F, 1};
  style.Colors[ImGuiCol_FrameBg] = {0.098F, 0.158F, 0.18F, 1};
  style.Colors[ImGuiCol_FrameBgHovered] = {0.13F, 0.22F, 0.25F, 1};
  style.Colors[ImGuiCol_FrameBgActive] = {0.16F, 0.28F, 0.3F, 1};
  style.Colors[ImGuiCol_SliderGrab] = mint;
  style.Colors[ImGuiCol_SliderGrabActive] = {0.82F, 1, 0.96F, 1};
  style.Colors[ImGuiCol_CheckMark] = mint;
  style.ScaleAllSizes(scale_);
}

void Controls::set_state(const capture::State& state) noexcept {
  state_ = state;
  if (!initialized_) {
    initialized_ = true;
    compact_ = state.compact;
    panel_ = compact_ ? Panel::hidden : Panel::brush;
  }
}

void Controls::send(Action action) {
  pending_ = Input{action};
}

void Controls::cancel() {
  base_.reset();
  trail_.clear();
  send(Action::cancel);
}

Input Controls::poll() {
  if (pending_.action != Action::none) {
    return std::exchange(pending_, {});
  }
  SDL_Event event{};
  while (SDL_PollEvent(&event)) {
    // ImGui clears the pointer on focus loss. SDL may coalesce motion
    // back to the same pixel, but the next press has client coordinates.
    // Supply that position before the SDL backend queues the button.
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      ImGui::GetIO().AddMousePosEvent(event.button.x, event.button.y);
    }
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
      base_.reset();
      trail_.clear();
      return {Action::close};
    }
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && base_) {
      cancel();
      return std::exchange(pending_, {});
    }
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) {
      continue;
    }
    const auto mod = event.key.mod;
    if (state_.closing) {
      if (event.key.key == SDLK_ESCAPE) {
        return {Action::cancel_close};
      }
      if ((mod & SDL_KMOD_CTRL) && event.key.key == SDLK_S) {
        return {Action::save_close};
      }
      continue;
    }
    if (base_) {
      if (event.key.key == SDLK_ESCAPE) {
        cancel();
        return std::exchange(pending_, {});
      }
      continue;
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
        continue;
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
    case SDLK_B:
      tab(Panel::brush);
      break;
    case SDLK_F9:
      return {Action::repro};
    default:
      break;
    }
  }
  return {};
}

bool Controls::button(const char* label, float width, bool active) const {
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, mint);
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.65F, 0.99F, 0.88F, 1});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.37F, 0.82F, 0.69F, 1});
  }
  const bool pressed = ImGui::Button(label, {width * scale_, 29 * scale_});
  if (active) {
    ImGui::PopStyleColor(4);
  }
  return pressed;
}

void Controls::tab(Panel panel) {
  panel_ = panel_ == panel ? Panel::hidden : panel;
  compact_ = false;
}

void Controls::toolbar() {
  ImGui::SetNextWindowPos({14 * scale_, 14 * scale_});
  ImGui::SetNextWindowSize(
      {(compact_ ? 578.F : 932.F) * scale_, (compact_ ? 44.F : 47.F) * scale_});
  ImGui::Begin("Werkzeuge", nullptr, flags);
  if (!compact_) {
    logo(scale_);
    ImGui::SameLine();
  }
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(mint, "WIND");
  ImGui::SameLine(0, 12 * scale_);
  ImGui::BeginDisabled(state_.paused);
  if (button(state_.playing ? "Stopp" : "Play", 66, !state_.playing)) {
    send(Action::play_stop);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(state_.preview);
  if (button("Zurück", 69)) {
    send(Action::undo);
  }
  ImGui::SameLine();
  if (button("Wiederholen", 102)) {
    send(Action::redo);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (button("Pinsel", 63, panel_ == Panel::brush)) {
    tab(Panel::brush);
  }
  ImGui::SameLine();
  if (compact_) {
    if (button(state_.paused ? "GPU fortsetzen" : "GPU pausieren", 151, state_.paused)) {
      send(Action::toggle_gpu);
    }
    ImGui::End();
    return;
  }
  const auto camera = "Kamera " + std::to_string(state_.view + 1);
  if (button(camera.c_str(), 85, panel_ == Panel::camera)) {
    tab(Panel::camera);
  }
  ImGui::SameLine();
  if (button("Licht", 59, panel_ == Panel::lighting)) {
    tab(Panel::lighting);
  }
  {
    ImGui::SameLine(0, 15 * scale_);
    ImGui::BeginDisabled(state_.preview);
    if (button(state_.dirty ? "Speichern *" : "Speichern", 102)) {
      send(Action::save);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetCursorPosX(771 * scale_);
    if (button(state_.paused ? "GPU fortsetzen" : "GPU pausieren", 151, state_.paused)) {
      send(Action::toggle_gpu);
    }
  }
  ImGui::End();
}

void Controls::tools() {
  if (panel_ == Panel::hidden || (state_.playing && panel_ == Panel::brush)) {
    return;
  }
  ImGui::SetNextWindowPos({14 * scale_, 71 * scale_});
  const auto width = panel_ == Panel::camera ? 216.F : 198.F;
  const auto rows = panel_ == Panel::camera     ? 176
                    : panel_ == Panel::lighting ? 120
                    : lake_                     ? (level_ ? 198 : 315)
                                                : 255;
  ImGui::SetNextWindowSize({width * scale_, static_cast<float>(rows) * scale_});
  ImGui::Begin("Optionen", nullptr, flags);
  if (panel_ == Panel::camera) {
    ImGui::BeginDisabled(state_.paused);
    ImGui::TextColored(muted, "KAMERAS");
    const auto content = ImGui::GetContentRegionAvail().x;
    const auto slot = (content - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
    for (std::size_t i = 0; i < 3; ++i) {
      if (i) {
        ImGui::SameLine();
      }
      if (button(std::to_string(i + 1).c_str(), slot / scale_, i == state_.view)) {
        send(Action::set_view);
        pending_.view = i;
      }
    }
    ImGui::BeginDisabled(state_.preview);
    if (button("Ansicht speichern", content / scale_)) {
      send(Action::save_view);
      pending_.view = state_.view;
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    camera_hint("Rechts ziehen", "Drehen");
    camera_hint("Mitte ziehen", "Schwenken");
    camera_hint("Mausrad", "Zoomen");
    ImGui::EndDisabled();
  } else if (panel_ == Panel::lighting) {
    ImGui::BeginDisabled(state_.paused);
    ImGui::TextColored(muted, "BELEUCHTUNG");
    bool shadows = state_.shadows;
    bool ao = state_.gtao;
    if (ImGui::Checkbox("Schatten", &shadows)) {
      send(Action::toggle_shadows);
    }
    if (ImGui::Checkbox("GTAO", &ao)) {
      send(Action::toggle_gtao);
    }
    ImGui::EndDisabled();
  } else {
    if (button("Gelände", 86, !lake_)) {
      lake_ = false;
    }
    ImGui::SameLine();
    if (button("See", 86, lake_)) {
      lake_ = true;
    }
    ImGui::Spacing();
    bool& second = lake_ ? level_ : lower_;
    if (button(lake_ ? "Mulde" : "Heben", 86, !second)) {
      second = false;
    }
    ImGui::SameLine();
    if (button(lake_ ? "Pegel" : "Senken", 86, second)) {
      second = true;
    }
    ImGui::Spacing();
    if (!lake_ || !level_) {
      meter("Radius", radius_, 1000, 12000);
      meter(lake_ ? "Tiefe" : "Stärke", lake_ ? depth_ : strength_, 50, lake_ ? 10000 : 4000);
    }
    if (lake_) {
      meter("Wasserstand", water_, -16000, 0);
    }
    ImGui::Separator();
    ImGui::TextColored(muted, "%s",
                       lake_ ? level_ ? "In einen See klicken" : "Mulde platzieren"
                             : "Ziehen zum Formen");
    if (!lake_ || !level_) {
      ImGui::TextColored(muted, "Strg + Rad     Radius");
    }
  }
  ImGui::End();
}

void Controls::status() {
  const auto& hash = state_.scene->world_hash;
  const bool failed = !state_.error.empty();
  const float y = ImGui::GetIO().DisplaySize.y - 14 * scale_;
  const bool full = !compact_ || state_.paused;
  const float width = full ? 414 : 305;
  ImGui::SetNextWindowPos({14 * scale_, y}, ImGuiCond_Always, {0, 1});
  ImGui::SetNextWindowSize({width * scale_, (failed ? 50.F : 34.F) * scale_});
  ImGui::Begin("Revision", nullptr, flags);
  if (full) {
    ImGui::TextColored(state_.paused ? amber : mint, "%s",
                       state_.paused    ? "GPU frei"
                       : state_.playing ? "Simulation"
                                        : "Entwurf");
    ImGui::SameLine(0, 13 * scale_);
    ImGui::Text("Rev. %u   %.12s", state_.scene->revision, hash.c_str() + 8);
    if (state_.connected) {
      ImGui::SameLine(0, 13 * scale_);
      ImGui::TextColored(mint, "IPC");
    }
    if (state_.playing) {
      ImGui::SameLine();
      ImGui::Text("  %llu", static_cast<unsigned long long>(state_.ball_tick));
    }
  } else {
    ImGui::Text("Szene  %s", hash.c_str());
  }
  if (failed) {
    ImGui::SetCursorPosY(26 * scale_);
    ImGui::TextColored(amber, "Abgelehnt  %.*s", static_cast<int>(state_.error.size()),
                       state_.error.data());
  }
  ImGui::End();
  if (full) {
    ImGui::SetNextWindowPos({946 * scale_, y}, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowSize({353 * scale_, 34 * scale_});
    ImGui::Begin("Hinweis", nullptr, flags);
    if (state_.paused) {
      ImGui::TextColored(amber, "Standbild   |   Undo und Redo aktiv");
    } else if (!state_.notice.empty()) {
      ImGui::TextColored(mint, "%.*s", static_cast<int>(state_.notice.size()),
                         state_.notice.data());
    } else if (state_.playing) {
      ImGui::TextColored(muted, "Leertaste zum Stoppen   |   Rechts drehen");
    } else {
      ImGui::TextColored(muted, "Rechts ziehen zum Drehen   |   Rad zoomt");
    }
    ImGui::End();
  }
}

void Controls::draw() {
  if (state_.closing) {
    footprint_ = {};
    ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, ImGui::GetIO().DisplaySize,
                                                  IM_COL32(0, 10, 14, 116));
    ImGui::SetNextWindowPos({480 * scale_, 270 * scale_}, ImGuiCond_Always, {.5F, .5F});
    ImGui::SetNextWindowSize({410 * scale_, 120 * scale_});
    ImGui::Begin("Schließen", nullptr, flags);
    ImGui::TextColored(mint, "Änderungen vor dem Schließen speichern?");
    if (state_.error.empty()) {
      ImGui::TextColored(muted, "Der Entwurf enthält ungespeicherte Änderungen.");
    } else {
      ImGui::TextColored(amber, "%.*s", static_cast<int>(state_.error.size()), state_.error.data());
    }
    ImGui::SetCursorPosY(74 * scale_);
    if (button("Speichern", 126, true)) {
      send(Action::save_close);
    }
    ImGui::SameLine();
    if (button("Verwerfen", 126)) {
      send(Action::discard_close);
    }
    ImGui::SameLine();
    if (button("Abbrechen", 126)) {
      send(Action::cancel_close);
    }
    ImGui::End();
    return;
  }
  toolbar();
  tools();
  status();
  viewport();
}
} // namespace wind::editor
