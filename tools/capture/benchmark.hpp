#pragma once

#include "output.hpp"

namespace wind::capture {
[[nodiscard]] Json benchmark(render::Renderer& renderer, render::Metrics& metrics,
                             render::Frame frame, bool validation);
} // namespace wind::capture
