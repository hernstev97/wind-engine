#pragma once

#include <filesystem>
#include <wind/render/renderer.hpp>

namespace wind::capture {
[[nodiscard]] world::Status reload_shader(render::Renderer& renderer,
                                          const std::filesystem::path& source);
}
