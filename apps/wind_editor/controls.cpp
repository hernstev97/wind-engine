#include "controls.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace wind::editor {
namespace {
using capture::Action;
using capture::Input;
using capture::Scene;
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

} // namespace

void Controls::right_label(const char* label, ImVec4 color) {
  ImGui::SameLine();
  const float edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
  ImGui::SetCursorPosX(edge - ImGui::CalcTextSize(label).x);
  draw_text(color, "%s", label);
}

void Controls::camera_hint(const char* gesture, const char* action) {
  draw_text(muted, "%s", gesture);
  right_label(action, muted);
}

void Controls::meter(const char* name, int& value, int minimum, int maximum) {
  draw_text(ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", name);
  char label[32]{};
  std::snprintf(label, sizeof(label), "%.2f m", value * 0.001);
  right_label(label, mint);
  ImGui::PushID(name);
  ImGui::SetNextItemWidth(-1);
  const bool edited = ImGui::SliderInt("##slider", &value, minimum, maximum, "",
                                       ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
  item("slider", name, edited);
  ImGui::PopID();
}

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
  const bool switched = state_.preset != state.preset;
  if (state.preset != Scene::custom &&
      (switched || state_.playing != state.playing || state_.paused != state.paused)) {
    ImGui::GetIO().ClearInputKeys();
  }
  if (switched) {
    base_.reset();
    picked_.reset();
    knots_scene_.reset();
    route_.clear();
    trail_.clear();
    dragging_.reset();
    placed_ = false;
  }
  if (state_.scene != state.scene) {
    first_.reset();
    cursor_dirty_ = true;
  }
  const bool changed = state_.scene != state.scene;
  state_ = state;
  if (switched && named()) {
    ImGui::GetStyle().FontSizeBase = 14;
  }
  if (tracing_ && named()) {
    ImGui::GetIO().DeltaTime = 1.F / 60.F;
  }
  if (!state.playing || state.paused || state.closing) {
    mouse_.release();
  }
  if (placed_ &&
      (state_.playing || state_.scene->revision != placed_at_ || !state_.error.empty())) {
    placed_ = false;
  }
  if (changed) {
    if (const auto* path = selected_path()) {
      width_mm_ = static_cast<int>(std::lround(path->width * 1000));
    }
  }
  if (!initialized_ || switched) {
    initialized_ = true;
    compact_ = !named() && state.compact;
    panel_ = !editable() || compact_ || has_bridge() ? Panel::hidden : Panel::brush;
  }
}

void Controls::send(Action action) {
  pending_ = Input{mouse_.dispatch(action)};
}

void Controls::cancel() {
  base_.reset();
  trail_.clear();
  dragging_.reset();
  first_.reset();
  send(Action::cancel);
}

bool Controls::button(const char* label, float width, bool active) {
  if (active) {
    ImGui::PushStyleColor(ImGuiCol_Button, mint);
    ImGui::PushStyleColor(ImGuiCol_Text, ink);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.65F, 0.99F, 0.88F, 1});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.37F, 0.82F, 0.69F, 1});
  }
  const auto text = ImGui::CalcTextSize(label);
  if (!tracing_ && (text.x > width * scale_ || text.y > 29 * scale_)) {
    ++clipped_;
  }
  const bool pressed = ImGui::Button(label, {width * scale_, 29 * scale_});
  item("button", label, pressed);
  if (active) {
    ImGui::PopStyleColor(4);
  }
  return pressed;
}

void Controls::tab(Panel panel) {
  panel_ = panel_ == panel ? Panel::hidden : panel;
  layout_.gesture = panel_ == Panel::hidden   ? "panel_close"
                    : panel_ == Panel::path   ? "panel_path"
                    : panel_ == Panel::place  ? "panel_place"
                    : panel_ == Panel::brush  ? "panel_brush"
                    : panel_ == Panel::camera ? "panel_camera"
                                              : "panel_lighting";
  compact_ = false;
  picked_.reset();
  cursor_dirty_ = true;
  first_.reset();
  placed_ = false;
}

void Controls::toolbar() {
  if (named()) {
    scene_bar();
    return;
  }
  ImGui::SetNextWindowPos({14 * scale_, 14 * scale_});
  ImGui::SetNextWindowSize(
      {(compact_ ? 578.F : 932.F) * scale_, (compact_ ? 44.F : 50.F) * scale_});
  if (compact_) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10 * scale_, 7 * scale_});
  }
  begin("Werkzeuge", flags);
  if (compact_) {
    ImGui::PopStyleVar();
  }
  if (!compact_) {
    logo(scale_);
    ImGui::SameLine();
  }
  ImGui::AlignTextToFramePadding();
  draw_text(mint, "WIND");
  ImGui::SameLine(0, 12 * scale_);
  ImGui::BeginDisabled(state_.paused);
  if (button(state_.playing ? "Stopp" : "Play", 66, !state_.playing)) {
    send(Action::play_stop);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  history_buttons();
  ImGui::SameLine();
  if (button("Pinsel", 63, panel_ == Panel::brush)) {
    tab(Panel::brush);
  }
  ImGui::SameLine();
  if (compact_) {
    if (button(state_.paused ? "GPU fortsetzen" : "GPU pausieren", 151, state_.paused)) {
      send(Action::toggle_gpu);
    }
    check_panel();
    ImGui::End();
    return;
  }
  const auto camera = "Kamera " + std::to_string(state_.view + 1);
  if (button(camera.c_str(), 78, panel_ == Panel::camera)) {
    tab(Panel::camera);
  }
  ImGui::SameLine();
  if (button("Licht", 54, panel_ == Panel::lighting)) {
    tab(Panel::lighting);
  }
  ImGui::SameLine();
  construction_buttons();
  ImGui::SameLine();
  ImGui::SetCursorPosX(786 * scale_);
  if (button(state_.paused ? "GPU fortsetzen" : "GPU pausieren", 136, state_.paused)) {
    send(Action::toggle_gpu);
  }
  check_panel();
  ImGui::End();
}

void Controls::history_buttons() {
  ImGui::BeginDisabled(state_.preview);
  if (button("Zurück", 69)) {
    send(Action::undo);
  }
  ImGui::SameLine();
  if (button("Wiederholen", 102)) {
    send(Action::redo);
  }
  ImGui::EndDisabled();
}

void Controls::construction_buttons() {
  ImGui::BeginDisabled(state_.preview);
  if (button("Weg", 42, panel_ == Panel::path)) {
    tab(Panel::path);
  }
  ImGui::SameLine();
  if (button("Platzieren", 96, panel_ == Panel::place)) {
    tab(Panel::place);
  }
  ImGui::SameLine();
  if (button(state_.dirty ? "Sichern *" : "Sichern", 84)) {
    send(Action::save);
  }
  ImGui::EndDisabled();
}

void Controls::scene_bar() {
  ImGui::SetNextWindowPos({14 * scale_, 14 * scale_});
  ImGui::SetNextWindowSize({932 * scale_, 50 * scale_});
  begin("Szenen", flags);
  logo(scale_);
  ImGui::BeginDisabled(state_.paused);
  ImGui::BeginDisabled(state_.dirty || base_ != nullptr);
  const auto scene = [&](Scene preset, const char* label, float width) {
    ImGui::SameLine();
    if (button(label, width, preset == state_.preset) && preset != state_.preset) {
      send(Action::switch_scene);
      pending_.preset = preset;
    }
    if (state_.dirty && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Vor dem Wechsel die Wiese sichern (Strg+S).");
    }
  };
  scene(Scene::showcase, "Showcase", 78);
  scene(Scene::rapids, "Stromschnellen", 124);
  scene(Scene::valley, "4K-Felsental", 108);
  scene(Scene::underwater, "Unterwasser", 101);
  scene(Scene::editor, "Editor-Wiese", 108);
  ImGui::EndDisabled();
  ImGui::SameLine(0, 12 * scale_);
  ImGui::BeginDisabled(state_.preset == Scene::rapids);
  if (button(state_.playing ? "Stopp" : "Play", 50, state_.playing)) {
    send(Action::play_stop);
  }
  if (state_.preset == Scene::rapids && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Hier gibt es kein begehbares Ufer. Mit WASD frei fliegen.");
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  constexpr std::array cameras{"Kamera 1", "Kamera 2", "Kamera 3"};
  if (button(cameras.at(state_.view), 78, panel_ == Panel::camera)) {
    tab(Panel::camera);
  }
  ImGui::SameLine();
  if (button("Licht", 54, panel_ == Panel::lighting)) {
    tab(Panel::lighting);
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (button(state_.paused ? "GPU fortsetzen" : "GPU pausieren",
             ImGui::GetContentRegionAvail().x / scale_, state_.paused)) {
    send(Action::toggle_gpu);
  }
  check_panel();
  ImGui::End();
  if (editable() && !state_.playing) {
    ImGui::SetNextWindowPos({14 * scale_, 71 * scale_});
    ImGui::SetNextWindowSize({514 * scale_, 48 * scale_});
    begin("Werkzeuge", flags);
    history_buttons();
    ImGui::SameLine(0, 12 * scale_);
    if (button("Pinsel", 63, panel_ == Panel::brush)) {
      tab(Panel::brush);
    }
    ImGui::SameLine();
    construction_buttons();
    check_panel();
    ImGui::End();
  }
}

void Controls::icon(placement::Prop prop, const char* text) {
  const bool on = prop == prop_;
  const auto pos = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  ImGui::PushID(text);
  if (on) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.12F, .32F, .32F, 1});
  }
  const bool pressed = ImGui::Button("##tile", {width, 41 * scale_});
  if (pressed) {
    prop_ = prop;
    cursor_dirty_ = true;
    placed_ = false;
  }
  if (on) {
    ImGui::PopStyleColor();
  }
  ImGui::PopID();
  auto& pen = *ImGui::GetWindowDrawList();
  const auto p = [&](float x, float y) { return ImVec2{pos.x + x * scale_, pos.y + y * scale_}; };
  if (on) {
    pen.AddRect(pos, {pos.x + width, pos.y + 41 * scale_}, ImGui::GetColorU32(mint), 6 * scale_, 0,
                1.4F * scale_);
  }
  if (prop == placement::Prop::rock) {
    pen.AddQuadFilled(p(8, 24), p(14, 12), p(25, 10), p(34, 24), IM_COL32(211, 201, 181, 255));
    pen.AddTriangleFilled(p(8, 24), p(20, 18), p(18, 31), IM_COL32(158, 149, 139, 255));
    pen.AddQuadFilled(p(20, 18), p(30, 16), p(35, 25), p(18, 31), IM_COL32(112, 114, 115, 255));
    pen.AddTriangleFilled(p(14, 12), p(25, 10), p(20, 18), IM_COL32(240, 230, 209, 255));
  } else if (prop == placement::Prop::ball) {
    pen.AddCircleFilled(p(22, 21), 13 * scale_, IM_COL32(208, 78, 40, 255));
    pen.AddCircleFilled(p(20, 18), 10 * scale_, IM_COL32(245, 124, 71, 255));
    pen.AddBezierCubic(p(10, 18), p(13, 27), p(29, 30), p(34, 23), IM_COL32(249, 231, 201, 255),
                       4 * scale_);
    pen.AddCircleFilled(p(17, 15), 2 * scale_, IM_COL32(255, 235, 213, 255));
  } else {
    for (unsigned i = 0; i < 6; ++i) {
      const auto y = 15 + 3.45F * static_cast<float>(i);
      pen.AddLine(p(9, y), p(36, y - 6),
                  i == 5 ? IM_COL32(247, 112, 58, 255) : IM_COL32(239, 195, 139, 255),
                  2.5F * scale_);
    }
  }
  const auto size = ImGui::CalcTextSize(text);
  if (!tracing_ && (size.x + 46 * scale_ > width || size.y > 41 * scale_)) {
    ++clipped_;
  }
  const ImVec2 origin{pos.x + 42 * scale_, pos.y + (41 * scale_ - size.y) * .5F};
  item("tile", text, pressed, origin);
  pen.AddText(origin, ImGui::GetColorU32(on ? mint : ImVec4{.93F, .96F, .98F, 1}), text);
}

void Controls::placement_tools() {
  using placement::Prop;
  using Code = placement::PlacementCode;
  draw_text(muted, "PLATZIEREN");
  if (!named()) {
    right_label("E", muted);
  }
  icon(Prop::rock, "Fels");
  // Keep the placement action distinct from the stopped character selector.
  const auto& placed = state_.scene->placements;
  const bool spawn =
      std::ranges::find(placed, "jolt-ball", &world::Placement::prefab) != placed.end();
  icon(Prop::ball, state_.robot ? (spawn ? "Start versetzen" : "Start setzen")
                                : (spawn ? "Kugel versetzen" : "Kugel setzen"));
  icon(Prop::bridge, "Holzsteg (6 Bohlen)");
  ImGui::Spacing();
  ImGui::Separator();
  if (placed_ && state_.error.empty()) {
    draw_text(mint, "Gesetzt");
    draw_text(muted, "Strg+Z zum Zurücknehmen");
    return;
  }
  const bool bridge = prop_ == Prop::bridge;
  if (cursor_.result.empty()) {
    draw_text(muted, "%s", bridge ? "Auf die Markierung" : "Im Gelände zeigen");
    draw_text(muted, "%s", bridge ? "im Wasser zeigen" : "Klick zum Setzen");
    return;
  }
  if (proposal_) {
    draw_text(mint, "%s", bridge ? "Beide Ufer tragen" : "Boden frei");
    draw_text(muted, "Klick zum Setzen");
    return;
  }
  const char* text = "Außerhalb der Fläche";
  switch (proposal_.code) {
  case Code::UNDERWATER:
    text = "Wasser am Anker";
    break;
  case Code::TOO_STEEP:
    text = "Hang zu steil";
    break;
  case Code::OVERLAP:
    text = "Kollision mit Objekt";
    break;
  case Code::NO_CROSSING:
    text = "Keine Wegquerung";
    break;
  case Code::INVALID_BANKS:
    text = "Ufer ungeeignet";
    break;
  case Code::CAPACITY:
    text = "Zu viele Objekte";
    break;
  default:
    break;
  }
  draw_text(amber, "%s", text);
  draw_text(muted, "%s", bridge ? "Freie Querung wählen" : "Andere Stelle wählen");
}

void Controls::path_tools() {
  const auto* path = selected_path();
  draw_text(muted, "WEG");
  if (!named()) {
    right_label("W", muted);
  }
  meter("Breite", width_mm_, 1500, 8000);
  if (ImGui::IsItemDeactivatedAfterEdit() && path && !base_) {
    id_ = state_.next_id;
    base_ = state_.scene;
    trail_.clear();
    for (const auto& p : path->points) {
      trail_.push_back(
          {static_cast<int>(std::lround(p[0] * 1000)), static_cast<int>(std::lround(p[1] * 1000))});
    }
    path_command(Action::commit);
    base_.reset();
    trail_.clear();
  }
  if (button("Neuer Weg", ImGui::GetContentRegionAvail().x / scale_)) {
    route_.clear();
    first_.reset();
  }
  ImGui::Spacing();
  ImGui::Separator();
  draw_text(mint, "%s",
            dragging_ ? "Loslassen zum Setzen"
            : first_  ? "Zweiten Punkt setzen"
            : path    ? "Weiteren Punkt setzen"
                      : "Ersten Punkt setzen");
  draw_text(muted, "Punkte ziehen zum Ändern");
  const auto wet = state_.layout->crossings.size();
  if (wet) {
    draw_text(amber, "Wasserquerungen  %zu", wet);
    draw_text(muted, "Platzieren > Holzsteg");
  } else {
    draw_text(muted, "Über Wasser zeichnen");
    draw_text(muted, "für einen Holzsteg");
  }
}

void Controls::lighting() {
  ImGui::BeginDisabled(state_.paused);
  const bool river = state_.preset == Scene::rapids || state_.preset == Scene::showcase;
  auto effects = state_.effects;
  if (named()) {
    draw_text(mint, "Sonnenhöhe");
    char degrees[24]{};
    std::snprintf(degrees, sizeof(degrees), "%.0f°", effects.sun_elevation_deg);
    right_label(degrees, mint);
    ImGui::SetNextItemWidth(-1);
    const bool edited = ImGui::SliderFloat("##sun", &effects.sun_elevation_deg, 1, 89, "",
                                           ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    item("slider", "Sonnenhöhe", edited);
    if (edited) {
      send(Action::set_sun);
      pending_.sun_elevation_deg = effects.sun_elevation_deg;
    }
    ImGui::Separator();
    ImGui::BeginGroup();
  }
  const auto toggle = [&](const char* label, bool& active, Action action) {
    if (checkbox(label, active)) {
      send(action);
    }
  };
  draw_text(muted, "BELEUCHTUNG");
  bool shadows = state_.shadows;
  toggle("Schatten", shadows, Action::toggle_shadows);
  ImGui::BeginDisabled(!shadows);
  toggle("Weiche Kaskaden", effects.csm, Action::toggle_csm);
  if (named()) {
    ImGui::BeginDisabled(!effects.csm);
    toggle("PCSS", effects.pcss, Action::toggle_pcss);
    ImGui::EndDisabled();
  }
  toggle("Kontaktschatten", effects.contacts, Action::toggle_contacts);
  ImGui::EndDisabled();
  toggle("GTAO", effects.gtao, Action::toggle_gtao);
  toggle("Indirektes Licht", effects.gi, Action::toggle_gi);
  if (state_.preset != Scene::rapids) {
    ImGui::BeginDisabled(state_.playing || state_.preview);
    bool grass = state_.grass;
    toggle("Gras", grass, Action::toggle_grass);
    ImGui::EndDisabled();
  }
  if (named()) {
    ImGui::EndGroup();
    ImGui::SameLine(205 * scale_);
    ImGui::BeginGroup();
    draw_text(muted, "ATMOSPHÄRE");
  }
  toggle("Volumennebel", effects.fog, Action::toggle_fog);
  ImGui::BeginDisabled(!effects.fog);
  if (named()) {
    toggle("Lichtschäfte", effects.volume_shadows, Action::toggle_volume_shadows);
  }
  toggle("Wolkenschatten", effects.clouds, Action::toggle_clouds);
  if (river) {
    toggle("Gischtlicht", effects.spray_light, Action::toggle_spray_light);
  }
  ImGui::EndDisabled();
  toggle("Bloom", effects.bloom, Action::toggle_bloom);
  toggle("Auto-Belichtung", effects.auto_exposure, Action::toggle_auto_exposure);
  if (river) {
    auto water = state_.rapids;
    toggle("Schaum", water.foam, Action::toggle_foam);
    toggle("Wasserfall", water.falls, Action::toggle_falls);
  }
  if (named()) {
    ImGui::EndGroup();
  }
  ImGui::EndDisabled();
}

void Controls::tools() {
  const bool building = panel_ == Panel::path || panel_ == Panel::place;
  if (panel_ == Panel::hidden || (state_.playing && (panel_ == Panel::brush || building))) {
    return;
  }
  const bool editing = state_.preset == Scene::editor && !state_.playing;
  const bool cliffs = state_.valley || state_.preset == Scene::showcase;
  const int camera_rows = named() ? 211 + (cliffs ? 125 : 0) : (cliffs ? 306 : 176);
  ImGui::SetNextWindowPos({14 * scale_, (editing ? 126.F : 71.F) * scale_});
  const auto width = panel_size_.width                      ? static_cast<float>(panel_size_.width)
                     : building                             ? 232.F
                     : panel_ == Panel::camera              ? (named() ? 246.F : 216.F)
                     : panel_ == Panel::lighting && named() ? 396.F
                                                            : 198.F;
  const auto rows = panel_size_.height          ? panel_size_.height
                    : panel_ == Panel::path     ? 257
                    : panel_ == Panel::place    ? 257
                    : panel_ == Panel::camera   ? camera_rows
                    : panel_ == Panel::lighting ? (named() ? 346 : 366)
                    : lake_                     ? (level_ ? 198 : 315)
                                                : 255;
  ImGui::SetNextWindowSize({width * scale_, static_cast<float>(rows) * scale_});
  begin(building ? "Bauwerkzeuge" : "Optionen", flags);
  if (building) {
    ImGui::BeginDisabled(state_.paused);
    if (panel_ == Panel::path) {
      path_tools();
    } else {
      placement_tools();
    }
    ImGui::EndDisabled();
  } else if (panel_ == Panel::camera) {
    ImGui::BeginDisabled(state_.paused);
    draw_text(muted, "KAMERAS");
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
    if (!named()) {
      ImGui::BeginDisabled(state_.preview);
      if (button("Ansicht speichern", content / scale_)) {
        send(Action::save_view);
        pending_.view = state_.view;
      }
      ImGui::EndDisabled();
    }
    ImGui::Separator();
    if (named()) {
      camera_hint("WASD", state_.playing ? "Laufen" : "Fliegen");
      camera_hint("Umschalt", state_.playing ? "Sprint" : "Schneller");
      if (state_.playing) {
        camera_hint("Esc", "Maus lösen");
      } else {
        camera_hint("Q / E", "Runter / hoch");
      }
    }
    camera_hint("Rechts ziehen", "Drehen");
    camera_hint("Mitte ziehen", "Schwenken");
    camera_hint("Mausrad", named() && !state_.playing ? "Vor / zurück" : "Zoomen");
    if (cliffs) {
      ImGui::Separator();
      draw_text(muted, "FELSSICHTBARKEIT");
      auto effects = state_.effects;
      if (checkbox("Meshlet-Culling", effects.meshlets)) {
        send(Action::toggle_meshlets);
      }
      ImGui::BeginDisabled(!effects.meshlets);
      if (checkbox("Hi-Z", effects.hiz)) {
        send(Action::toggle_hiz);
      }
      ImGui::EndDisabled();
      if (checkbox("Clusterfarben", effects.meshlet_debug)) {
        send(Action::toggle_meshlet_debug);
      }
    }
    ImGui::EndDisabled();
  } else if (panel_ == Panel::lighting) {
    lighting();
  } else {
    // Window size and content must agree even on the switching frame.
    // Apply the mode after the panel has finished drawing at its old size.
    bool next_lake = lake_;
    if (button("Gelände", 86, !lake_)) {
      next_lake = false;
    }
    ImGui::SameLine();
    if (button("See", 86, lake_)) {
      next_lake = true;
    }
    ImGui::Spacing();
    bool second = lake_ ? level_ : lower_;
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
    draw_text(muted, "%s",
              lake_ ? level_ ? "In einen See klicken" : "Mulde platzieren" : "Ziehen zum Formen");
    if (!lake_ || !level_) {
      draw_text(muted, "Strg + Rad     Radius");
    }
    (lake_ ? level_ : lower_) = second;
    lake_ = next_lake;
  }
  check_panel();
  ImGui::End();
}

void Controls::status() {
  const auto& hash = state_.scene->world_hash;
  const bool failed = !state_.error.empty();
  const float y = ImGui::GetIO().DisplaySize.y - 14 * scale_;
  if (!editable()) {
    const auto* mode = state_.paused ? "GPU frei" : state_.playing ? "unit-07" : "Freiflug";
    const auto* tip =
        state_.paused ? "P zum Fortsetzen"
        : state_.playing
            ? (mouse_.captured() ? "WASD laufen  ·  Leertaste springen  ·  Esc löst die Maus"
                                 : "WASD laufen  ·  Leertaste springen  ·  Klick fängt die Maus")
            : "WASD  ·  Q runter  ·  E hoch  ·  Rechts ziehen zum Umsehen  ·  H blendet aus";
    const auto width = ImGui::CalcTextSize(mode).x + ImGui::CalcTextSize(tip).x + 39 * scale_;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * .5F, y}, ImGuiCond_Always, {.5F, 1});
    ImGui::SetNextWindowSize({failed ? 460 * scale_ : width, 34 * scale_});
    begin("Hinweis", flags);
    if (failed) {
      draw_text(amber, "Abgelehnt  %.*s", static_cast<int>(state_.error.size()),
                state_.error.data());
    } else {
      draw_text(mint, "%s", mode);
      ImGui::SameLine(0, 15 * scale_);
      draw_text(muted, "%s", tip);
    }
    check_panel();
    ImGui::End();
    return;
  }
  const bool full = !compact_ || state_.paused;
  const float width = full ? 414 : 305;
  ImGui::SetNextWindowPos({14 * scale_, y}, ImGuiCond_Always, {0, 1});
  ImGui::SetNextWindowSize({width * scale_, (failed ? 50.F : 34.F) * scale_});
  begin("Revision", flags);
  if (full) {
    draw_text(state_.paused ? amber : mint, "%s",
              state_.paused    ? "GPU frei"
              : state_.playing ? "Simulation"
                               : "Entwurf");
    ImGui::SameLine(0, 13 * scale_);
    draw_text(ImGui::GetStyleColorVec4(ImGuiCol_Text), "Rev. %u   %.12s", state_.scene->revision,
              hash.c_str() + 8);
    if (state_.connected) {
      ImGui::SameLine(0, 13 * scale_);
      draw_text(mint, "IPC");
    }
    if (state_.playing) {
      ImGui::SameLine();
      draw_text(ImGui::GetStyleColorVec4(ImGuiCol_Text), "  %llu",
                static_cast<unsigned long long>(state_.ball_tick));
    }
  } else {
    draw_text(ImGui::GetStyleColorVec4(ImGuiCol_Text), "Szene  %s", hash.c_str());
  }
  if (failed) {
    ImGui::SetCursorPosY(26 * scale_);
    const auto error = state_.error;
    const auto message = error == "INVALID_STRIP"       ? "Weg zu eng oder außerhalb"
                         : error == "DEGENERATE_PATH"   ? "Punkte liegen aufeinander"
                         : error == "UNDERWATER"        ? "Anker unter Wasser"
                         : error == "OVERLAP"           ? "Objekte überlappen sich"
                         : error == "TOO_STEEP"         ? "Hang zu steil"
                         : error == "INVALID_BANKS"     ? "Ufer ungeeignet"
                         : error == "INVALID_ANCHOR"    ? "Boden unter Objekt verändert"
                         : error == "TARGET_NOT_ACTIVE" ? "Auswahl nicht mehr aktiv"
                                                        : error;
    draw_text(amber, "Abgelehnt  %.*s", static_cast<int>(message.size()), message.data());
  }
  check_panel();
  ImGui::End();
  if (state_.playing && !state_.paused) {
    ImGui::SetNextWindowPos({435 * scale_, y}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize({151 * scale_, 34 * scale_});
    begin("Maus", flags);
    draw_text(mint, "%s", mouse_.captured() ? "Esc löst Maus" : "Klick fängt Maus");
    check_panel();
    ImGui::End();
  }
  if (full && !state_.playing) {
    ImGui::SetNextWindowPos({435 * scale_, y}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize({151 * scale_, (named() ? 41.F : 39.F) * scale_});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {5 * scale_, 5 * scale_});
    begin("Spielfigur", flags);
    ImGui::PopStyleVar();
    ImGui::BeginDisabled(state_.paused);
    if (button("Kugel", 59, !state_.robot) && state_.robot) {
      send(Action::select_ball);
    }
    ImGui::SameLine(0, 5 * scale_);
    if (button("Roboter", 76, state_.robot) && !state_.robot) {
      send(Action::select_robot);
    }
    ImGui::EndDisabled();
    check_panel();
    ImGui::End();
  }
  if (full) {
    ImGui::SetNextWindowPos({946 * scale_, y}, ImGuiCond_Always, {1, 1});
    ImGui::SetNextWindowSize({353 * scale_, 34 * scale_});
    begin("Hinweis", flags);
    if (state_.paused) {
      draw_text(amber, named() ? "Pause · Zurück und Wiederholen aktiv"
                               : "Standbild   |   Undo und Redo aktiv");
    } else if (state_.robot && state_.playing && state_.bend_mm > 0) {
      draw_text(mint, "Roboter   |   Steg %.1f mm", state_.bend_mm);
    } else if (state_.robot && state_.playing) {
      draw_text(mint, named() ? "WASD · Umschalt sprinten · Esc lösen"
                              : "WASD · Shift Sprint · Leertaste Sprung");
    } else if (state_.playing && state_.grass && !state_.fractures && state_.bend_mm == 0) {
      draw_text(mint, "%zu Halme   |   Spur max. %.0f mm", state_.roots, state_.max_depth_mm);
    } else if (state_.playing && has_bridge()) {
      if (state_.fractures) {
        const auto count = std::ranges::count(state_.scene->placements, "timber-bridge",
                                              &world::Placement::prefab);
        const auto total = static_cast<std::size_t>(count) * placement::BridgeAssembly::plank_count;
        draw_text(amber, "Gelöst  %zu    |    Fest  %zu von %zu", state_.fractures,
                  total - state_.fractures, total);
      } else {
        draw_text(mint, "Steg intakt   |   Biegung %.1f mm", state_.bend_mm);
      }
    } else if (panel_ == Panel::place && placed_) {
      draw_text(mint, "%s gesetzt   |   Strg+Z zurück",
                prop_ == placement::Prop::bridge ? "Holzsteg"
                : prop_ == placement::Prop::rock ? "Fels"
                : state_.robot                   ? "Startpunkt"
                                                 : "Kugel");
    } else if (!state_.notice.empty()) {
      draw_text(mint, "%.*s", static_cast<int>(state_.notice.size()), state_.notice.data());
    } else if (state_.playing) {
      draw_text(muted, "Leertaste zum Stoppen");
    } else if (named()) {
      draw_text(muted, "WASD fliegen  ·  Q/E ab/auf  ·  H ausblenden");
    } else if (state_.grass) {
      draw_text(muted, "%zu Halme   |   Play starten", state_.roots);
    } else if (has_bridge() && state_.ball) {
      draw_text(muted, "Orange = Sollbruch   |   Play starten");
    } else {
      draw_text(muted, "Rechts ziehen zum Drehen   |   Rad zoomt");
    }
    check_panel();
    ImGui::End();
  }
}

void Controls::check_panel() {
  // ScrollMax describes the previous frame's content on a tab switch.
  // During tracing each current item and full label has its own clip test.
  if (tracing_) {
    return;
  }
  const float edge = ImGui::GetWindowWidth();
  if (ImGui::GetScrollMaxX() > 0 || ImGui::GetScrollMaxY() > 0 ||
      ImGui::GetCursorPosY() > ImGui::GetWindowHeight() + 1 ||
      ImGui::GetItemRectMax().x > ImGui::GetWindowPos().x + edge + 1) {
    ++clipped_;
  }
}

void Controls::draw() {
  clipped_ = 0;
  layout_.panels.clear();
  layout_.viewport = !state_.closing && !ImGui::GetIO().WantCaptureMouse;
  if (state_.closing) {
    cursor_ = {};
    footprint_ = {};
    ImGui::GetBackgroundDrawList()->AddRectFilled({0, 0}, ImGui::GetIO().DisplaySize,
                                                  IM_COL32(0, 10, 14, 116));
    ImGui::SetNextWindowPos({480 * scale_, 270 * scale_}, ImGuiCond_Always, {.5F, .5F});
    ImGui::SetNextWindowSize({410 * scale_, 120 * scale_});
    begin("Schließen", flags);
    draw_text(mint, "Änderungen vor dem Schließen speichern?");
    if (state_.error.empty()) {
      draw_text(muted, "Der Entwurf enthält ungespeicherte Änderungen.");
    } else {
      draw_text(amber, "%.*s", static_cast<int>(state_.error.size()), state_.error.data());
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
    check_panel();
    cursor_.clipped = clipped_;
    ImGui::End();
    return;
  }
  cursor_ = {};
  if (hidden_) {
    viewport();
    return;
  }
  toolbar();
  if (!state_.playing && !state_.paused) {
    if (panel_ == Panel::path) {
      cursor_.tool = "path";
    }
    if (panel_ == Panel::place) {
      cursor_.tool = prop_ == placement::Prop::bridge ? "timber-bridge"
                     : prop_ == placement::Prop::ball ? "jolt-ball"
                                                      : "rock";
    }
  }
  viewport();
  tools();
  status();
  cursor_.clipped = clipped_;
}
} // namespace wind::editor
