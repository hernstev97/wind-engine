#include "wind/replay/replay_tape.hpp"

#include "codec.hpp"
#include "integrity.hpp"

#include <limits>
#include <utility>

namespace wind::replay {
namespace {

using namespace detail;
constexpr std::size_t max_events = 65'536;
constexpr std::uint32_t tape_version = 1;

bool valid_hash(std::string_view hash) {
  constexpr std::string_view prefix = "fnv1a64:";
  if (!hash.starts_with(prefix)) {
    return false;
  }
  hash.remove_prefix(prefix.size());
  return !hash.empty() && hash.size() <= 16 && (hash.size() == 1 || hash.front() != '0') &&
         hash.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

// world_hash describes effective state. Two identical views can still have
// different redo branches and reserved command IDs.
std::string scene_digest(const world::World& world) {
  std::string scene;
  require(static_cast<bool>(world.serialize(scene)), Error::invalid_world, "Could not read log");
  return sha256(scene);
}

} // namespace

Status ReplayTape::begin(const world::World& start, std::uint64_t seed) noexcept {
  return attempt([&] {
    const auto pinned = world::World(start);
    const auto snapshot = pinned.snapshot();
    require(snapshot != nullptr, Error::invalid_world, "Load a world before recording");
    ReplayTape next;
    next.hash_ = snapshot->world_hash;
    next.scene_sha256_ = scene_digest(pinned);
    next.tick_ = snapshot->tick;
    next.seed_ = seed;
    *this = std::move(next);
  });
}

Status ReplayTape::record(std::uint64_t sim_tick, std::uint32_t input_bits,
                          std::string_view command_payload) noexcept {
  return attempt([&] {
    require(!hash_.empty(), Error::invalid_state, "No starting world");
    require(sim_tick > tick_ && sim_tick <= max_tick &&
                (events_.empty() || sim_tick >= events_.back().sim_tick),
            Error::invalid_timeline, "Tick must follow the start in recording order");
    require(events_.size() < max_events && command_payload.size() <= max_bytes - payload_bytes_,
            Error::budget, "Tape capacity exceeded");
    if (!command_payload.empty()) {
      require(parse(command_payload).is_object(), Error::malformed, "Expected a command object");
    }
    events_.push_back({sim_tick, input_bits, std::string(command_payload)});
    payload_bytes_ += command_payload.size();
  });
}

Status ReplayTape::serialize(std::string& text) const noexcept {
  return attempt([&] {
    require(!hash_.empty(), Error::invalid_state, "No tape to serialize");
    auto events = Json::array();
    for (const auto& event : events_) {
      events.push_back({{"sim_tick", event.sim_tick},
                        {"input_bits", event.input_bits},
                        {"command_payload", event.command_payload}});
    }
    text = seal({{"schema_version", tape_version},
                 {"start_seed", seed_},
                 {"start_tick", tick_},
                 {"start_world_hash", hash_},
                 {"start_scene_sha256", scene_sha256_},
                 {"events", std::move(events)}});
  });
}

Status ReplayTape::load(std::string_view text) noexcept {
  return attempt([&] {
    auto root = parse(text);
    version(root, tape_version);
    fields(root, {"schema_version", "start_seed", "start_tick", "start_world_hash",
                  "start_scene_sha256", "events", "fnv1a64", "sha256"});
    verify(root, text);
    ReplayTape next;
    next.hash_ = root.at("start_world_hash").get<std::string>();
    require(valid_hash(next.hash_), Error::invalid_world, "Invalid starting fingerprint");
    next.scene_sha256_ = root.at("start_scene_sha256").get<std::string>();
    require(next.scene_sha256_.size() == 64 &&
                next.scene_sha256_.find_first_not_of("0123456789abcdef") == std::string::npos,
            Error::invalid_world, "Invalid starting scene digest");
    next.seed_ = number(root.at("start_seed"));
    next.tick_ = number(root.at("start_tick"), max_tick);
    const auto& events = root.at("events");
    require(events.is_array(), Error::malformed, "Expected an event array");
    require(events.size() <= max_events, Error::budget, "Too many events");
    next.events_.reserve(events.size());
    for (const auto& item : events) {
      fields(item, {"sim_tick", "input_bits", "command_payload"});
      const auto mask = number(item.at("input_bits"), std::numeric_limits<std::uint32_t>::max());
      check(next.record(number(item.at("sim_tick")), static_cast<std::uint32_t>(mask),
                        item.at("command_payload").get_ref<const std::string&>()));
    }
    *this = std::move(next);
  });
}

Status ReplayTape::save_file(const std::filesystem::path& file) const noexcept {
  std::string text;
  if (auto status = serialize(text); !status) {
    return status;
  }
  return write(file, text);
}

Status ReplayTape::load_file(const std::filesystem::path& file) noexcept {
  std::string text;
  if (auto status = read(file, text); !status) {
    return status;
  }
  return load(text);
}

Status ReplayTape::prepare(const world::World& start, std::uint64_t seed,
                           Playback& playback) const noexcept {
  return attempt([&] {
    Playback next;
    next.world_ = std::make_unique<world::World>(start);
    const auto snapshot = next.world_->snapshot();
    require(snapshot && snapshot->tick == tick_ && snapshot->world_hash == hash_ && seed == seed_ &&
                scene_digest(*next.world_) == scene_sha256_,
            Error::wrong_start, "Starting world, history, tick or seed mismatch");
    next.tick_ = tick_;
    next.events_ = events_;
    // Resolve every mutation on a private branch. Only changed revisions and
    // the final state need storage, regardless of the number of quiet ticks.
    auto commands = Json::array();
    for (std::size_t i = 0; i < events_.size(); ++i) {
      const auto& event = events_[i];
      if (!event.command_payload.empty()) {
        commands.push_back({{"tick", event.sim_tick}, {"command", parse(event.command_payload)}});
      }
      const bool last = i + 1 == events_.size();
      if (last || (!commands.empty() && events_[i + 1].sim_tick != event.sim_tick)) {
        const Json inputs{{"schema", 1}, {"events", std::move(commands)}};
        const auto result = next.world_->replay(inputs.dump(), event.sim_tick);
        require(static_cast<bool>(result),
                result.exit_code == 4 ? Error::budget : Error::invalid_world,
                "World rejected replay transaction");
        next.revisions_.push_back(next.world_->snapshot());
        commands = Json::array();
      }
    }
    playback = std::move(next);
  });
}

std::optional<ReplayFrame> Playback::next() noexcept {
  if (!world_ || event_ >= events_.size()) {
    return std::nullopt;
  }
  ++tick_;
  const auto begin = event_;
  while (event_ < events_.size() && events_[event_].sim_tick == tick_) {
    bits_ = events_[event_].input_bits;
    ++event_;
  }
  ReplayFrame frame{tick_, bits_, std::span(events_).subspan(begin, event_ - begin)};
  if (revision_ < revisions_.size() && revisions_[revision_]->tick == tick_) {
    frame.revision = revisions_[revision_++].get();
  }
  return frame;
}

const world::World* Playback::completed_world() const noexcept {
  return event_ == events_.size() ? world_.get() : nullptr;
}

} // namespace wind::replay
