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
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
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
#include <wind/nature/types.hpp>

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
  bool releasable{}, sphere{};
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
  std::array<std::shared_ptr<const BodyHandle::Generation>, body_capacity> bodies;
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

  void buoyancy(JPH::BodyID id, std::span<const WaterPlane> water, float dt_s) {
    JPH::BodyLockWrite lock(physics.GetBodyLockInterface(), id);
    auto& body = lock.GetBody();
    if (!body.IsDynamic() || !body.IsActive()) {
      return;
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
    if (surface && body.GetWorldSpaceBounds().mMin.GetZ() < surface->center_m.z) {
      constexpr float fresh_water_kg_m3 = 1000;
      const auto ratio = fresh_water_kg_m3 * body.GetShape()->GetVolume() *
                         body.GetMotionProperties()->GetInverseMass();
      const float drag = body.GetShape()->GetSubType() == JPH::EShapeSubType::Sphere ? .47F : 1.1F;
      body.ApplyBuoyancyImpulse(physical(surface->center_m), JPH::Vec3::sAxisZ(), ratio, drag, 1.0F,
                                JPH::Vec3::sZero(), physics.GetGravity(), dt_s);
    }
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
        buoyancy(actor, water, dt_s);
        for (const auto& support : supports) {
          const auto id = resolve(support.body);
          if (bodies[id.GetIndex()]->releasable) {
            buoyancy(id, water, dt_s);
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
