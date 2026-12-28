#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <wind/nature/meadow.hpp>

namespace wind::nature {
bool MeadowConfig::valid_mapping() const noexcept {
  return columns && rows && rows <= Meadow::max_cells / columns && cell_m >= 0.001 &&
         cell_m <= 10 && height_m >= 0.01 && height_m <= 5 && std::abs(origin_m.x) <= 1e6 &&
         std::abs(origin_m.y) <= 1e6;
}

bool MeadowConfig::same_mapping(const MeadowConfig& b) const noexcept {
  return columns == b.columns && rows == b.rows && cell_m == b.cell_m &&
         origin_m.x == b.origin_m.x && origin_m.y == b.origin_m.y;
}

bool MeadowView::valid_channels() const noexcept {
  if (!grid.valid_mapping()) {
    return false;
  }
  const auto size = grid.columns * grid.rows;
  if (bend_x_m.size() != size || bend_y_m.size() != size || lay_x.size() != size ||
      lay_y.size() != size || depth_m.size() != size) {
    return false;
  }
  // Validate all five channels before modifying the previous frame. One vectorizable
  // reduction keeps the cost bounded even for the full 800 x 800 field.
  constexpr float limit = std::numeric_limits<float>::max() / 4; // four weighted terms
  const auto height = static_cast<float>(grid.height_m);
  std::uint32_t invalid = 0;
  for (std::size_t i = 0; i < size; ++i) {
    invalid |= static_cast<std::uint32_t>(!(std::abs(bend_x_m[i]) <= limit));
    invalid |= static_cast<std::uint32_t>(!(std::abs(bend_y_m[i]) <= limit));
    invalid |= static_cast<std::uint32_t>(!(depth_m[i] >= 0 && depth_m[i] <= height));
    invalid |= static_cast<std::uint32_t>(!(std::abs(lay_x[i]) <= 1));
    invalid |= static_cast<std::uint32_t>(!(std::abs(lay_y[i]) <= 1));
  }
  return invalid == 0;
}

Status GrassTrackHistory::reset(const MeadowConfig& grid) noexcept try {
  if (!grid.valid_mapping() ||
      !(grid.recovery_half_life_s >= 1 && grid.recovery_half_life_s <= 600)) {
    return {Error::invalid_input, "Invalid contact history grid or recovery"};
  }
  GrassTrackHistory next;
  next.grid_ = grid;
  const auto count = grid.columns * grid.rows;
  next.previous_.resize(count);
  next.baseline_.resize(count);
  next.depth_.resize(count);
  next.loaded_.resize(count);
  *this = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate grass contact history"};
}

Result<MeadowView> GrassTrackHistory::step(MeadowView raw) noexcept {
  if (depth_.empty() || raw.grid.accumulate_tracks || raw.tick != tick_ + 1 ||
      !raw.grid.same_mapping(grid_) || raw.grid.height_m != grid_.height_m ||
      raw.grid.recovery_half_life_s != grid_.recovery_half_life_s || !raw.valid_channels()) {
    return {{}, {Error::invalid_input, "Expected the next tick of the same meadow"}};
  }

  advance(raw.depth_m);
  raw.depth_m = depth_;
  return {raw};
}

void GrassTrackHistory::advance(std::span<const float> peaks) noexcept {
  const double decay = std::exp2(-step_s * Meadow::bio_time_scale / grid_.recovery_half_life_s);
  const auto recover = [decay](float depth) {
    const auto value = static_cast<float>(depth * decay);
    return value < 1e-6F ? 0.0F : value; // Meadow clears marks below one micrometre
  };
  for (std::size_t i = 0; i < depth_.size(); ++i) {
    const float peak = peaks[i];
    if (peak == 0 && previous_[i] == 0) {
      continue;
    }
    // A depth above free recovery means the pressure peak was refreshed. Take a new
    // baseline only after release. A stationary load must not compound at 60 Hz.
    const bool loaded = peak > recover(previous_[i]);
    if (loaded) {
      baseline_[i] = recover(loaded_[i] ? baseline_[i] : depth_[i]);
      const double standing = 1 - baseline_[i] / grid_.height_m;
      depth_[i] = static_cast<float>(baseline_[i] + standing * peak);
    } else {
      depth_[i] = peak == 0 ? 0 : recover(depth_[i]);
    }
    loaded_[i] = static_cast<std::uint8_t>(loaded);
    previous_[i] = peak;
  }
  ++tick_;
}

} // namespace wind::nature
