#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <wind/sim/simulation.hpp>

namespace wind::sim::detail {

// Callbacks run inside the single-threaded solver, before the impulse is known.
// Record *which* top faces touched, including persisted contacts, once per pair.
// Only the post-solve momentum change supplies the impulse magnitude.
class Supports final : public JPH::ContactListener {
public:
  Supports(JPH::PhysicsSystem& system, JPH::BodyID sphere) : physics_(system), sphere_(sphere) {
    physics_.SetContactListener(this);
  }
  ~Supports() override {
    physics_.SetContactListener(nullptr);
  }
  void track(JPH::BodyID id, ContactImpulse& contact, bool terrain = false) {
    contact.impulse_ns = 0;
    contact.point_m = {};
    targets_[id.GetIndex()] = &contact;
    ground_[id.GetIndex()] = terrain;
  }
  void begin() {
    count_ = 0;
    initial_z_ = physics_.GetBodyInterface().GetLinearVelocity(sphere_).GetZ();
  }
  void finish(float dt_s) {
    if (!count_) {
      return;
    }
    const auto final_z = physics_.GetBodyInterface().GetLinearVelocity(sphere_).GetZ();
    // Linear damping is zero. Integral of the upward support reaction is
    // m * (v_after - v_before - g*dt). Never add a second weight term.
    const double impulse = std::max(0.0, static_cast<double>(final_z) - initial_z_ -
                                             physics_.GetGravity().GetZ() * dt_s) /
                           inverse_mass_;
    if (impulse == 0) {
      return;
    }
    const double share = impulse / static_cast<double>(count_);
    for (std::size_t i = 0; i < count_; ++i) {
      const auto& hit = contacts_[i];
      if (auto* target = targets_[hit.index]) {
        const auto mix = static_cast<float>(share / (target->impulse_ns + share));
        auto& p = target->point_m;
        p = {std::lerp(p.x, hit.point.GetX(), mix), std::lerp(p.y, hit.point.GetY(), mix),
             std::lerp(p.z, hit.point.GetZ(), mix)};
        target->impulse_ns += share;
      }
    }
  }

private:
  struct Face {
    std::uint32_t index;
    JPH::RVec3 point;
  };
  JPH::PhysicsSystem& physics_;
  const JPH::BodyID sphere_;
  std::array<ContactImpulse*, Simulation::body_capacity> targets_{};
  std::array<bool, Simulation::body_capacity> ground_{};
  std::array<Face, Simulation::body_capacity> contacts_;
  std::size_t count_{};
  float initial_z_{}, inverse_mass_{};

  void record(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold) {
    const bool first = a.GetID() == sphere_;
    if ((!first && b.GetID() != sphere_) || manifold.mRelativeContactPointsOn1.empty()) {
      return;
    }
    const float up = manifold.mWorldSpaceNormal.GetZ() * (first ? -1.0F : 1.0F);
    const auto index = (first ? b : a).GetID().GetIndex();
    if (up < (ground_[index] ? .75F : .90F)) {
      return;
    }
    for (std::size_t i = 0; i < count_; ++i) {
      if (contacts_[i].index == index) {
        return;
      }
    }
    inverse_mass_ = (first ? a : b).GetMotionProperties()->GetInverseMass();
    contacts_[count_++] = {index, first ? manifold.GetWorldSpaceContactPointOn2(0)
                                        : manifold.GetWorldSpaceContactPointOn1(0)};
  }

  void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& m,
                      JPH::ContactSettings&) override {
    record(a, b, m);
  }
  void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& m,
                          JPH::ContactSettings&) override {
    record(a, b, m);
  }
};

} // namespace wind::sim::detail
