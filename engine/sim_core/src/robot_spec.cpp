#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <wind/sim/robot.hpp>

namespace wind::sim {
namespace {
using Json = nlohmann::json;
constexpr Status bad_rig{Error::invalid_mesh, "Invalid rigid joint specification"};
constexpr Status bad_motion{Error::initialization, "Invalid movement specification"};
} // namespace

Result<RobotRig> parse_robot_rig(std::string_view text) noexcept try {
  if (text.empty() || text.size() > 65536 || text.find('\0') != std::string_view::npos) {
    return {{}, bad_rig};
  }
  const auto json = Json::parse(text, [](int depth, Json::parse_event_t, const Json&) {
    if (depth > 8) {
      throw std::invalid_argument(std::string(bad_rig.message));
    }
    return true;
  });
  const auto& pivots = json.at("pivots");
  if (json.at("schema") != 1 || json.at("units") != "mm" || json.at("working_height_mm") != 1000 ||
      !pivots.is_array() || pivots.size() != RobotRig::right_mount) {
    return {{}, bad_rig};
  }
  RobotRig rig;
  for (std::size_t i = 0; i < pivots.size(); ++i) {
    const auto& entry = pivots[i];
    const auto parent = i == 0 ? "World" : RobotRig::names[RobotRig::parent[i]];
    if (entry.at("name") != RobotRig::names[i] || entry.at("parent") != parent) {
      return {{}, bad_rig};
    }
    const auto coordinate = [&](const char* axis) {
      const auto& mm = entry.at(axis);
      if (!mm.is_number_integer() || (mm.is_number_unsigned() && mm.get<std::uint64_t>() > 1000) ||
          mm < -1000 || mm > 1000) {
        throw std::invalid_argument(std::string(bad_rig.message));
      }
      return mm.get<float>() / 1000;
    };
    const world::Vec3 p{coordinate("x_mm"), coordinate("y_mm"), coordinate("z_mm")};
    rig.bind_m[i] = p;
    if (i >= RobotRig::mount) {
      rig.bind_m[i + RobotRig::mirror] = {-p.x, p.y, p.z};
    }
  }
  return {rig};
} catch (...) {
  return {{}, bad_rig};
}

bool Movement::valid() const noexcept {
  const auto within = [](float value, float low, float high) {
    return value >= low && value <= high;
  };
  return within(walk_m_s, .4F, 1.6F) && within(sprint_m_s, 1.2F, 3.2F) &&
         within(acceleration_m_s2, 1, 16) && within(walk_steps_hz, 1.5F, 4.5F) &&
         within(sprint_steps_hz, 3, 7) && within(walk_lean_deg, 0, 14) &&
         within(sprint_lean_deg, 4, 26) && within(antenna_hz, 1, 8) && walk_m_s < sprint_m_s &&
         sprint_lean_deg > walk_lean_deg &&
         walk_m_s / walk_steps_hz < sprint_m_s / sprint_steps_hz &&
         sprint_m_s / sprint_steps_hz <= .54F;
}

Result<Movement> parse_movement(std::string_view text) noexcept try {
  if (text.empty() || text.size() > 4096 || text.find('\0') != std::string_view::npos) {
    return {{}, bad_motion};
  }
  std::size_t fields = 0;
  auto source = Json::parse(text, [&](int depth, Json::parse_event_t event, const Json&) {
    if (depth > 1) {
      throw std::invalid_argument(std::string(bad_motion.message));
    }
    if (event == Json::parse_event_t::key) {
      ++fields;
    }
    return true;
  });
  if (!source.is_object() || source.size() != fields || source.at("schema") != 1) {
    return {{}, bad_motion};
  }
  source.erase("schema");
  Movement m;
  const auto read = [&](const char* name, float& value) {
    if (auto it = source.find(name); it != source.end()) {
      if (!it->is_number()) {
        throw std::invalid_argument(std::string(bad_motion.message));
      }
      value = it->get<float>();
      source.erase(it);
    }
  };
  read("walk_m_s", m.walk_m_s);
  read("sprint_m_s", m.sprint_m_s);
  read("acceleration_m_s2", m.acceleration_m_s2);
  read("walk_steps_hz", m.walk_steps_hz);
  read("sprint_steps_hz", m.sprint_steps_hz);
  read("walk_lean_deg", m.walk_lean_deg);
  read("sprint_lean_deg", m.sprint_lean_deg);
  read("antenna_hz", m.antenna_hz);
  if (!source.empty() || !m.valid()) {
    return {{}, bad_motion};
  }
  return {m};
} catch (...) {
  return {{}, bad_motion};
}
} // namespace wind::sim
