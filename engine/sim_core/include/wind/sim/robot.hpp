#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <wind/sim/simulation.hpp>

namespace wind::world {
struct Snapshot;
}

namespace wind::sim {
struct PlankPose;

// Parent-first order. The first 14 slots match the millimetre specification.
// The remaining nine mirror the left arm, gripper and leg.
struct RobotRig {
  enum Joint : std::uint8_t {
    root,
    pelvis,
    chest,
    head,
    antenna,
    mount,
    boom,
    elbow,
    palm,
    outer,
    inner,
    hip,
    knee,
    ankle,
    right_mount,
    right_boom,
    right_elbow,
    right_palm,
    right_outer,
    right_inner,
    right_hip,
    right_knee,
    right_ankle,
    count
  };
  static constexpr std::size_t mirror = right_mount - mount;
  static constexpr std::array<std::string_view, count> names{
      "Root",       "Pelvis",     "Chest",   "Head",       "Antenna",    "Mount.L",
      "Boom.L",     "Elbow.L",    "Palm.L",  "JawOuter.L", "JawInner.L", "Hip.L",
      "Knee.L",     "Ankle.L",    "Mount.R", "Boom.R",     "Elbow.R",    "Palm.R",
      "JawOuter.R", "JawInner.R", "Hip.R",   "Knee.R",     "Ankle.R"};
  static constexpr std::array<Joint, count> parent{
      root,       root,        pelvis,     chest,      head,   chest,     mount,     boom,
      elbow,      palm,        palm,       pelvis,     hip,    knee,      chest,     right_mount,
      right_boom, right_elbow, right_palm, right_palm, pelvis, right_hip, right_knee};
  // Lower perimeter of the two rigid rubber pads, relative to the ankle.
  // A tilted foot rolls about its actual heel or toe, never its bounding box.
  static constexpr std::array<std::array<float, 2>, 9> sole_rim_mm{{{72.964F, -45.806F},
                                                                    {71.978F, -131.588F},
                                                                    {64.090F, -154.266F},
                                                                    {62.118F, -16.226F},
                                                                    {46.342F, -165.112F},
                                                                    {67.048F, 6.385F},
                                                                    {67.048F, 61.601F},
                                                                    {59.160F, -5.447F},
                                                                    {53.244F, 71.461F}}};

  std::array<world::Vec3, count> bind_m{}; // absolute, Z up
};

struct Movement {
  float walk_m_s{1.04F}, sprint_m_s{2.25F}, acceleration_m_s2{4.8F};
  float walk_steps_hz{3.1F}, sprint_steps_hz{4.9F};
  float walk_lean_deg{6}, sprint_lean_deg{18}, antenna_hz{3.7F};
  [[nodiscard]] bool valid() const noexcept;
};

[[nodiscard]] Result<RobotRig> parse_robot_rig(std::string_view specification) noexcept;
[[nodiscard]] Result<Movement> parse_movement(std::string_view json) noexcept;

struct RobotInput {
  // Relative to camera yaw. Zero looks down -Y, positive turns toward +X.
  float forward{}, left{}, look_yaw_rad{};
  bool sprint{}, jump{};
  bool operator==(const RobotInput&) const = default;
};

struct JointPose {
  world::Vec3 position_m;
  Rotation rotation;
  bool operator==(const JointPose&) const = default;
};

struct Foot {
  ContactImpulse load;
  bool planted{}, terrain{};
  int plank{-1};
};

struct RobotPose {
  BodyState body;
  std::array<JointPose, RobotRig::count> joints;
  std::array<Foot, 2> feet;
  float yaw_rad{}, head_rad{}, lean_rad{}, antenna_rad{}, boom_rad{}, elbow_rad{};
  float speed_m_s{}, stride_m{}, phase{};
  bool grounded{};
};

class RobotRun final {
public:
  static constexpr float mass_kg = 275;
  static constexpr float clearance_m = .201F;
  RobotRun() noexcept;
  ~RobotRun();
  RobotRun(RobotRun&&) noexcept;
  RobotRun& operator=(RobotRun&&) noexcept;

  [[nodiscard]] Status start(const world::Snapshot& snapshot, world::Vec3 spawn_m,
                             const RobotRig& rig, Movement movement = {}, float yaw_rad = 0,
                             float timber_kg_m3 = Box{}.density_kg_m3) noexcept;
  [[nodiscard]] Status step(RobotInput input) noexcept;
  [[nodiscard]] const RobotPose& pose() const noexcept;
  [[nodiscard]] float sight_fraction(world::Vec3 eye_m) const noexcept;
  // Diagnostic query on the solved rigid pose, signed positive above the support.
  [[nodiscard]] std::optional<float> sole_gap_mm(std::size_t foot) const noexcept;
  [[nodiscard]] const nature::LakeWaveField* waves() const noexcept;
  [[nodiscard]] std::span<const PlankPose> planks() const noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> state_;
};
} // namespace wind::sim
