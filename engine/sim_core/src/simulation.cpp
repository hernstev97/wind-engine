#include "wind/sim/simulation.hpp"

// Jolt requires the umbrella header before all other SDK headers.
#include <Jolt/Jolt.h>

// Contact extraction uses the same SDK configuration.
#include "supports.hpp"

// CPU rigid body support only.
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory_resource>
#include <new>
#include <optional>
#include <utility>
#include <wind/nature/lake_wave_field.hpp>

namespace wind::sim {
namespace {

constexpr JPH::ObjectLayer fixed = 0;
constexpr JPH::ObjectLayer moving = 1;
constexpr Status stale{Error::stale_handle, "Unknown, foreign or released body"};
constexpr Status failed{Error::update, "Contact capacity exceeded. Discard this simulation"};

void trace(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  std::vfprintf(stderr, format, args);
  va_end(args);
  std::fputc('\n', stderr);
}

// Jolt's broad phase allocates temporary node and center arrays outside TempAllocator.
// Keep the hooks constant process-wide. Only the current update uses its simulation's
// pool. Every block remembers its owner, so release never depends on thread context.
struct alignas(JPH_DEFAULT_ALLOCATE_ALIGNMENT) Block {
  std::pmr::memory_resource* owner;
  std::size_t bytes;
};

thread_local auto* resource = std::pmr::new_delete_resource();

struct UsePool {
  explicit UsePool(std::pmr::memory_resource& pool) : previous(std::exchange(resource, &pool)) {}
  ~UsePool() {
    resource = previous;
  }
  std::pmr::memory_resource* previous;
};

void* allocate(std::size_t size) {
  if (size > std::numeric_limits<std::size_t>::max() - sizeof(Block)) {
    throw std::bad_alloc();
  }
  const auto bytes = sizeof(Block) + size;
  auto* block = static_cast<Block*>(resource->allocate(bytes, alignof(Block)));
  return std::construct_at(block, Block{resource, bytes}) + 1;
}

void release(void* data) {
  if (data != nullptr) {
    auto* block = static_cast<Block*>(data) - 1;
    block->owner->deallocate(block, block->bytes, alignof(Block));
  }
}

void* reallocate(void* data, std::size_t old_size, std::size_t size) {
  auto* replacement = allocate(size);
  if (data != nullptr) {
    std::memcpy(replacement, data, std::min(old_size, size));
    release(data);
  }
  return replacement;
}

// Jolt requires one process-wide type registry. No world or physics state lives here.
struct Registry {
  JPH::Factory factory;
  Registry() {
    JPH::RegisterDefaultAllocator();
    JPH::Allocate = allocate;
    JPH::Reallocate = reallocate;
    JPH::Free = release;
    JPH::Trace = trace;
    JPH::Factory::sInstance = &factory;
    JPH::RegisterTypes();
  }
  ~Registry() {
    JPH::UnregisterTypes();
    JPH::Factory::sInstance = nullptr;
  }
};

struct Layers {
  JPH::BroadPhaseLayerInterfaceTable map{2, 2};
  JPH::ObjectLayerPairFilterTable pairs{2};
  Layers() {
    map.MapObjectToBroadPhaseLayer(fixed, JPH::BroadPhaseLayer(0));
    map.MapObjectToBroadPhaseLayer(moving, JPH::BroadPhaseLayer(1));
    pairs.EnableCollision(moving, fixed);
    pairs.EnableCollision(moving, moving);
  }
};

// Keep coordinates within the representable range of the mesh BVH's half-float bounds.
bool valid(world::Vec3 p) {
  return std::abs(p.x) <= 65504.0F && std::abs(p.y) <= 65504.0F && std::abs(p.z) <= 65504.0F;
}

world::Vec3 vector(JPH::Vec3Arg p) {
  return {p.GetX(), p.GetY(), p.GetZ()};
}
JPH::Vec3 physical(world::Vec3 p) {
  return {p.x, p.y, p.z};
}

} // namespace

// A weak reference to the exact allocation prevents stale aliases even when the
// underlying 8-bit body sequence number wraps or another simulation reuses a slot.
struct BodyHandle::Generation {
  JPH::BodyID id;
  std::optional<std::uint32_t> chunk_id;
  bool releasable{}, sphere{}, wet{};
  std::optional<world::Vec3> previous;
};

struct Simulation::Impl final : Simulation {
  // Reserve every possible pair, plus a sweep per body. Jolt 5.7 reduces a pair
  // to at most 32 manifolds. Only mesh contacts can exceed one for our shapes.
  // This bound matters because an exhausted contact cache asserts in Debug.
  static constexpr auto pairs = body_capacity * (body_capacity - 1U) / 2U + body_capacity;
  static constexpr auto contacts = pairs + 31U * body_capacity * terrain_capacity;
  static_assert(pairs <= JPH::PhysicsSystem::cMaxBodyPairsLimit);
  static_assert(contacts <= JPH::PhysicsSystem::cMaxContactConstraintsLimit);
  static constexpr auto constraint_bytes =
      std::size_t{contacts} *
      (JPH::ContactConstraintManager::cMaxConstraintSize + sizeof(std::uint32_t));

  // The broad phase requests several sizes of temporary node and centre
  // arrays even on the first update. Back the pool with storage owned by
  // this simulation, alive through destruction of every Jolt object.
  std::array<std::byte, std::size_t{body_capacity} * 256> pool_storage;
  std::pmr::monotonic_buffer_resource pool_arena{pool_storage.data(), pool_storage.size()};
  std::pmr::unsynchronized_pool_resource pool{
      std::pmr::pool_options{4, body_capacity * sizeof(JPH::Vec3) + sizeof(Block)}, &pool_arena};
  Layers layers;
  JPH::ObjectVsBroadPhaseLayerFilterTable broad_filter{layers.map, 2, layers.pairs, 2};
  JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
  JPH::TempAllocatorImpl scratch{constraint_bytes + std::size_t{4} * 1024U * 1024U};
  JPH::PhysicsSystem physics;
  std::unique_ptr<JPH::CharacterVirtual> character;
  std::array<std::shared_ptr<BodyHandle::Generation>, body_capacity> bodies;
  std::uint64_t tick{};
  bool invalid{};

  int collision_steps{1};

  explicit Impl(Contacts mode) {
    physics.Init(body_capacity, 0, pairs, contacts, layers.map, broad_filter, layers.pairs);
    physics.SetGravity(
        {0, 0, mode == Contacts::deck ? -static_cast<float>(nature::gravity_m_s2) : -9.81F});
    auto settings = physics.GetPhysicsSettings();
    // At 0.5 m radius, sweep as soon as one tick traverses the 2 cm contact margin.
    settings.mLinearCastThreshold = 0.04F;
    settings.mPenetrationSlop = 0.002F;
    if (mode != Contacts::standard) {
      collision_steps = 4;
      // The usual 20 mm speculative margin admits false contacts several
      // triangles ahead. Keep both that margin and CCD slop below 5 mm.
      settings.mSpeculativeContactDistance = .003F;
      settings.mPenetrationSlop = .0005F;
    }
    physics.SetPhysicsSettings(settings);
    // JobSystemSingleThreaded lazily allocates its entire fixed job page
    // on first use. Reserve it at setup without advancing the simulation.
    jobs.CreateJob("Reserve solver jobs", JPH::Color::sBlue, [] {});
  }

  ~Impl() override {
    character.reset();
    for (const auto& body : bodies) {
      if (body) {
        destroy(body->id);
      }
    }
  }

  [[nodiscard]] JPH::BodyID resolve(const BodyHandle& handle) const noexcept {
    const auto body = handle.generation_.lock();
    if (!body || bodies[body->id.GetIndex()] != body) {
      return {};
    }
    return body->id;
  }

  void destroy(JPH::BodyID id) {
    auto& api = physics.GetBodyInterface();
    api.RemoveBody(id);
    api.DestroyBody(id);
    bodies[id.GetIndex()].reset();
  }

  [[nodiscard]] Result<BodyHandle> add(const JPH::BodyCreationSettings& settings,
                                       JPH::EActivation activation,
                                       std::optional<std::uint32_t> chunk_id = {}) {
    auto body = std::make_shared<BodyHandle::Generation>();
    body->chunk_id = chunk_id;
    body->releasable = settings.mAllowDynamicOrKinematic;
    body->sphere = settings.GetShape()->GetSubType() == JPH::EShapeSubType::Sphere;
    body->id = physics.GetBodyInterface().CreateAndAddBody(settings, activation);
    if (body->id.IsInvalid()) {
      return {{}, {Error::capacity, "Rigid body capacity exhausted"}};
    }
    bodies[body->id.GetIndex()] = body;
    BodyHandle handle;
    handle.generation_ = body;
    return {handle};
  }

  [[nodiscard]] Result<BodyHandle>
  add_terrain(const world::TerrainChunkMesh& mesh) noexcept override {
    return install_terrain(mesh, nullptr);
  }

  [[nodiscard]] Status replace_terrain(const BodyHandle& handle,
                                       const world::TerrainChunkMesh& mesh) noexcept override {
    return install_terrain(mesh, &handle).status;
  }

  void wake_neighbors(JPH::BodyID id) {
    auto& api = physics.GetBodyInterface();
    auto bounds = api.GetTransformedShape(id).GetWorldSpaceBounds();
    bounds.ExpandBy(
        JPH::Vec3::sReplicate(physics.GetPhysicsSettings().mSpeculativeContactDistance));
    // Query first, then acquire body write locks. The broad phase visits each
    // body at most once and cannot contain more than the configured capacity.
    struct Neighbors final : JPH::CollideShapeBodyCollector {
      std::array<JPH::BodyID, body_capacity> ids;
      std::size_t count{};
      void AddHit(const JPH::BodyID& hit) override {
        ids.at(count++) = hit;
      }
    } neighbors;
    physics.GetBroadPhaseQuery().CollideAABox(bounds, neighbors, {},
                                              JPH::SpecifiedObjectLayerFilter{moving});
    if (neighbors.count != 0) {
      api.ActivateBodies(neighbors.ids.data(), static_cast<int>(neighbors.count));
    }
  }

  [[nodiscard]] Result<BodyHandle> install_terrain(const world::TerrainChunkMesh& mesh,
                                                   const BodyHandle* existing) noexcept try {
    if (invalid) {
      return {{}, failed};
    }
    const auto id = existing ? resolve(*existing) : JPH::BodyID{};
    if (existing && id.IsInvalid()) {
      return {{}, stale};
    }
    if (existing && bodies[id.GetIndex()]->chunk_id != mesh.id) {
      return {{}, {Error::invalid_mesh, "Replacement requires the same terrain chunk"}};
    }
    std::uint32_t chunks = 0;
    for (const auto& body : bodies) {
      if (body && body->chunk_id) {
        if (!existing && *body->chunk_id == mesh.id) {
          return {{}, {Error::invalid_mesh, "Terrain chunk is already registered"}};
        }
        ++chunks;
      }
    }
    if (!existing && chunks == terrain_capacity) {
      return {{}, {Error::capacity, "Terrain chunk capacity exhausted"}};
    }
    if (mesh.triangles.empty() || mesh.triangles.size() > std::numeric_limits<int>::max() ||
        mesh.positions.size() != mesh.normals.size() ||
        mesh.positions.size() > std::numeric_limits<std::uint32_t>::max()) {
      return {{}, {Error::invalid_mesh, "Invalid terrain vertex, normal or triangle counts"}};
    }
    JPH::VertexList vertices;
    vertices.reserve(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
      const auto p = mesh.positions[i];
      const auto n = mesh.normals[i];
      if (!valid(p) || !valid(n) || n == world::Vec3{}) {
        return {{}, {Error::invalid_mesh, "Invalid terrain position or normal"}};
      }
      vertices.emplace_back(p.x, p.y, p.z);
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(mesh.triangles.size());
    for (const auto& triangle : mesh.triangles) {
      const auto [a, b, c] = triangle.indices;
      if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
        return {{}, {Error::invalid_mesh, "Triangle index outside vertex array"}};
      }
      // Preserve the full authored material ID independently of Jolt's compact material table.
      triangles.emplace_back(a, b, c, 0U, triangle.material_id);
    }
    JPH::MeshShapeSettings geometry{std::move(vertices), std::move(triangles)};
    geometry.SetEmbedded();
    geometry.mPerTriangleUserData = true;
    if (geometry.mIndexedTriangles.size() != mesh.triangles.size()) {
      return {{}, {Error::invalid_mesh, "Duplicate or degenerate terrain triangles"}};
    }
    const auto shape = geometry.Create();
    if (shape.HasError()) {
      return {{}, {Error::invalid_mesh, "Failed to construct terrain shape"}};
    }
    if (existing) {
      wake_neighbors(id);
      physics.GetBodyInterface().SetShape(id, shape.Get(), false, JPH::EActivation::DontActivate);
      wake_neighbors(id);
      return {*existing};
    }
    JPH::BodyCreationSettings settings{shape.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                       JPH::EMotionType::Static, fixed};
    settings.mUserData = mesh.id;
    return add(settings, JPH::EActivation::DontActivate, mesh.id);
  } catch (...) {
    return {{}, {Error::initialization, "Failed to allocate terrain collider"}};
  }

  [[nodiscard]] Result<BodyHandle> add_sphere(world::Vec3 center, float radius_m,
                                              Launch launch) noexcept override try {
    if (invalid) {
      return {{}, failed};
    }
    if (!valid(center) || !std::isfinite(radius_m) || radius_m < 0.01F || radius_m > 65504.0F ||
        !valid(launch.velocity_m_s) ||
        !(launch.mass_kg == 0 || (launch.mass_kg >= .001F && launch.mass_kg <= 1e6F))) {
      return {{}, {Error::invalid_sphere, "Invalid sphere center or radius"}};
    }
    JPH::SphereShapeSettings sphere{radius_m};
    sphere.SetEmbedded();
    const auto shape = sphere.Create();
    if (shape.HasError()) {
      return {{}, {Error::invalid_sphere, "Failed to construct sphere shape"}};
    }
    JPH::BodyCreationSettings settings{shape.Get(),
                                       {center.x, center.y, center.z},
                                       JPH::Quat::sIdentity(),
                                       JPH::EMotionType::Dynamic,
                                       moving};
    settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
    settings.mLinearDamping = 0.0F;
    settings.mLinearVelocity = physical(launch.velocity_m_s);
    if (launch.mass_kg > 0) {
      settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
      settings.mMassPropertiesOverride.mMass = launch.mass_kg;
    }
    return add(settings, JPH::EActivation::Activate);
  } catch (...) {
    return {{}, {Error::initialization, "Failed to allocate sphere"}};
  }

  [[nodiscard]] Result<BodyHandle> add_hull(std::span<const world::Vec3> points) noexcept override
      try {
    if (invalid) {
      return {{}, failed};
    }
    if (points.size() < 4 || points.size() > 256 || !std::ranges::all_of(points, valid)) {
      return {{}, {Error::invalid_mesh, "Invalid convex hull points"}};
    }
    std::array<JPH::Vec3, 256> vertices;
    std::ranges::transform(points, vertices.begin(), physical);
    JPH::ConvexHullShapeSettings hull(vertices.data(), static_cast<int>(points.size()), 0);
    hull.SetEmbedded();
    const auto shape = hull.Create();
    if (shape.HasError()) {
      return {{}, {Error::invalid_mesh, "Could not build convex hull"}};
    }
    return add(
        {shape.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, fixed},
        JPH::EActivation::DontActivate);
  } catch (...) {
    return {{}, {Error::initialization, "Failed to allocate convex hull"}};
  }

  [[nodiscard]] Result<BodyHandle> add_box(Box box) noexcept override try {
    if (invalid) {
      return {{}, failed};
    }
    if (!valid(box.center_m) || !valid(box.half_m) || !std::isfinite(box.yaw_rad) ||
        !(box.density_kg_m3 >= 1 && box.density_kg_m3 <= 20000) ||
        std::min({box.half_m.x, box.half_m.y, box.half_m.z}) <= .0001F) {
      return {{}, {Error::invalid_mesh, "Invalid support box"}};
    }
    JPH::BoxShapeSettings plank(physical(box.half_m), 0);
    plank.mDensity = box.density_kg_m3;
    plank.SetEmbedded();
    const auto shape = plank.Create();
    if (shape.HasError()) {
      return {{}, {Error::invalid_mesh, "Could not build support box"}};
    }
    // Reserve motion properties and the movable broad-phase layer at
    // construction. Switching to Dynamic then keeps the ID and allocates nothing.
    JPH::BodyCreationSettings settings(shape.Get(), physical(box.center_m),
                                       JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), box.yaw_rad),
                                       JPH::EMotionType::Static, box.releasable ? moving : fixed);
    settings.mAllowDynamicOrKinematic = box.releasable;
    settings.mLinearDamping = 0;
    return add(settings, JPH::EActivation::DontActivate);
  } catch (...) {
    return {{}, {Error::initialization, "Failed to allocate support"}};
  }

  [[nodiscard]] Status add_character(world::Vec3 base_m, float mass_kg) noexcept override try {
    if (invalid || character || !valid(base_m) || !(mass_kg >= 1 && mass_kg <= 1000) ||
        physics.GetNumBodies() >= body_capacity) {
      return {Error::initialization, "Invalid character or no free body slot"};
    }
    constexpr float radius_m = .188F, half_m = .265F;
    JPH::CapsuleShapeSettings capsule(half_m, radius_m);
    capsule.SetEmbedded();
    JPH::RotatedTranslatedShapeSettings upright(
        {0, 0, half_m + radius_m},
        JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::DegreesToRadians(90)), &capsule);
    upright.SetEmbedded();
    const auto shape = upright.Create();
    if (shape.HasError()) {
      return {Error::initialization, "Invalid capsule"};
    }
    JPH::CharacterVirtualSettings settings;
    settings.mUp = JPH::Vec3::sAxisZ();
    settings.mSupportingVolume = {settings.mUp, -radius_m};
    settings.mShape = settings.mInnerBodyShape = shape.Get();
    settings.mInnerBodyLayer = moving;
    settings.mMass = mass_kg;
    settings.mCharacterPadding = .003F;
    settings.mPredictiveContactDistance = .023F;
    settings.mEnhancedInternalEdgeRemoval = true;
    // A sphere on a slope touches away from the vertical centre line.
    // Start tangent to the plane instead of depenetrating downhill.
    if (const auto floor = support_below({base_m.x, base_m.y, base_m.z + .1F}, .2F);
        floor && floor->normal.z > .5F) {
      base_m.z += (radius_m + settings.mCharacterPadding) * (1 / floor->normal.z - 1);
    }
    character = std::make_unique<JPH::CharacterVirtual>(&settings, physical(base_m),
                                                        JPH::Quat::sIdentity(), &physics);
    if (character->GetInnerBodyID().IsInvalid()) {
      character.reset();
      return {Error::capacity, "Could not install character body"};
    }
    character->RefreshContacts({}, {}, {}, {}, scratch);
    return {};
  } catch (...) {
    character.reset();
    return {Error::initialization, "Could not allocate character"};
  }

  [[nodiscard]] std::optional<SupportHit> support_below(world::Vec3 from,
                                                        float range) const noexcept override {
    if (invalid || !valid(from) || !(range > 0 && range <= 65504)) {
      return {};
    }
    JPH::RRayCast ray(physical(from), {0, 0, -range});
    JPH::RayCastResult hit;
    const JPH::IgnoreSingleBodyFilter skip(character ? character->GetInnerBodyID() : JPH::BodyID{});
    if (!physics.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, skip)) {
      return {};
    }
    const JPH::BodyLockRead lock(physics.GetBodyLockInterface(), hit.mBodyID);
    if (!lock.Succeeded() || !lock.GetBody().IsStatic()) {
      return {};
    }
    const auto p = ray.GetPointOnRay(hit.mFraction);
    const auto n = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, p);
    const auto& body = bodies[hit.mBodyID.GetIndex()];
    BodyHandle handle;
    handle.generation_ = body;
    return SupportHit{vector(p), vector(n), handle, body->chunk_id.has_value()};
  }

  [[nodiscard]] float sweep_sphere(world::Vec3 from, world::Vec3 to,
                                   float radius) const noexcept override {
    if (invalid || !valid(from) || !valid(to) || !(radius >= .01F && radius <= 32)) {
      return 0;
    }
    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    const auto cast = JPH::RShapeCast::sFromWorldTransform(
        &sphere, JPH::Vec3::sReplicate(1), JPH::RMat44::sTranslation(physical(from)),
        physical(to) - physical(from));
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
    const JPH::IgnoreSingleBodyFilter skip(character ? character->GetInnerBodyID() : JPH::BodyID{});
    physics.GetNarrowPhaseQuery().CastShape(cast, {}, physical(from), hit, {}, {}, skip);
    return hit.HadHit() ? std::clamp(hit.mHit.mFraction, 0.0F, 1.0F) : 1.0F;
  }

  [[nodiscard]] Result<CharacterStep>
  drive_character(world::Vec3 horizontal, bool jump,
                  std::span<const WaterPlane> water) noexcept override try {
    if (!character || !valid(horizontal) || horizontal.z != 0 || invalid) {
      return {{}, {Error::update, "Invalid character step"}};
    }
    const UsePool scope(pool);
    constexpr float dt = 1.0F / ticks_per_second;
    const auto gravity = physics.GetGravity();
    auto& actor = *character;
    const auto was = actor.GetPosition();
    const bool supported = actor.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    const bool launch = jump && supported;
    // Keep the intended horizontal distance on inclines. Gravity acts once per tick.
    const auto n = actor.GetGroundNormal();
    auto velocity = physical(horizontal);
    const float fall = supported ? 0.0F : actor.GetLinearVelocity().GetZ();
    const float climb = supported && n.GetZ() > .5F ? -n.Dot(velocity) / n.GetZ() : 0;
    if (supported && !launch) {
      // Static friction cancels the downhill component of gravity. Keep
      // the normal component so that Jolt still solves the support.
      velocity.SetZ(climb);
      velocity += n * (gravity.Dot(n) * dt);
    } else {
      // Midpoint velocity integrates the first free-flight interval.
      velocity.SetZ(launch ? 2.45F + gravity.GetZ() * dt * .5F : fall + gravity.GetZ() * dt);
    }
    actor.SetLinearVelocity(velocity);
    JPH::CharacterVirtual::ExtendedUpdateSettings stairs;
    stairs.mStickToFloorStepDown = {0, 0, launch ? 0.0F : -.15F};
    stairs.mWalkStairsStepUp = {0, 0, .15F};
    stairs.mWalkStairsMinStepForward = .012F;
    actor.ExtendedUpdate(dt, gravity, stairs, {}, {}, {}, {}, scratch);
    // ExtendedUpdate skips its downward sweep on an upward edge exit.
    // A convex joint between two boards can lift the capsule a few mm.
    // Reacquire support only through a real sweep, never during a jump.
    if (supported && !launch && !actor.IsSupported() && actor.GetPosition().GetZ() > was.GetZ()) {
      actor.StickToFloor({0, 0, -.015F}, {}, {}, {}, {}, scratch);
    }
    if (!water.empty()) {
      for (const auto& board : bodies) {
        if (board && board->releasable && !buoyancy(board->id, water, dt)) {
          invalid = true;
          return {{}, failed};
        }
      }
    }
    if (auto result = step(); !result) {
      return {{}, result};
    }
    const auto at = actor.GetPosition();
    const bool grounded =
        !launch && actor.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
    // The virtual character cancels the falling momentum on landing. Route
    // this reaction and the supported weight to the planted feet exactly once.
    const double impulse =
        grounded ? actor.GetMass() * (std::max(0.0F, -fall) - gravity.GetZ() * dt) : 0;
    return {{{vector(at), vector((at - was) / dt), tick, true}, impulse, grounded}};
  } catch (...) {
    invalid = true;
    return {{}, failed};
  }

  [[nodiscard]] Status release_box(const SupportContact& contact) noexcept override try {
    if (invalid) {
      return failed;
    }
    const auto id = resolve(contact.body);
    if (id.IsInvalid()) {
      return stale;
    }
    auto& api = physics.GetBodyInterface();
    if (!bodies[id.GetIndex()]->releasable || api.GetMotionType(id) != JPH::EMotionType::Static ||
        !valid(contact.point_m) || !(contact.impulse_ns > 0 && contact.impulse_ns <= 1e9)) {
      return {Error::invalid_mesh, "Expected an intact releasable support and finite impulse"};
    }
    api.SetMotionType(id, JPH::EMotionType::Dynamic, JPH::EActivation::Activate);
    api.AddImpulse(id, {0, 0, -static_cast<float>(contact.impulse_ns)}, physical(contact.point_m));
    return {};
  } catch (...) {
    invalid = true;
    return failed;
  }

  [[nodiscard]] Status remove(const BodyHandle& handle) noexcept override try {
    if (invalid) {
      return failed;
    }
    const auto id = resolve(handle);
    if (id.IsInvalid()) {
      return stale;
    }
    // Sleeping neighbors must fall if an edit removes their support.
    wake_neighbors(id);
    destroy(id);
    return {};
  } catch (...) {
    return {Error::capacity, "Could not wake neighboring bodies"};
  }

  [[nodiscard]] Result<BodyState> sample(const BodyHandle& handle) const noexcept override {
    if (invalid) {
      return {{}, failed};
    }
    const auto id = resolve(handle);
    if (id.IsInvalid()) {
      return {{}, stale};
    }
    const auto& api = physics.GetBodyInterface();
    return {
        {vector(api.GetPosition(id)), vector(api.GetLinearVelocity(id)), tick, api.IsActive(id)}};
  }

  [[nodiscard]] Result<Rotation> rotation(const BodyHandle& handle) const noexcept override {
    if (invalid) {
      return {{}, failed};
    }
    const auto id = resolve(handle);
    if (id.IsInvalid()) {
      return {{}, stale};
    }
    const auto q = physics.GetBodyInterface().GetRotation(id);
    return {{q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
  }

  [[nodiscard]] Result<world::Vec3>
  angular_velocity(const BodyHandle& handle) const noexcept override {
    if (invalid) {
      return {{}, failed};
    }
    const auto id = resolve(handle);
    if (id.IsInvalid()) {
      return {{}, stale};
    }
    return {vector(physics.GetBodyInterface().GetAngularVelocity(id))};
  }

  [[nodiscard]] Result<bool> in_contact(const BodyHandle& first,
                                        const BodyHandle& second) const noexcept override {
    if (invalid) {
      return {false, failed};
    }
    const auto a = resolve(first);
    const auto b = resolve(second);
    if (a.IsInvalid() || b.IsInvalid()) {
      return {false, stale};
    }
    return {a != b && physics.WereBodiesInContact(a, b)};
  }

  [[nodiscard]] Status step() noexcept override try {
    const UsePool scope(pool);
    if (invalid || physics.Update(1.0F / ticks_per_second, collision_steps, &scratch, &jobs) !=
                       JPH::EPhysicsUpdateError::None) {
      invalid = true;
      return failed;
    }
    ++tick;
    return {};
  } catch (...) {
    invalid = true;
    return {Error::update, "Physics update failed. Discard this simulation"};
  }

  bool buoyancy(JPH::BodyID id, std::span<const WaterPlane> water, float dt_s) {
    JPH::BodyLockWrite lock(physics.GetBodyLockInterface(), id);
    auto& body = lock.GetBody();
    if (!body.IsDynamic()) {
      return true;
    }
    // Clip the actual oriented shape at the highest lake plane under its centre.
    // The dry bank is already a solid collider. The disk bounds the water laterally.
    const auto p = body.GetCenterOfMassPosition();
    const WaterPlane* surface = nullptr;
    for (const auto& lake : water) {
      const auto dx = p.GetX() - lake.center_m.x;
      const auto dy = p.GetY() - lake.center_m.y;
      if (dx * dx + dy * dy < lake.radius_m * lake.radius_m &&
          (!surface || lake.center_m.z > surface->center_m.z)) {
        surface = &lake;
      }
    }
    auto& history = *bodies[id.GetIndex()];
    const auto old = history.previous.value_or(vector(p));
    history.previous = vector(p);
    const bool was_wet = std::exchange(history.wet, false);
    if (!surface) {
      return true;
    }
    auto sample = surface->field ? surface->field->sample({p.GetX(), p.GetY()})
                                 : nature::WaterSample{{}, surface->center_m.z, 1};
    float closest = .15F * .15F;
    for (const auto& cell : surface->observations) {
      const auto dx = p.GetX() - cell.position_m.x, dy = p.GetY() - cell.position_m.y;
      if (dx * dx + dy * dy < closest && valid(cell.velocity_m_s) && valid(cell.position_m) &&
          cell.depth_m >= 0 && cell.depth_m <= 1000) {
        closest = dx * dx + dy * dy;
        sample = {{cell.velocity_m_s.x, cell.velocity_m_s.y}, cell.position_m.z, cell.depth_m};
      }
    }
    const auto level = static_cast<float>(sample.elevation_m);
    const auto immersion = level - body.GetWorldSpaceBounds().mMin.GetZ();
    if (sample.depth_m <= 0 || immersion <= 0) {
      return true;
    }
    history.wet = true;
    const JPH::Vec3 flow{static_cast<float>(sample.flow_m_s.x),
                         static_cast<float>(sample.flow_m_s.y), 0};
    if (!body.IsActive()) {
      if (flow.LengthSq() < 1e-4F) {
        return true;
      }
      physics.GetBodyInterfaceNoLock().ActivateBody(id);
    }
    const auto before = body.GetLinearVelocity();
    const float mass = 1.F / body.GetMotionProperties()->GetInverseMass();
    const float ratio = 1000.F * body.GetShape()->GetVolume() / mass;
    const bool sphere = body.GetShape()->GetSubType() == JPH::EShapeSubType::Sphere;
    body.ApplyBuoyancyImpulse({p.GetX(), p.GetY(), level}, JPH::Vec3::sAxisZ(), ratio,
                              sphere ? .47F : 1.1F, 1.F, flow, physics.GetGravity(), dt_s);
    if (!surface->field) {
      return true;
    }
    const auto reaction = (before - body.GetLinearVelocity()) * mass;
    const auto size = body.GetShape()->GetLocalBounds().GetSize();
    const auto area = size.GetX() * size.GetY() * (sphere ? .785398F : 1.F);
    const double radius = .5 * std::min(size.GetX(), size.GetY());
    const auto velocity = (p - physical(old)) / dt_s;
    const nature::BodyContact contact{{p.GetX(), p.GetY()},
                                      {velocity.GetX(), velocity.GetY()},
                                      radius,
                                      area,
                                      mass,
                                      was_wet ? 0 : std::max(0.F, -before.GetZ()),
                                      {reaction.GetX(), reaction.GetY()},
                                      dt_s,
                                      std::max(0., immersion - 2 * radius)};
    return static_cast<bool>(surface->field->add_body_contact(contact));
  }

  [[nodiscard]] Status step(const BodyHandle& sphere, std::span<SupportContact> supports,
                            std::span<const WaterPlane> water,
                            ContactImpulse* terrain) noexcept override try {
    const auto actor = resolve(sphere);
    if (invalid) {
      return failed;
    }
    if (actor.IsInvalid() || !bodies[actor.GetIndex()]->sphere) {
      return stale;
    }
    detail::Supports collector(physics, actor);
    if (terrain) {
      *terrain = {};
      for (const auto& body : bodies) {
        if (body && body->chunk_id) {
          collector.track(body->id, *terrain, true);
        }
      }
      if (supports.empty() && water.empty()) {
        // Keep the original fine-contact integration and solver history.
        collector.begin();
        const auto status = step();
        if (status) {
          collector.finish(1.0F / ticks_per_second);
        }
        return status;
      }
    }
    for (auto& support : supports) {
      const auto id = resolve(support.body);
      if (id.IsInvalid()) {
        return stale;
      }
      collector.track(id, support);
    }
    const UsePool scope(pool);
    const float dt_s = 1.0F / (ticks_per_second * static_cast<float>(collision_steps));
    for (int substep = 0; substep < collision_steps; ++substep) {
      if (!water.empty()) {
        if (!buoyancy(actor, water, dt_s)) {
          invalid = true;
          return failed;
        }
        for (const auto& support : supports) {
          const auto id = resolve(support.body);
          if (bodies[id.GetIndex()]->releasable) {
            if (!buoyancy(id, water, dt_s)) {
              invalid = true;
              return failed;
            }
          }
        }
      }
      collector.begin();
      if (physics.Update(dt_s, 1, &scratch, &jobs) != JPH::EPhysicsUpdateError::None) {
        invalid = true;
        return failed;
      }
      collector.finish(dt_s);
    }
    ++tick;
    return {};
  } catch (...) {
    invalid = true;
    return failed;
  }
};

Result<std::unique_ptr<Simulation>> Simulation::create(Contacts mode) noexcept try {
  // Function-local initialization serializes the first concurrent users of Jolt.
  static const Registry registry;
  return {std::make_unique<Impl>(mode)};
} catch (...) {
  return {{}, {Error::initialization, "Failed to initialize physics"}};
}

} // namespace wind::sim
