#include "decks.hpp"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <wind/sim/robot.hpp>

namespace wind::sim {
namespace {
using Rig = RobotRig;
using Q = JPH::Quat;
using V = JPH::Vec3;
constexpr float tau = 2 * std::numbers::pi_v<float>;
constexpr float dt = 1.0F / Simulation::ticks_per_second;
constexpr float deg = tau / 360;
constexpr float sole_m = .067F;
constexpr float step_start = .54F;

V vec(world::Vec3 p) {
  return {p.x, p.y, p.z};
}
world::Vec3 point(V p) {
  return {p.GetX(), p.GetY(), p.GetZ()};
}
JointPose joint(V p, Q q) {
  return {point(p), {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
}
Q pitch(float angle) {
  return Q::sRotation(V::sAxisX(), angle);
}
Q yaw(float angle) {
  return Q::sRotation(V::sAxisZ(), angle);
}
float smooth(float t) {
  t = std::clamp(t, 0.0F, 1.0F);
  return t * t * (3 - 2 * t);
}

// Semi-implicit damped oscillator. Critical damping is 1. Substeps keep the
// upper end of the optional tuning range stable on the fixed 60 Hz clock.
struct Spring {
  float x{}, v{};
  void step(float target, float hz, float damping) {
    const float w = hz * tau;
    for (int i = 0; i < 2; ++i) {
      v += (w * w * (target - x) - 2 * damping * w * v) * (dt * .5F);
      x += v * (dt * .5F);
    }
    if (std::abs(v) < 1e-7F && std::abs(x - target) < 1e-7F) {
      v = 0;
      x = target;
    }
  }
};

struct Boot {
  V anchor{V::sZero()}, takeoff{V::sZero()}, ankle{V::sZero()};
  Q rotation{Q::sIdentity()};
  float lift{}, roll{}, weight{};
  bool swinging{};
  std::optional<SupportHit> surface;
};

float yz_length(V v) {
  return std::hypot(v.GetY(), v.GetZ());
}

// The knee has exactly one local DOF. Its two offset axles retain their
// signed X components. Solve the planar cosine law before aiming the hip.
float reach(V thigh, V shin) {
  return std::hypot(thigh.GetX() + shin.GetX(), yz_length(thigh) + yz_length(shin));
}

void solve(std::array<JointPose, Rig::count>& joints, std::size_t side, V hip, V thigh, V shin,
           const Boot& boot, Q heading) {
  const V target = boot.ankle - hip;
  const float a = yz_length(thigh), b = yz_length(shin), x = thigh.GetX() + shin.GetX();
  const float cosine = (target.LengthSq() - x * x - a * a - b * b) / (2 * a * b);
  const float rest = std::atan2(thigh.GetY() * shin.GetZ() - thigh.GetZ() * shin.GetY(),
                                thigh.GetY() * shin.GetY() + thigh.GetZ() * shin.GetZ());
  const auto bend = pitch(std::acos(std::clamp(cosine, -1.0F, 1.0F)) - rest);
  const auto upper = Q::sFromTo(heading * (thigh + bend * shin), target) * heading;
  const auto lower = upper * bend;
  const auto knee = hip + upper * thigh;
  joints[Rig::hip + side] = joint(hip, upper);
  joints[Rig::knee + side] = joint(knee, lower);
  joints[Rig::ankle + side] = joint(knee + lower * shin, boot.rotation);
}
} // namespace

struct RobotRun::Impl {
  std::unique_ptr<Simulation> sim;
  detail::Decks decks;
  RobotRig rig;
  Movement tuning;
  RobotPose pose;
  std::array<Boot, 2> boots;
  V velocity{V::sZero()};
  Spring pelvis, chest, antenna, look;
  bool jump_down{};

  [[nodiscard]] V bind(std::size_t j) const {
    return vec(rig.bind_m[j]);
  }
  [[nodiscard]] V local(std::size_t j) const {
    return bind(j) - bind(Rig::parent[j]);
  }

  [[nodiscard]] int plank_slot(const SupportHit& hit) const {
    if (!hit.terrain) {
      for (std::size_t i = 0; i < decks.size * decks.count; ++i) {
        if (hit.body.same_body(decks.contacts[i].body)) {
          return static_cast<int>(i);
        }
      }
    }
    return -1;
  }

  // Match the deflected geometry used by both vertex and shadow passes.
  void sag(SupportHit& hit) const {
    const int slot = plank_slot(hit);
    if (slot < 0) {
      return;
    }
    const auto index = static_cast<std::size_t>(slot);
    const auto& deck = decks.bridges[index / decks.count];
    for (const auto& beam : deck.colliders()) {
      if (beam.plank == index % decks.count) {
        const auto& box = beam.box;
        const auto axis = box.axis_x;
        const double u = ((hit.point_m.x - box.center_m.x) * axis.x +
                          (hit.point_m.y - box.center_m.y) * axis.y) /
                         box.half_extents_m.x;
        const auto bend = decks.poses[index].deflection_m;
        hit.point_m.z -= static_cast<float>(bend * (1 - u * u));
        const auto slope = 2 * u * bend / box.half_extents_m.x;
        hit.normal =
            point(V(-static_cast<float>(slope * axis.x), -static_cast<float>(slope * axis.y), 1)
                      .Normalized());
        break;
      }
    }
  }

  [[nodiscard]] std::optional<SupportHit> ground(V xy, bool loaded) const {
    const auto z = pose.body.position.z;
    auto hit = sim->support_below({xy.GetX(), xy.GetY(), z + .34F}, .82F);
    if (hit && loaded) {
      sag(*hit);
    }
    return hit;
  }

  // Probe the centre and the support polygon. At a riser, choose a real
  // supporting corner even when the centre lies over the expansion joint.
  void fit(Boot& boot, Q heading, bool loaded) const {
    const auto foot = boot.anchor + heading * V(0, -.046F, 0);
    auto centre = ground(foot, loaded);
    const V up = V::sAxisZ();
    const auto normal = centre && centre->normal.z > .6F ? vec(centre->normal) : up;
    boot.rotation = Q::sFromTo(up, normal) * heading * pitch(boot.roll);
    float base = pose.body.position.z + sole_m;
    boot.surface.reset();
    for (auto [x, y] : Rig::sole_rim_mm) {
      for (const float sign : {1.0F, -1.0F}) {
        const auto pad = boot.rotation * V(sign * x * .001F, y * .001F, -sole_m);
        const auto hit = ground(boot.anchor + pad, loaded);
        if (!hit || hit->normal.z < .5F) {
          continue;
        }
        const float support = hit->point_m.z - pad.GetZ();
        if (!boot.surface || support > base) {
          base = support;
          boot.surface = hit;
        }
      }
    }
    if (centre && boot.surface && centre->body.same_body(boot.surface->body) &&
        std::abs(boot.roll) < .01F) {
      boot.surface = std::move(centre);
    }
    if (!pose.grounded) {
      base = std::max(base, pose.body.position.z + sole_m);
    }
    boot.ankle = V(boot.anchor.GetX(), boot.anchor.GetY(), base + boot.lift);
  }

  void gait(std::size_t i, Q heading, float drive, float fast, float stride) {
    auto& boot = boots[i];
    const auto phase = std::fmod(pose.phase + .5F * static_cast<float>(i), 1.0F);
    const auto target =
        vec(pose.body.position) + heading * V(bind(Rig::ankle + i * Rig::mirror).GetX(), .004F, 0);
    const auto forward = velocity.NormalizedOr(heading * (-V::sAxisY()));
    const auto swing = std::clamp((phase - step_start) / (1 - step_start), 0.0F, 1.0F);
    boot.weight = 1;
    boot.lift = boot.roll = 0;
    if (!pose.grounded) {
      boot.anchor = target + forward * ((i == 0 ? .08F : -.08F) * drive);
      boot.lift = i == 0 ? .076F : .045F;
      boot.weight = 0;
      boot.swinging = true;
    } else if (drive < .035F || pose.body.tick == 0) {
      boot.anchor = target;
      boot.swinging = false;
    } else if (phase <= step_start) {
      if (boot.swinging) {
        boot.anchor = target + forward * (stride * (step_start - 2 * phase));
        pelvis.v -= .34F * drive;
        chest.v += .38F * drive;
        antenna.v -= 1.6F * drive;
      }
      boot.swinging = false;
      boot.roll =
          drive * (-.064F * (1 - smooth(phase / .1F)) + .17F * smooth((phase - .39F) / .15F));
      boot.weight =
          .04F + .96F * std::min(smooth(phase / .04F), smooth((step_start - phase) / .04F));
    } else {
      if (!boot.swinging) {
        boot.takeoff = boot.anchor;
      }
      boot.swinging = true;
      const auto goal = target + forward * (stride * (step_start + 2 * (1 - phase)));
      boot.anchor = boot.takeoff + (goal - boot.takeoff) * smooth(swing);
      const float arc = std::sin(swing * std::numbers::pi_v<float>);
      boot.lift = (.085F + .042F * fast) * arc * drive;
      boot.roll = drive * (.17F - .234F * smooth(swing) + .26F * std::sin(tau * swing));
      boot.weight = 0;
    }
    // A heading reversal may move the old plant outside the leg workspace.
    auto delta = boot.anchor - target;
    delta.SetZ(0);
    const float limit = .26F * drive;
    if (delta.Length() > limit) {
      boot.anchor = target + delta.Normalized() * limit;
    }
    fit(boot, heading, false);
    if (!boot.surface) {
      boot.weight = 0;
    }
  }

  Status transfer(double impulse) {
    for (auto& hit : std::span(decks.contacts).first(decks.size * decks.count)) {
      hit.impulse_ns = 0;
    }
    const float total = boots[0].weight + boots[1].weight;
    for (std::size_t i = 0; i < boots.size(); ++i) {
      const auto& boot = boots[i];
      auto& foot = pose.feet[i];
      foot = {};
      if (boot.weight <= 0 || !boot.surface) {
        continue;
      }
      const auto& support = *boot.surface;
      foot.planted = true;
      foot.terrain = support.terrain;
      foot.load = {support.point_m, impulse * boot.weight / total};
      foot.plank = plank_slot(support);
      if (foot.plank >= 0 && foot.load.impulse_ns > 0) {
        auto& hit = decks.contacts[static_cast<std::size_t>(foot.plank)];
        hit.impulse_ns += foot.load.impulse_ns;
        const float ratio = static_cast<float>(foot.load.impulse_ns / hit.impulse_ns);
        hit.point_m = point(vec(hit.point_m) + (vec(support.point_m) - vec(hit.point_m)) * ratio);
      }
    }
    if (decks.size > 0 && pose.body.tick != 0) {
      return decks.apply(*sim);
    }
    return {};
  }

  Status animate(double impulse, float gaze) {
    const Q heading = yaw(pose.yaw_rad);
    const float drive = smooth(pose.speed_m_s / tuning.walk_m_s);
    const float fast =
        smooth((pose.speed_m_s - tuning.walk_m_s) / (tuning.sprint_m_s - tuning.walk_m_s));
    const auto hz = std::lerp(tuning.walk_steps_hz, tuning.sprint_steps_hz, fast);
    const float stride = pose.speed_m_s / hz;
    pose.stride_m = stride;
    if (pose.grounded && pose.speed_m_s > .02F) {
      pose.phase = std::fmod(pose.phase + dt * .5F * hz * std::max(.32F, drive), 1.0F);
    }
    const float wave = std::cos(tau * pose.phase);
    const float breath = std::sin(static_cast<float>(pose.body.tick) * dt * 2.7F);
    for (std::size_t i = 0; i < boots.size(); ++i) {
      gait(i, heading, drive, fast, stride);
    }
    if (auto result = transfer(impulse); !result) {
      return result;
    }
    if (decks.size) {
      for (auto& boot : boots) {
        fit(boot, heading, true);
      }
    }
    pelvis.step(-.004F + .003F * breath - drive * (.026F + .037F * fast + .012F * wave * wave),
                5.4F, .67F);
    chest.step(std::lerp(tuning.walk_lean_deg, tuning.sprint_lean_deg, fast) * deg * drive +
                   .008F * breath,
               4, .72F);
    antenna.step(-chest.x * .52F + .024F * breath, tuning.antenna_hz, .21F);
    // Favour the direction of travel at speed while still following an
    // orbit at rest. The neck cannot spin through the shoulder pivots.
    const auto offset = std::clamp(std::remainder(gaze - pose.yaw_rad, tau), -1.08F, 1.08F);
    look.step(offset * (1 - .86F * drive), 3.2F, .85F);
    pose.head_rad = std::clamp(look.x, -1.09F, 1.09F);
    pose.lean_rad = chest.x;
    pose.antenna_rad = std::clamp(antenna.x, -.42F, .42F);

    const float sway = std::sin(tau * pose.phase) * drive;
    const auto hips = heading * Q::sRotation(V::sAxisY(), -.035F * sway);
    V base = vec(pose.body.position) + heading * V(.014F * sway, 0, pelvis.x);
    // Keep both link lengths exact. Lower the whole root only as far as
    // necessary when planting downhill or reaching over the deck edge.
    for (std::size_t i = 0; i < 2; ++i) {
      const auto side = i * Rig::mirror;
      const auto hip = base + local(Rig::pelvis) + hips * local(Rig::hip + side);
      const auto delta = hip - boots[i].ankle;
      const float length = reach(local(Rig::knee + side), local(Rig::ankle + side)) - .0002F;
      const float vertical = std::sqrt(std::max(
          .001F, length * length - delta.GetX() * delta.GetX() - delta.GetY() * delta.GetY()));
      base.SetZ(base.GetZ() - std::max(0.0F, delta.GetZ() - vertical));
    }
    auto& joints = pose.joints;
    joints[Rig::root] = joint(base, heading);
    const auto axle = base + local(Rig::pelvis);
    joints[Rig::pelvis] = joint(axle, hips);
    const auto trunk = axle + hips * local(Rig::chest);
    const auto torso = heading * yaw(-.082F * drive * wave) * pitch(chest.x);
    joints[Rig::chest] = joint(trunk, torso);
    const auto neck = trunk + torso * local(Rig::head);
    const auto gaze_q = torso * yaw(pose.head_rad) * pitch(-chest.x * .74F);
    joints[Rig::head] = joint(neck, gaze_q);
    joints[Rig::antenna] =
        joint(neck + gaze_q * local(Rig::antenna), gaze_q * pitch(pose.antenna_rad));
    pose.boom_rad = drive * wave * (.51F + .32F * fast);
    pose.elbow_rad = -drive * (.28F + .37F * fast + wave * (.23F + .18F * fast));
    for (std::size_t i = 0; i < 2; ++i) {
      const auto side = i * Rig::mirror;
      const float sign = i == 0 ? 1.0F : -1.0F;
      const auto mount = trunk + torso * local(Rig::mount + side);
      joints[Rig::mount + side] = joint(mount, torso);
      const auto shoulder = mount + torso * local(Rig::boom + side);
      const auto arm =
          torso * pitch(sign * pose.boom_rad) * Q::sRotation(V::sAxisY(), -sign * .10F * drive);
      joints[Rig::boom + side] = joint(shoulder, arm);
      const auto hinge = shoulder + arm * local(Rig::elbow + side);
      const auto cuff =
          arm * pitch(-drive * (.28F + .37F * fast + sign * wave * (.23F + .18F * fast)));
      joints[Rig::elbow + side] = joint(hinge, cuff);
      const auto palm = hinge + cuff * local(Rig::palm + side);
      joints[Rig::palm + side] = joint(palm, cuff);
      for (const auto jaw : {Rig::outer, Rig::inner}) {
        joints[jaw + side] = joint(palm + cuff * local(jaw + side), cuff);
      }
      solve(joints, side, axle + hips * local(Rig::hip + side), local(Rig::knee + side),
            local(Rig::ankle + side), boots[i], heading);
    }
    return {};
  }
};

RobotRun::RobotRun() noexcept = default;
RobotRun::~RobotRun() = default;
RobotRun::RobotRun(RobotRun&&) noexcept = default;
RobotRun& RobotRun::operator=(RobotRun&&) noexcept = default;

Status RobotRun::start(const world::Snapshot& snapshot, world::Vec3 spawn, const RobotRig& rig,
                       Movement movement, float yaw_rad, float timber_kg_m3) noexcept try {
  const auto within_body = [](world::Vec3 p) {
    return std::abs(p.x) <= 1 && std::abs(p.y) <= 1 && std::abs(p.z) <= 1;
  };
  if (!std::isfinite(yaw_rad) || !movement.valid() ||
      !std::ranges::all_of(rig.bind_m, within_body) || rig.bind_m[Rig::root] != world::Vec3{} ||
      !(timber_kg_m3 > 0 && timber_kg_m3 <= 20000)) {
    return {Error::initialization, "Invalid robot configuration"};
  }
  auto next = std::make_unique<Impl>();
  next->rig = rig;
  next->tuning = movement;
  for (const auto side : {std::size_t{}, Rig::mirror}) {
    if (yz_length(next->local(Rig::knee + side)) < .01F ||
        yz_length(next->local(Rig::ankle + side)) < .01F ||
        std::abs(rig.bind_m[Rig::ankle + side].z - sole_m) > .00001F) {
      return {Error::invalid_mesh, "Invalid rigid leg"};
    }
  }
  auto sim = Simulation::create(Simulation::Contacts::deck);
  if (!sim) {
    return sim.status;
  }
  next->sim = std::move(sim.value);
  std::array<BodyHandle, Simulation::terrain_capacity> ground;
  if (auto status = detail::build_scene(*next->sim, snapshot, timber_kg_m3, ground, &next->decks);
      !status) {
    return status;
  }
  const auto hit = next->sim->support_below({spawn.x, spawn.y, spawn.z + 2}, 64);
  if (!hit || hit->normal.z < .5F) {
    return {Error::invalid_mesh, "Robot needs a walkable spawn"};
  }
  if (auto status = next->sim->add_character(hit->point_m, mass_kg); !status) {
    return status;
  }
  next->pose.body.position = hit->point_m;
  next->pose.grounded = true;
  next->pose.yaw_rad = yaw_rad;
  if (auto status = next->animate(0, yaw_rad); !status) {
    return status;
  }
  state_ = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not start robot controller"};
}

Status RobotRun::step(RobotInput input) noexcept {
  if (!state_ || !std::isfinite(input.look_yaw_rad) ||
      !(std::abs(input.forward) <= 1 && std::abs(input.left) <= 1)) {
    return {Error::update, "Invalid robot input"};
  }
  auto& s = *state_;
  const auto& m = s.tuning;
  auto& pose = s.pose;
  const auto wish = yaw(input.look_yaw_rad) * V(input.left, -input.forward, 0);
  const auto target = wish.NormalizedOr(V::sZero()) * (input.sprint ? m.sprint_m_s : m.walk_m_s);
  const auto delta = target - s.velocity;
  const auto accel = dt * m.acceleration_m_s2 * (pose.grounded ? 1.0F : .23F);
  s.velocity += delta.NormalizedOr(V::sZero()) * std::min(delta.Length(), accel);
  const auto result =
      s.sim->drive_character(point(s.velocity), input.jump && !s.jump_down, s.decks.water);
  if (!result) {
    return result.status;
  }
  s.jump_down = input.jump;
  if (!pose.grounded && result.value.grounded) {
    s.pelvis.v -= 1.75F;
    s.chest.v += 2.4F;
    s.antenna.v -= 3.8F;
  }
  pose.body = result.value.body;
  pose.grounded = result.value.grounded;
  const auto speed = std::hypot(pose.body.velocity.x, pose.body.velocity.y);
  pose.speed_m_s = std::min(s.velocity.Length(), speed);
  if (s.velocity.Length() > .05F) {
    const auto direction = std::atan2(s.velocity.GetX(), -s.velocity.GetY());
    const auto turn = std::clamp(std::remainder(direction - pose.yaw_rad, tau), -.14F, .14F);
    pose.yaw_rad = std::remainder(pose.yaw_rad + turn, tau);
  }
  const auto previous = pose.joints;
  if (auto status = s.animate(result.value.impulse_ns, input.look_yaw_rad); !status) {
    return status;
  }
  if (auto* lake = s.decks.waves.get()) {
    for (const auto side : {std::size_t{}, Rig::mirror}) {
      const auto a = previous[Rig::ankle + side].position_m;
      const auto b = pose.joints[Rig::ankle + side].position_m;
      const auto surface = lake->sample({b.x, b.y});
      const double depth = surface.elevation_m - b.z + sole_m;
      if (surface.depth_m <= 0 || depth <= 0 || depth > .6) {
        continue;
      }
      const auto velocity = (vec(b) - vec(a)) / dt;
      const auto old = lake->sample({a.x, a.y});
      const bool entry = old.depth_m <= 0 || a.z - sole_m >= old.elevation_m;
      if (!lake->add_body_contact({{b.x, b.y},
                                   {velocity.GetX(), velocity.GetY()},
                                   .15,
                                   .036,
                                   mass_kg * .5,
                                   entry ? std::max(0.F, -velocity.GetZ()) : 0.F,
                                   {},
                                   dt,
                                   depth})) {
        return {Error::update, "Invalid boot contact"};
      }
    }
  }
  return s.decks.advance_water();
}

const nature::LakeWaveField* RobotRun::waves() const noexcept {
  return state_ ? state_->decks.waves.get() : nullptr;
}

const RobotPose& RobotRun::pose() const noexcept {
  static const RobotPose empty{};
  return state_ ? state_->pose : empty;
}

float RobotRun::sight_fraction(world::Vec3 eye_m) const noexcept {
  if (!state_) {
    return 0;
  }
  const auto chest = state_->pose.joints[Rig::chest].position_m;
  return state_->sim->sweep_sphere(chest, eye_m, clearance_m);
}

std::optional<float> RobotRun::sole_gap_mm(std::size_t foot) const noexcept {
  if (!state_ || foot >= state_->pose.feet.size()) {
    return {};
  }
  const auto& ankle = state_->pose.joints[Rig::ankle + foot * Rig::mirror];
  const auto r = ankle.rotation;
  const Q rotation(r.x, r.y, r.z, r.w);
  std::optional<float> gap;
  for (auto [x, y] : Rig::sole_rim_mm) {
    for (const float sign : {-1.0F, 1.0F}) {
      const auto p = vec(ankle.position_m) + rotation * V(sign * x * .001F, y * .001F, -sole_m);
      if (const auto hit = state_->ground(p, true); hit && hit->normal.z >= .5F) {
        const auto distance = (p.GetZ() - hit->point_m.z) * 1000;
        gap = std::min(distance, gap.value_or(distance));
      }
    }
  }
  return gap;
}

std::span<const PlankPose> RobotRun::planks() const noexcept {
  return state_ ? std::span(state_->decks.poses).first(state_->decks.size * detail::Decks::count)
                : std::span<const PlankPose>{};
}
} // namespace wind::sim
