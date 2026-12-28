#include <cmath>
#include <new>
#include <utility>
#include <wind/nature/overwash.hpp>

namespace wind::nature {
Status Overwash::reset(WaterGrid grid, std::span<const double> bed_m,
                       std::span<const double> depth_m, double datum_m, std::uint32_t revision,
                       double half_life_s) noexcept {
  if (grid.columns < 2 || grid.rows < 2 || !std::isfinite(datum_m) ||
      !(half_life_s >= step_s && half_life_s <= 3600)) {
    return {Error::invalid_input, "Invalid overwash domain or half-life"};
  }
  Overwash next;
  if (auto status = next.water_.reset(grid, bed_m, depth_m); !status) {
    return status;
  }
  try {
    next.cells_.resize(bed_m.size());
  } catch (const std::bad_alloc&) {
    return {Error::initialization, "Shore storage unavailable"};
  }
  for (std::size_t i = 0; i < bed_m.size(); ++i) {
    const double local = bed_m[i] - datum_m;
    if (std::abs(local) > 1024) {
      return {Error::invalid_input, "Bed outside local volume"};
    }
    next.cells_[i].bed = static_cast<float>(local);
  }
  next.datum_ = datum_m;
  next.revision_ = revision;
  next.decay_ = static_cast<float>(std::exp2(-step_s / half_life_s));
  next.sample();
  *this = std::move(next);
  return {};
}

Status Overwash::step() noexcept {
  if (auto status = water_.step(); !status) {
    return status;
  }
  sample();
  return {};
}

void Overwash::sample() noexcept {
  const auto depths = water_.read().depth_m;
  for (std::size_t i = 0; i < cells_.size(); ++i) {
    auto& cell = cells_[i];
    cell.depth = static_cast<float>(depths[i]);
    if (cell.depth >= film_m) {
      cell.last_wetted_height = cell.bed + cell.depth;
      cell.wetness_decay = 1;
    } else {
      cell.wetness_decay = cell.wetness_decay < 1e-8F ? 0 : cell.wetness_decay * decay_;
    }
  }
}

OverwashView Overwash::read() const noexcept {
  const auto v = water_.read();
  return {v.grid, datum_, revision_, v.stats.tick, cells_};
}
} // namespace wind::nature
