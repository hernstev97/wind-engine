#include "controls.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace wind::editor {
namespace {
// Paused frames only use solid shapes and the CPU-resident ImGui font atlas.
// Rasterize those triangles into a copy, keeping the scene itself immutable.
float edge(ImVec2 a, ImVec2 b, ImVec2 p) {
  return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

std::uint32_t mix(std::uint32_t below, std::uint32_t above, unsigned alpha) {
  std::uint32_t result = 0xff000000U;
  for (unsigned shift = 0; shift < 24; shift += 8) {
    const auto lo = (below >> shift) & 255U, hi = (above >> shift) & 255U;
    result |= ((lo * (255 - alpha) + hi * alpha + 127) / 255) << shift;
  }
  return result;
}

void triangle(int width, int height, std::span<std::uint32_t> pixels, const ImDrawCmd& cmd,
              const ImDrawVert& a, const ImDrawVert& b, const ImDrawVert& c) {
  const auto* tex = cmd.TexRef._TexData;
  const auto area = edge(a.pos, b.pos, c.pos);
  if (area == 0 || !tex || !tex->Pixels) {
    return;
  }
  const auto& clip = cmd.ClipRect;
  const int left =
      std::max(0, static_cast<int>(std::max(clip.x, std::min({a.pos.x, b.pos.x, c.pos.x}))));
  const int top =
      std::max(0, static_cast<int>(std::max(clip.y, std::min({a.pos.y, b.pos.y, c.pos.y}))));
  const int right = std::min(
      width, static_cast<int>(std::ceil(std::min(clip.z, std::max({a.pos.x, b.pos.x, c.pos.x})))));
  const int bottom = std::min(
      height, static_cast<int>(std::ceil(std::min(clip.w, std::max({a.pos.y, b.pos.y, c.pos.y})))));
  const auto opacity = [](ImU32 col) { return static_cast<float>(col >> 24U); };
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      const ImVec2 p{static_cast<float>(x) + .5F, static_cast<float>(y) + .5F};
      const float i = edge(b.pos, c.pos, p) / area;
      const float j = edge(c.pos, a.pos, p) / area;
      const float k = edge(a.pos, b.pos, p) / area;
      if (i < 0 || j < 0 || k < 0) {
        continue;
      }
      const auto coordinate = [&](float u, float v, float w, int n) {
        return std::clamp(static_cast<int>((i * u + j * v + k * w) * static_cast<float>(n)), 0,
                          n - 1);
      };
      const auto u = coordinate(a.uv.x, b.uv.x, c.uv.x, tex->Width);
      const auto v = coordinate(a.uv.y, b.uv.y, c.uv.y, tex->Height);
      const auto coverage = tex->Pixels[(v * tex->Width + u + 1) * tex->BytesPerPixel - 1];
      const auto alpha =
          std::min(255U, static_cast<unsigned>(i * opacity(a.col) + j * opacity(b.col) +
                                               k * opacity(c.col)));
      auto& pixel = pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                           static_cast<std::size_t>(x)];
      pixel = mix(pixel, a.col, alpha * coverage / 255);
    }
  }
}
} // namespace

world::Status software_frame(SDL_Window* window, std::uint32_t rows,
                             std::span<const std::uint32_t> frozen,
                             std::vector<std::uint32_t>& pixels) {
  auto* surface = window ? SDL_GetWindowSurface(window) : nullptr;
  const auto stride = rows * 16 / 9;
  const int width = surface ? surface->w : static_cast<int>(stride);
  const int height = surface ? surface->h : static_cast<int>(rows);
  if ((window && !surface) || width <= 0 || height <= 0 ||
      frozen.size() != static_cast<std::size_t>(stride) * rows) {
    return {5, "PAUSE_SURFACE", "Invalid frozen image or client dimensions", {}, {}};
  }
  if (static_cast<unsigned>(width) == stride && static_cast<unsigned>(height) == rows) {
    pixels.assign(frozen.begin(), frozen.end());
  } else {
    // Match the presenter's nearest-neighbour blit after a window resize.
    const auto w = static_cast<std::size_t>(width);
    const auto h = static_cast<std::size_t>(height);
    pixels.resize(w * h);
    for (std::size_t y = 0; y < h; ++y) {
      const auto line = ((2 * y + 1) * rows / (2 * h)) * stride;
      for (std::size_t x = 0; x < w; ++x) {
        pixels[y * w + x] = frozen[line + (2 * x + 1) * stride / (2 * w)];
      }
    }
  }
  for (const auto* list : ImGui::GetDrawData()->CmdLists) {
    for (const auto& cmd : list->CmdBuffer) {
      const auto* indices = list->IdxBuffer.Data + cmd.IdxOffset;
      const auto* vertices = list->VtxBuffer.Data + cmd.VtxOffset;
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
        triangle(width, height, pixels, cmd, vertices[indices[i]], vertices[indices[i + 1]],
                 vertices[indices[i + 2]]);
      }
    }
  }
  if (!surface) {
    return {};
  }
  if (!SDL_ConvertPixels(surface->w, surface->h, SDL_PIXELFORMAT_RGBA32, pixels.data(),
                         4 * surface->w, surface->format, surface->pixels, surface->pitch) ||
      !SDL_UpdateWindowSurface(window)) {
    return {5, "PAUSE_PRESENT", SDL_GetError(), {}, {}};
  }
  return {};
}
} // namespace wind::editor
