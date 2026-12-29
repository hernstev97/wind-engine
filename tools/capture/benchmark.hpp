#pragma once

#include "application.hpp"
#include "output.hpp"
#include "playback.hpp"

namespace wind::capture {
[[nodiscard]] Json benchmark(render::Renderer& renderer, render::Metrics& metrics,
                             render::Frame frame, bool validation, AllocationCounter counter,
                             const PreviewMaterials& materials, bool return_trip,
                             const render::Camera& destination);
} // namespace wind::capture
