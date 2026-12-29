#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <vector>
#include <wind/render/renderer.hpp>

namespace wind::capture {
using Json = nlohmann::json;

struct Shot {
  render::Camera camera;
  render::Readback image;
  double frame_ms{}, gpu_ms{};
  std::uint32_t visible_draws{};
  render::MeshletMetrics meshlets{};
};

struct Motion {
  std::size_t changed_pixels{};
  float tip_displacement_m{};
  std::uint64_t interval_ticks{};
};

[[nodiscard]] Motion compare(const render::Readback& first, const render::Readback& second,
                             std::uint64_t ticks, float displacement, std::uint32_t ball_id);
[[nodiscard]] Json write_editor_frame(const std::filesystem::path& folder, std::uint32_t rows,
                                      std::span<const std::uint32_t> rgba,
                                      const render::Readback* scene, std::span<const float> depth);
[[nodiscard]] std::string binary_hash();
[[nodiscard]] Json grass_counts(const render::GrassMetrics& stats);
[[nodiscard]] Json meshlet_counts(const render::MeshletMetrics& stats);
void add_optics(Json& row, const render::Readback& image);
[[nodiscard]] Json pose(const render::Camera& camera, float far_clip);
void write_report(const std::filesystem::path& folder, const Json& report);
[[nodiscard]] Json write_sample(const std::filesystem::path& folder, const Shot& shot,
                                std::uint64_t tick);
[[nodiscard]] Json film_sample(const Shot& shot, std::uint64_t tick);
[[nodiscard]] Json write_capture(const std::filesystem::path& output, std::span<const Shot> views,
                                 Json report, std::chrono::steady_clock::time_point start);
} // namespace wind::capture
