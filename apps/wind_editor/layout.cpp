#include "controls.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <imgui_internal.h>

namespace wind::editor {
namespace {
capture::Rect bounds(ImVec2 a, ImVec2 b) {
  return {a.x, a.y, b.x, b.y};
}

bool outside(const capture::Rect& rect, const capture::Rect& clip) {
  return rect[0] < clip[0] || rect[1] < clip[1] || rect[2] > clip[2] || rect[3] > clip[3];
}
} // namespace

void Controls::begin(const char* title, ImGuiWindowFlags flags) {
  ImGui::Begin(title, nullptr, flags);
  if (tracing_) {
    const auto* window = ImGui::GetCurrentWindowRead();
    const auto rect = window->Rect();
    const auto& clip = window->ClipRect;
    layout_.panels.push_back(
        {title, window->ID, bounds(rect.Min, rect.Max), bounds(clip.Min, clip.Max), {}});
  }
}

void Controls::item(std::string_view kind, const char* label, bool activated,
                    std::optional<ImVec2> origin) {
  if (!tracing_) {
    return;
  }
  auto& panel = layout_.panels.back();
  const auto lo = ImGui::GetItemRectMin();
  const auto hi = ImGui::GetItemRectMax();
  capture::Widget widget{kind, label, ImGui::GetItemID(), bounds(lo, hi), {}};
  widget.activated = activated;
  widget.hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
  widget.disabled = (static_cast<unsigned>(ImGui::GetItemFlags()) &
                     static_cast<unsigned>(ImGuiItemFlags_Disabled)) != 0;
  widget.clipped = outside(widget.rect, panel.clip);
  if (kind != "slider") {
    const auto size = ImGui::CalcTextSize(label);
    auto pos = origin.value_or(lo);
    const auto& style = ImGui::GetStyle();
    if (kind == "button") {
      // RenderTextClippedEx aligns inside the padded button, but clamps
      // the origin before clipping. Measure the *full* uncut label.
      pos.x += std::max(style.FramePadding.x, (hi.x - lo.x - size.x) * style.ButtonTextAlign.x);
      pos.y += std::max(style.FramePadding.y, (hi.y - lo.y - size.y) * style.ButtonTextAlign.y);
    } else if (kind == "checkbox") {
      pos.x += ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
      pos.y += style.FramePadding.y;
    }
    const float x = std::trunc(pos.x), y = std::trunc(pos.y);
    widget.text = capture::Rect{x, y, x + size.x, y + size.y};
    widget.clipped |= outside(*widget.text, panel.clip) ||
                      ((kind == "button" || kind == "tile") && outside(*widget.text, widget.rect));
  }
  if (widget.clipped) {
    ++clipped_;
  }
  panel.widgets.push_back(std::move(widget));
}

void Controls::draw_text(ImVec4 color, const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  if (tracing_) {
    ImGuiTextBuffer label;
    label.appendfv(format, args);
    ImGui::TextColored(color, "%s", label.c_str());
    item("text", label.c_str());
  } else {
    ImGui::TextColoredV(color, format, args);
  }
  va_end(args);
}

bool Controls::checkbox(const char* label, bool& value) {
  const bool pressed = ImGui::Checkbox(label, &value);
  item("checkbox", label, pressed);
  return pressed;
}
} // namespace wind::editor
