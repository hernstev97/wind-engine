#pragma once

#include <filesystem>
#include <memory>
#include <wind/render/asset.hpp>
#include <wind/world/world.hpp>

namespace wind::capture {

struct ModelResult {
  world::Status status;
  std::shared_ptr<const render::LiveAsset> model;
};

[[nodiscard]] ModelResult load_asset(const std::filesystem::path& directory) noexcept;

} // namespace wind::capture
