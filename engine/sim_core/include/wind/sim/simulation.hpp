#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <wind/world/terrain.hpp>

namespace wind::nature {
class LakeWaveField;
}

namespace wind::sim {

enum class Error : std::uint8_t {
  none,
  invalid_mesh,
  invalid_sphere,
  stale_handle,
  capacity,
  initialization,
  update
};

struct [[nodiscard]] Status {
  Error code{};
  std::string_view message;
  [[nodiscard]] explicit operator bool() const noexcept {
    return code == Error::none;
  }
};

template <typename T> struct [[nodiscard]] Result {
  T value{};
  Status status{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return static_cast<bool>(status);
  }
};

// Local to one simulation. Removing a body invalidates every copy of its handle.
class BodyHandle {
  friend class Simulation;
  struct Generation;
  std::weak_ptr<const Generation> generation_;

public:
  [[nodiscard]] bool same_body(const BodyHandle& other) const noexcept {
    const auto body = generation_.lock();
    return body && body == other.generation_.lock();
  }
};

// Meters, meters per second and completed physics ticks. Safe to retain after teardown.
struct Rotation {
  float x{}, y{}, z{}, w{1};
  bool operator==(const Rotation&) const = default;
};

struct BodyState {
  world::Vec3 position;
  world::Vec3 velocity;
  std::uint64_t tick{};
  bool active{};
  bool operator==(const BodyState&) const = default;
};

struct Box {
  world::Vec3 center_m{}, half_m{};
  float yaw_rad{};
  bool releasable{};
  float density_kg_m3{550.0F}; // Dry timber unless an assembly specifies another material.
};

struct Launch {
  float mass_kg{}; // zero keeps the shape's default density
  world::Vec3 velocity_m_s{};
};

struct ContactImpulse {
  world::Vec3 point_m{};
  double impulse_ns{};
};

struct SupportContact : ContactImpulse {
  BodyHandle body;
};

struct SupportHit {
  world::Vec3 point_m, normal;
  BodyHandle body;
  bool terrain{};
};

struct CharacterStep {
  BodyState body;
  double impulse_ns{};
  bool grounded{};
};

struct WaterPlane {
  world::Vec3 center_m{};
  float radius_m{};
  nature::LakeWaveField* field{};                   // borrowed for the synchronous step only
  std::span<const world::FlowProbe> observations{}; // completed samples within 15 cm
};

// Each simulation has one owner thread. Hand off sampled values to other threads.
class Simulation {
public:
  static constexpr std::uint32_t ticks_per_second = 60;
  // Phase 0 includes the four terrain chunks in the overall body budget.
  static constexpr std::uint32_t body_capacity = 128;
  static constexpr std::uint32_t terrain_capacity = 4;
  // Both modes publish at 60 Hz. Fine contacts subdivide the collision solve
  // within the tick for a rolling body on a densely triangulated surface.
  enum class Contacts : std::uint8_t { standard, fine, deck };
  [[nodiscard]] static Result<std::unique_ptr<Simulation>>
  create(Contacts mode = Contacts::standard) noexcept;
  virtual ~Simulation() = default;

  [[nodiscard]] virtual Result<BodyHandle>
  add_terrain(const world::TerrainChunkMesh& mesh) noexcept = 0;
  // Stage a replacement for the same chunk. The handle survives a successful edit.
  [[nodiscard]] virtual Status replace_terrain(const BodyHandle& handle,
                                               const world::TerrainChunkMesh& mesh) noexcept = 0;
  // Minimum radius 1 cm. Round-off and contact tolerances matter below this scale.
  [[nodiscard]] virtual Result<BodyHandle> add_sphere(world::Vec3 center, float radius_m,
                                                      Launch launch = {}) noexcept = 0;
  [[nodiscard]] virtual Result<BodyHandle> add_box(Box box) noexcept = 0;
  [[nodiscard]] virtual Result<BodyHandle>
  add_hull(std::span<const world::Vec3> points_m) noexcept = 0;
  // One Z-up capsule with a queryable kinematic inner body. Its origin is the
  // base of the lower hemisphere. The solver owns vertical velocity.
  [[nodiscard]] virtual Status add_character(world::Vec3 base_m, float mass_kg) noexcept = 0;
  [[nodiscard]] virtual Result<CharacterStep>
  drive_character(world::Vec3 horizontal_m_s, bool jump,
                  std::span<const WaterPlane> water = {}) noexcept = 0;
  [[nodiscard]] virtual std::optional<SupportHit> support_below(world::Vec3 from_m,
                                                                float range_m) const noexcept = 0;
  // Fraction of the segment that is unobstructed, excluding the character itself.
  [[nodiscard]] virtual float sweep_sphere(world::Vec3 from_m, world::Vec3 to_m,
                                           float radius_m) const noexcept = 0;
  // Change the existing support in place. A second release is an error.
  [[nodiscard]] virtual Status release_box(const SupportContact& contact) noexcept = 0;
  [[nodiscard]] virtual Status remove(const BodyHandle& handle) noexcept = 0;
  [[nodiscard]] virtual Result<BodyState> sample(const BodyHandle& handle) const noexcept = 0;
  [[nodiscard]] virtual Result<Rotation> rotation(const BodyHandle& handle) const noexcept = 0;
  // Live rolling contact diagnostic, in radians per second about world axes.
  [[nodiscard]] virtual Result<world::Vec3>
  angular_velocity(const BodyHandle& handle) const noexcept = 0;
  // Reports contacts generated by the last update. Sleeping pairs may no longer be active.
  [[nodiscard]] virtual Result<bool> in_contact(const BodyHandle& first,
                                                const BodyHandle& second) const noexcept = 0;
  // Advances exactly one tick. An update failure invalidates this simulation.
  [[nodiscard]] virtual Status step() noexcept = 0;
  // Resolve the rolling sphere's support impulses over the same 60 Hz tick.
  [[nodiscard]] virtual Status step(const BodyHandle& sphere, std::span<SupportContact> supports,
                                    std::span<const WaterPlane> water = {},
                                    ContactImpulse* terrain = nullptr) noexcept = 0;

private:
  struct Impl;
};

} // namespace wind::sim
