#include "wind/replay/save_package.hpp"

#include "codec.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>
#include <wind/world/world.hpp>

namespace wind::replay {
namespace {

using namespace detail;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr auto max_bodies = sim::Simulation::body_capacity;
constexpr std::size_t max_trails = 100'000;

std::uint32_t word(const Json& value) {
  return static_cast<std::uint32_t>(number(value, std::numeric_limits<std::uint32_t>::max()));
}

std::uint32_t bits(float value) {
  return std::bit_cast<std::uint32_t>(value);
}

Json encode(world::Vec3 vector) {
  return {bits(vector.x), bits(vector.y), bits(vector.z)};
}

world::Vec3 vector3(const Json& value) {
  require(value.is_array() && value.size() == 3, Error::malformed, "Expected three float words");
  return {std::bit_cast<float>(word(value[0])), std::bit_cast<float>(word(value[1])),
          std::bit_cast<float>(word(value[2]))};
}

bool finite(world::Vec3 vector) {
  return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
}

void validate(std::uint64_t tick, std::vector<SavedBody>& bodies, std::vector<TrailDelta>& trails,
              std::vector<FractureDelta>& fractures) {
  std::ranges::sort(bodies, {}, &SavedBody::id);
  std::uint64_t previous_id = 0;
  for (const auto& body : bodies) {
    require(body.id > previous_id && body.state.tick == tick && body.radius_m >= 0.01F &&
                body.radius_m <= 65504.0F && finite(body.state.position) &&
                finite(body.state.velocity),
            Error::invalid_state, "Duplicate, mistimed or invalid body");
    previous_id = body.id;
  }

  std::ranges::sort(trails, {}, &TrailDelta::cell);
  for (std::size_t i = 0; i < trails.size(); ++i) {
    const auto& trail = trails[i];
    require((i == 0 || trails[i - 1].cell != trail.cell) && std::isfinite(trail.depth_m) &&
                trail.depth_m >= 0,
            Error::invalid_state, "Duplicate cell or invalid depth");
  }

  // Persist one reference to the already detached body. Restoring a fracture
  // must never enqueue another spawn for the same plank.
  std::ranges::sort(fractures, {},
                    [](const FractureDelta& item) { return std::pair{item.tick, item.plank}; });
  for (std::size_t i = 0; i < fractures.size(); ++i) {
    const auto& item = fractures[i];
    require(item.tick <= tick &&
                std::ranges::binary_search(bodies, item.body_id, {}, &SavedBody::id),
            Error::invalid_state, "Future fracture or missing body");
    for (std::size_t j = 0; j < i; ++j) {
      require(fractures[j].plank != item.plank && fractures[j].body_id != item.body_id,
              Error::invalid_state, "Duplicate fracture");
    }
  }
}

void bounds(std::size_t bodies, std::size_t trails, std::size_t fractures) {
  require(bodies <= max_bodies && trails <= max_trails && fractures <= max_bodies, Error::budget,
          "Too many simulation deltas");
}

} // namespace

Status SavePackage::capture(const world::World& world, std::uint64_t seed,
                            std::span<const SavedBody> bodies, std::span<const TrailDelta> trails,
                            std::span<const FractureDelta> fractures) noexcept {
  return attempt([&] {
    bounds(bodies.size(), trails.size(), fractures.size());
    // Pin once so a concurrent publisher cannot separate the log from its hash.
    const auto pinned = world::World(world);
    const auto snapshot = pinned.snapshot();
    SavePackage next;
    require(snapshot && pinned.serialize(next.scene_), Error::invalid_world, "No world to save");
    next.hash_ = snapshot->world_hash;
    next.tick_ = snapshot->tick;
    next.seed_ = seed;
    next.bodies_.assign(bodies.begin(), bodies.end());
    next.trails_.assign(trails.begin(), trails.end());
    next.fractures_.assign(fractures.begin(), fractures.end());
    validate(next.tick_, next.bodies_, next.trails_, next.fractures_);
    *this = std::move(next);
  });
}

Status SavePackage::serialize(std::string& text) const noexcept {
  return attempt([&] {
    require(!scene_.empty(), Error::invalid_state, "No save to serialize");
    auto bodies = Json::array();
    for (const auto& body : bodies_) {
      bodies.push_back({{"id", body.id},
                        {"radius_bits", bits(body.radius_m)},
                        {"position_bits", encode(body.state.position)},
                        {"velocity_bits", encode(body.state.velocity)},
                        {"active", body.state.active}});
    }
    auto trails = Json::array();
    for (const auto& trail : trails_) {
      trails.push_back({trail.cell, bits(trail.depth_m)});
    }
    auto fractures = Json::array();
    for (const auto& item : fractures_) {
      fractures.push_back({{"tick", item.tick}, {"plank", item.plank}, {"body_id", item.body_id}});
    }
    text = seal({{"schema_version", schema_version},
                 {"seed", seed_},
                 {"world", parse(scene_)},
                 {"sim_tick", tick_},
                 {"world_hash", hash_},
                 {"bodies", std::move(bodies)},
                 {"trails", std::move(trails)},
                 {"fractures", std::move(fractures)}});
  });
}

Status SavePackage::load(std::string_view text) noexcept {
  return attempt([&] {
    auto root = parse(text);
    const bool legacy = version(root, schema_version) == 1;
    if (legacy) {
      fields(root, {"schema_version", "seed", "world", "bodies", "fnv1a64", "sha256"});
    } else {
      fields(root, {"schema_version", "seed", "world", "sim_tick", "world_hash", "bodies", "trails",
                    "fractures", "fnv1a64", "sha256"});
    }
    verify(root, text);
    const auto& scene = root.at("world");
    if (!legacy && (scene.contains("seed") || scene.contains("revision"))) {
      fields(scene, {"schema", "generator", "seed", "revision", "base_world_hash", "tick",
                     "command_ticks", "commands"});
    } else {
      fields(scene,
             {"schema", "generator", "base_world_hash", "tick", "command_ticks", "commands"});
      require(scene.at("generator") == 1, Error::invalid_world, "Missing terrain metadata");
    }
    world::World world;
    require(static_cast<bool>(world.load(scene.dump())), Error::invalid_world,
            "Invalid saved scene");
    const auto current = world.snapshot();
    // Version 1 predates trails and fractures. Its only clock and generator
    // are in the scene. Verify its original bytes before deriving v2 fields.
    if (legacy) {
      root["trails"] = Json::array();
      root["fractures"] = Json::array();
    } else {
      require(number(root.at("sim_tick"), max_tick) == current->tick &&
                  root.at("world_hash") == current->world_hash,
              Error::invalid_world, "Saved world identity or tick mismatch");
    }
    const auto& saved = root.at("bodies");
    const auto& marks = root.at("trails");
    const auto& breaks = root.at("fractures");
    require(saved.is_array() && marks.is_array() && breaks.is_array(), Error::malformed,
            "Expected delta arrays");
    bounds(saved.size(), marks.size(), breaks.size());
    std::vector<SavedBody> bodies;
    std::vector<TrailDelta> trails;
    std::vector<FractureDelta> fractures;
    for (const auto& item : saved) {
      fields(item, {"id", "radius_bits", "position_bits", "velocity_bits", "active"});
      require(item.at("active").is_boolean(), Error::malformed, "Expected body activity flag");
      bodies.push_back({number(item.at("id")),
                        std::bit_cast<float>(word(item.at("radius_bits"))),
                        {vector3(item.at("position_bits")), vector3(item.at("velocity_bits")),
                         current->tick, item.at("active").get<bool>()}});
    }
    for (const auto& mark : marks) {
      require(mark.is_array() && mark.size() == 2, Error::malformed, "Expected cell and depth");
      trails.push_back({word(mark[0]), std::bit_cast<float>(word(mark[1]))});
    }
    for (const auto& item : breaks) {
      fields(item, {"tick", "plank", "body_id"});
      fractures.push_back(
          {number(item.at("tick"), max_tick), word(item.at("plank")), number(item.at("body_id"))});
    }
    check(capture(world, number(root.at("seed")), bodies, trails, fractures));
  });
}

Status SavePackage::restore_world(world::World& world) const noexcept {
  if (scene_.empty() || !world.load(scene_)) {
    return {Error::invalid_world, "Could not publish saved scene"};
  }
  return {};
}

Status SavePackage::load_file(const std::filesystem::path& file) noexcept {
  std::string text;
  if (auto status = read(file, text); !status) {
    return status;
  }
  return load(text);
}

Status SavePackage::save_file(const std::filesystem::path& file) const noexcept {
  std::string text;
  if (auto status = serialize(text); !status) {
    return status;
  }
  return write(file, text);
}

} // namespace wind::replay
