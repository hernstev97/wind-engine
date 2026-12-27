#include "test.hpp"

// Jolt's platform macros must precede every other SDK header.
#include <Jolt/Jolt.h>

// The SDK is private to this CPU consumer. The assembly only publishes boxes and events.
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

namespace {

using namespace wind::placement;
using test::require;

JPH::Vec3 vector(wind::nature::Vec3 p) {
  return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
}

void support_test() {
  JPH::BroadPhaseLayerInterfaceTable layers(2, 2);
  layers.MapObjectToBroadPhaseLayer(1, JPH::BroadPhaseLayer(1));
  JPH::ObjectLayerPairFilterTable pairs(2);
  pairs.EnableCollision(0, 1);
  pairs.EnableCollision(1, 1);
  JPH::ObjectVsBroadPhaseLayerFilterTable filter(layers, 2, pairs, 2);
  JPH::PhysicsSystem physics;
  physics.Init(32, 0, 64, 64, layers, filter, pairs);
  physics.SetGravity({0, 0, -9.80665F});
  auto& bodies = physics.GetBodyInterface();
  const auto add_box = [&](const ColliderBox& box) {
    JPH::BoxShapeSettings settings(vector(box.half_extents_m), 0);
    settings.SetEmbedded();
    const auto shape = settings.Create();
    require(!shape.HasError(), "invalid box");
    const auto yaw = static_cast<float>(std::atan2(box.axis_x.y, box.axis_x.x));
    JPH::BodyCreationSettings body(shape.Get(), vector(box.center_m),
                                   JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), yaw),
                                   JPH::EMotionType::Static, 0);
    const auto id = bodies.CreateAndAddBody(body, JPH::EActivation::DontActivate);
    require(!id.IsInvalid(), "box creation failed");
    return id;
  };
  const auto remove = [&](JPH::BodyID id) {
    bodies.RemoveBody(id);
    bodies.DestroyBody(id);
  };
  const auto cast = [&](JPH::Vec3 center) {
    JPH::RayCastResult result;
    const JPH::RRayCast ray(center + JPH::Vec3::sAxisZ(), {0, 0, -2});
    const bool hit = physics.GetNarrowPhaseQuery().CastRay(ray, result);
    return hit ? result.mBodyID : JPH::BodyID{};
  };
  BridgeAssembly deck;
  test::checked(deck.reset({-1, 1, 0}, {-1, 3, 0}));
  const std::array banks{add_box(deck.abutments()[0]), add_box(deck.abutments()[1])};
  std::array<JPH::BodyID, 6> planks{};
  std::array<JPH::Vec3, 6> centers{};
  for (const auto& [id, box] : deck.colliders()) {
    planks[id] = add_box(box);
    centers[id] = vector(box.center_m);
    require(cast(centers[id]) == planks[id], "missing initial physical support");
  }
  const std::array load{MovingLoad{test::top(deck.colliders()[3].box), 250}};
  test::checked(deck.step(load));
  require(deck.events().size() == 1 && deck.events()[0].plank == 3, "unexpected fracture");
  for (const auto& event : deck.events()) {
    remove(planks[event.plank]);
  }
  require(cast(centers[3]).IsInvalid(), "released plank still supports a ray");
  for (const auto& collider : deck.colliders()) {
    const auto id = collider.plank;
    require(cast(centers[id]) == planks[id], "wrong static body removed");
  }

  const auto drop = [&](std::size_t id) {
    JPH::SphereShapeSettings sphere(0.05F);
    sphere.SetEmbedded();
    const auto shape = sphere.Create();
    require(!shape.HasError(), "invalid probe");
    JPH::BodyCreationSettings ball(shape.Get(), centers[id] + JPH::Vec3(0, 0, 0.3F),
                                   JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, 1);
    ball.mMotionQuality = JPH::EMotionQuality::LinearCast;
    const auto body = bodies.CreateAndAddBody(ball, JPH::EActivation::Activate);
    require(!body.IsInvalid(), "sphere creation failed");
    return body;
  };
  const auto falling = drop(3);
  const auto resting = drop(4);
  JPH::JobSystemSingleThreaded jobs(JPH::cMaxPhysicsJobs);
  JPH::TempAllocatorImpl scratch(std::size_t{4} * 1024 * 1024);
  for (int tick = 0; tick < 60; ++tick) {
    require(physics.Update(1.0F / 60, 1, &scratch, &jobs) == JPH::EPhysicsUpdateError::None,
            "physics step failed");
  }
  const auto below = bodies.GetPosition(falling).GetZ();
  const auto above = bodies.GetPosition(resting).GetZ();
  require(below < -4 && above > 0.26F && above < 0.30F,
          "physical support did not match active boxes");
  std::cout << "Jolt support 6 -> 5, tick=1 plank=3 released, after 60 ticks gap_sphere_z_m="
            << below << " supported_sphere_z_m=" << above << '\n';
  remove(falling);
  remove(resting);
  for (const auto& collider : deck.colliders()) {
    remove(planks[collider.plank]);
  }
  for (const auto& bank : banks) {
    remove(bank);
  }
  require(physics.GetNumBodies() == 0, "body leak");
}

} // namespace

int main() {
  JPH::RegisterDefaultAllocator();
  JPH::Factory factory;
  JPH::Factory::sInstance = &factory;
  JPH::RegisterTypes();
  support_test();
  JPH::UnregisterTypes();
  JPH::Factory::sInstance = nullptr;
}
