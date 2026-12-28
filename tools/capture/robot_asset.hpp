#pragma once

#include <filesystem>
#include <memory>
#include <wind/render/asset.hpp>
#include <wind/sim/robot.hpp>
#include <wind/world/world.hpp>

namespace wind::capture {
struct RobotModel {
  world::Status status;
  std::shared_ptr<const render::RobotAsset> asset;
  sim::RobotRig rig;
};
[[nodiscard]] RobotModel load_robot(const std::filesystem::path& directory,
                                    const std::filesystem::path& specification) noexcept;
} // namespace wind::capture
