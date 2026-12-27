#include "domain.hpp"

#include <algorithm>
#include <cmath>
#include <wind/nature/wind_field.hpp>

namespace wind::nature {
namespace {

double smooth(double t) noexcept {
  t = std::clamp(t, 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

Vec3 turn(Vec3 wind, double angle) noexcept {
  const double c = std::cos(angle);
  const double s = std::sin(angle);
  return {c * wind.x - s * wind.y, s * wind.x + c * wind.y, 0.0};
}

} // namespace

Status WindField::reset(WindProfile profile, std::span<const Gust> gusts) noexcept {
  using detail::bounded;
  using detail::within;
  const auto& front = profile.front;
  if (!bounded(profile.reference_m_s, 200.0) || !within(profile.reference_height_m, 0.01, 1.0e4) ||
      !within(profile.roughness_m, 1.0e-6, profile.reference_height_m) ||
      !bounded(front.anchor_m) || !bounded(front.delay_s_per_m, 100.0) ||
      !within(front.start_s, -1.0e9, 1.0e9) || !within(front.duration_s, 1.0e-6, 1.0e9) ||
      !within(front.turn_rad, -100.0, 100.0)) {
    return {Error::invalid_input, "Invalid wind profile or turning front"};
  }
  if (gusts.size() > max_gusts) {
    return {Error::capacity, "Wind schedule full"};
  }
  for (const auto& gust : gusts) {
    if (!bounded(gust.center_m) || !bounded(gust.drift_m_s, 200.0) ||
        !bounded(gust.added_m_s, 200.0) || !within(gust.radius_m, 1.0e-4, 1.0e6) ||
        !within(gust.start_s, -1.0e9, 1.0e9) || !within(gust.duration_s, 1.0e-6, 1.0e9)) {
      return {Error::invalid_input, "Invalid drifting gust"};
    }
  }
  profile_ = profile;
  std::copy(gusts.begin(), gusts.end(), gusts_.begin());
  count_ = gusts.size();
  tick_ = 0;
  return {};
}

Result<Vec3> WindField::sample(Vec3 position_m) const noexcept {
  if (!detail::bounded(position_m) || position_m.z < 0.0) {
    return {{}, {Error::invalid_input, "Expected world XY and nonnegative height"}};
  }
  Vec3 value;
  row(position_m, 0.0, {&value, 1});
  return {value};
}

void WindField::row(Vec3 first_m, double spacing_m, std::span<Vec3> out) const noexcept {
  const double seconds = static_cast<double>(tick_) * step_s;
  const double z0 = profile_.roughness_m;
  const double scale = std::log1p(first_m.z / z0) / std::log1p(profile_.reference_height_m / z0);
  const Vec3 base{profile_.reference_m_s.x * scale, profile_.reference_m_s.y * scale, 0.0};
  const auto& front = profile_.front;
  const double row_time =
      seconds - front.start_s - front.delay_s_per_m.y * (first_m.y - front.anchor_m.y);
  if (front.turn_rad == 0.0) {
    std::fill(out.begin(), out.end(), base);
  } else if (front.delay_s_per_m.x == 0.0) {
    std::fill(out.begin(), out.end(),
              turn(base, front.turn_rad * smooth(row_time / front.duration_s)));
  } else {
    const auto turned = turn(base, front.turn_rad);
    for (std::size_t i = 0; i < out.size(); ++i) {
      const double x = first_m.x + static_cast<double>(i) * spacing_m;
      const double age = row_time - front.delay_s_per_m.x * (x - front.anchor_m.x);
      if (age <= 0.0) {
        out[i] = base;
      } else if (age >= front.duration_s) {
        out[i] = turned;
      } else {
        out[i] = turn(base, front.turn_rad * smooth(age / front.duration_s));
      }
    }
  }

  for (const auto& gust : std::span(gusts_).first(count_)) {
    const double age = seconds - gust.start_s;
    if (age <= 0.0 || age >= gust.duration_s) {
      continue;
    }
    const double dy = first_m.y - (gust.center_m.y + age * gust.drift_m_s.y);
    const double dz = first_m.z - (gust.center_m.z + age * gust.drift_m_s.z);
    const double radius2 = gust.radius_m * gust.radius_m;
    const double transverse2 = dy * dy + dz * dz;
    if (transverse2 >= radius2) {
      continue;
    }
    const double center_x = gust.center_m.x + age * gust.drift_m_s.x;
    const double phase = age / gust.duration_s;
    // Smooth first/last quarters and a quadratic radial falloff with zero edge slope.
    const double amplitude = scale * smooth(4.0 * phase) * smooth(4.0 * (1.0 - phase));
    for (std::size_t i = 0; i < out.size(); ++i) {
      const double dx = first_m.x + static_cast<double>(i) * spacing_m - center_x;
      const double r = 1.0 - (dx * dx + transverse2) / radius2;
      if (r > 0.0) {
        const double weight = amplitude * r * r;
        out[i].x += weight * gust.added_m_s.x;
        out[i].y += weight * gust.added_m_s.y;
        out[i].z += weight * gust.added_m_s.z;
      }
    }
  }
}

} // namespace wind::nature
