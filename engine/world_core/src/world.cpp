#include "fingerprint.hpp"
#include "model.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace wind::world {
namespace {

using namespace detail;

template <class Operation> Status transact(Operation operation) noexcept {
  try {
    return operation();
  } catch (const std::bad_alloc&) {
    return {4, "CPU_BUDGET", {}, {}, {}};
  } catch (...) {
    return {3, "WORLD_FAILURE", {}, {}, {}};
  }
}

Status unavailable() {
  return {3, "NO_WORLD", "Load a scene first", {}, {}};
}

} // namespace

std::string detail::base_hash(std::uint32_t version) {
  Fingerprint hash;
  hash.append("wind/flat-64m/generator-");
  hash.append(std::to_string(version));
  return hash.result();
}

const Placement* Snapshot::resolve(Handle handle) const noexcept {
  if (handle.slot >= placements.size() || placements[handle.slot].handle != handle) {
    return nullptr;
  }
  return &placements[handle.slot];
}

struct World::State {
  struct Step {
    std::size_t command{};
    std::uint64_t generation{};
  };

  std::shared_ptr<const Snapshot> frame;
  Generator generator;
  std::vector<std::shared_ptr<const Command>> log;
  std::unordered_set<std::string> ids;
  std::vector<Step> history;
  std::size_t cursor{};
  std::uint64_t next_generation{1};
  bool playing{};

  // Keep the original object's slot and ID. A drag replaces its value at that slot,
  // while all accepted command bytes remain in the history and its fingerprint.
  [[nodiscard]] auto effective() const {
    std::vector<Step> steps;
    steps.reserve(cursor);
    for (std::size_t i = 0; i < cursor; ++i) {
      const auto step = history[i];
      if (const auto slot = log[step.command]->replaced) {
        steps[*slot] = step;
      } else {
        steps.push_back(step);
      }
    }
    return steps;
  }

  // A file replacement can remove, reorder or undo terrain edits. Compare the effective
  // ordered commands per chunk, including edits that disappeared from the new scene.
  [[nodiscard]] auto terrain_keys() const {
    std::array<std::vector<std::string_view>, Dirty{}.size()> keys;
    for (const auto step : effective()) {
      const auto& command = *log[step.command];
      const auto affected = dirty_chunks(command.edit, generator);
      for (std::size_t chunk = 0; chunk < keys.size(); ++chunk) {
        if (affected.test(chunk)) {
          keys[chunk].emplace_back(command.encoded);
        }
      }
    }
    return keys;
  }

  // All mutation is private to the candidate revision. A failed operation can never
  // leave a partially changed log, cursor, mesh or handle table in a published state.
  [[nodiscard]] Status append(Command command, const std::string& path, Dirty& dirty) {
    if (log.size() >= max_commands) {
      return {4, "HISTORY_BUDGET", "Command history is full", path, command.id};
    }
    if (!ids.insert(command.id).second) {
      return {2, "DUPLICATE_ID", "Operation ID already used", path + "/id", command.id};
    }
    if (!command.replace_id.empty()) {
      const auto steps = effective();
      for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& prior = *log[steps[i].command];
        const auto& root = prior.replaced ? prior.replace_id : prior.id;
        if (root == command.replace_id && prior.edit.index() == command.edit.index() &&
            (std::holds_alternative<Route>(prior.edit) ||
             std::get<Placement>(prior.edit).prefab == "jolt-ball")) {
          command.replaced = i;
          break;
        }
      }
      if (!command.replaced) {
        return {2, "TARGET_NOT_ACTIVE", "Expected an active path or matching ball",
                path + "/replace_id", command.id};
      }
    }
    if (auto* change = std::get_if<WaterLevel>(&command.edit)) {
      for (std::size_t i = 0; i < cursor; ++i) {
        const auto& entry = *log[history[i].command];
        const auto* brush = std::get_if<Brush>(&entry.edit);
        if (entry.id == change->lake && brush && brush->water_level) {
          change->center = brush->center;
          change->radius = brush->radius;
          break;
        }
      }
      if (!change->radius) {
        return {2, "LAKE_NOT_ACTIVE", "Expected an active lake", path + "/lake_id", command.id};
      }
    }
    const auto* control = std::get_if<Control>(&command.edit);
    const bool undo = control && *control == Control::Undo;
    if (undo) {
      if (cursor == 0) {
        return {3, "NO_UNDO", "Nothing to undo", path + "/op", command.id};
      }
      --cursor;
    } else if (control && *control == Control::Redo) {
      if (cursor == history.size()) {
        return {3, "NO_REDO", "Nothing to redo", path + "/op", command.id};
      }
    } else {
      if (control && (*control == Control::Play) == playing) {
        return {3, "INVALID_TRANSPORT", "Already in the requested play state", path + "/op",
                command.id};
      }
      history.resize(cursor);
      history.push_back({log.size(), 0});
    }

    log.push_back(std::make_shared<const Command>(std::move(command)));
    auto& step = history[cursor];
    const auto& entry = *log[step.command];
    const auto& edit = entry.edit;
    if (entry.replaced) {
      const auto previous = effective()[*entry.replaced];
      dirty |= dirty_chunks(log[previous.command]->edit, generator);
      if (undo && std::holds_alternative<Placement>(edit)) {
        for (auto& prior : history) {
          if (prior.command == previous.command) {
            prior.generation = next_generation++;
          }
        }
      }
    }
    dirty |= dirty_chunks(edit, generator);
    if (std::holds_alternative<Control>(edit)) {
      playing = !playing;
    }
    if (!undo) {
      if (std::holds_alternative<Placement>(edit)) {
        step.generation = next_generation++;
      }
      ++cursor;
    }
    return {};
  }

  void materialize(std::uint64_t tick, Dirty dirty) {
    auto next = std::make_shared<Snapshot>();
    next->tick = tick;
    next->revision = static_cast<std::uint32_t>(log.size());
    next->seed = generator.seed;
    next->playing = playing;
    Fingerprint fingerprint;
    fingerprint.append(base_hash(generator.version));
    if (generator.seed != 0) {
      fingerprint.append("/seed=" + std::to_string(generator.seed) + "/");
    }
    fingerprint.append(std::to_string(tick));
    std::vector<const Edit*> terrain;
    std::uint64_t started = 0;
    for (std::size_t i = 0; i < cursor; ++i) {
      const auto& command = *log[history[i].command];
      fingerprint.append(command.encoded);
      fingerprint.append(std::to_string(command.tick));
    }
    for (const auto step : effective()) {
      const auto& command = *log[step.command];
      const auto& edit = command.edit;
      if (const auto* control = std::get_if<Control>(&edit)) {
        if (*control == Control::Play) {
          started = command.tick;
        } else {
          next->playing_ticks += command.tick - started;
        }
      } else if (const auto* placement = std::get_if<Placement>(&edit)) {
        auto copy = *placement;
        copy.handle = {static_cast<std::uint32_t>(next->placements.size()), step.generation};
        next->placements.push_back(std::move(copy));
      } else if (const auto* brush = std::get_if<Brush>(&edit)) {
        terrain.push_back(&edit);
        if (brush->water_level) {
          next->lakes.push_back(
              {command.id,
               {meters(brush->center.x), meters(brush->center.y), meters(*brush->water_level)},
               meters(brush->radius),
               meters(-brush->delta),
               *brush->water_level,
               brush->wet_band});
        }
      } else if (const auto* change = std::get_if<WaterLevel>(&edit)) {
        // Adjust the free surface without digging the bed a second time.
        auto target = std::ranges::find(next->lakes, change->lake, &Lake::id);
        target->water_level_mm = change->level;
        target->center.z = meters(change->level);
      } else if (const auto* route = std::get_if<Route>(&edit)) {
        terrain.push_back(&edit);
        Path path{command.replaced ? command.replace_id : command.id, {}, meters(route->width)};
        for (const Point point : route->points) {
          path.points.push_back({meters(point.x), meters(point.y)});
        }
        next->paths.push_back(std::move(path));
      }
    }
    Rebuilt rebuilt;
    for (std::uint32_t i = 0; i < next->chunks.size(); ++i) {
      if (!frame || dirty.test(i)) {
        rebuilt[i] = build_chunk(i, terrain, generator);
        next->chunks[i] = rebuilt[i];
      } else {
        next->chunks[i] = frame->chunks[i];
      }
    }
    if (!next->lakes.empty() && (!frame || dirty.any())) {
      add_water(*next, rebuilt);
    }
    if (playing) {
      next->playing_ticks += tick - started;
    }
    next->world_hash = fingerprint.result();
    frame = std::move(next);
  }
};

std::shared_ptr<const World::State> World::current() const noexcept {
  const std::scoped_lock lock(mutex_);
  return state_;
}

std::shared_ptr<const Snapshot> World::snapshot() const noexcept {
  const auto state = current();
  return state ? state->frame : nullptr;
}

Status World::publish(const std::shared_ptr<const State>& before,
                      std::shared_ptr<const State> after) {
  const std::scoped_lock lock(mutex_);
  if (before != state_) {
    return {2, "REVISION_CONFLICT", "Another transaction completed first", {}, {}};
  }
  state_ = std::move(after);
  return {};
}

Status World::load(std::string_view scene_json) noexcept {
  return transact([&]() -> Status {
    const auto before = current();
    Scene scene;
    if (auto result = parse_scene(scene_json, scene); !result) {
      return result;
    }
    auto after = std::make_shared<State>();
    after->generator = scene.generator;
    if (before) {
      after->next_generation = before->next_generation;
    }
    Dirty dirty;
    for (auto& command : scene.commands) {
      const auto path = "/commands/" + std::to_string(after->log.size());
      if (auto result = after->append(std::move(command), path, dirty); !result) {
        return result;
      }
    }
    if (before && before->generator == after->generator) {
      after->frame = before->frame;
      const auto old_keys = before->terrain_keys();
      const auto new_keys = after->terrain_keys();
      for (std::size_t chunk = 0; chunk < dirty.size(); ++chunk) {
        dirty.set(chunk, old_keys[chunk] != new_keys[chunk]);
      }
    }
    after->materialize(scene.tick, dirty);
    return publish(before, std::move(after));
  });
}

Status World::apply(std::string_view command_json) noexcept {
  return transact([&]() -> Status {
    const auto before = current();
    if (!before) {
      return unavailable();
    }
    Command command;
    if (auto result = parse_command(command_json, command); !result) {
      return result;
    }
    command.tick = before->frame->tick;
    auto after = std::make_shared<State>(*before);
    Dirty dirty;
    if (auto result = after->append(std::move(command), {}, dirty); !result) {
      return result;
    }
    after->materialize(before->frame->tick, dirty);
    auto id = after->log.back()->id;
    auto result = publish(before, std::move(after));
    result.op_id = std::move(id);
    return result;
  });
}

Status World::replay(std::string_view inputs_json, std::uint64_t target_tick) noexcept {
  return transact([&]() -> Status {
    const auto before = current();
    if (!before) {
      return unavailable();
    }
    if (target_tick < before->frame->tick || target_tick > max_tick) {
      return {
          2, "INVALID_TICK", "Target tick precedes the scene or exceeds the limit", "/tick", {}};
    }
    std::vector<Command> events;
    if (auto result = parse_inputs(inputs_json, events); !result) {
      return result;
    }
    auto after = std::make_shared<State>(*before);
    Dirty dirty;
    std::unordered_set<std::string> future;
    for (std::size_t i = 0; i < events.size(); ++i) {
      auto& command = events[i];
      const auto path = "/events/" + std::to_string(i);
      if (command.tick < before->frame->tick) {
        return {2, "INVALID_TIMELINE", "Event precedes the scene", path + "/tick", command.id};
      }
      if (command.tick > target_tick) {
        if (after->ids.contains(command.id) || !future.insert(command.id).second) {
          return {2, "DUPLICATE_ID", "Operation ID already used", path + "/command/id", command.id};
        }
        continue;
      }
      if (auto result = after->append(std::move(command), path + "/command", dirty); !result) {
        return result;
      }
    }
    after->materialize(target_tick, dirty);
    return publish(before, std::move(after));
  });
}

bool World::has_command(const std::string& id) const noexcept {
  const auto state = current();
  return state && state->ids.contains(id);
}

bool World::history_full() const noexcept {
  const auto state = current();
  return state && state->log.size() >= detail::max_commands;
}

Status World::inspect(std::string_view id, std::string& command_json) const noexcept {
  return transact([&]() -> Status {
    const auto state = current();
    if (!state) {
      return unavailable();
    }
    for (std::size_t i = state->cursor; i > 0; --i) {
      const auto& command = *state->log[state->history[i - 1].command];
      if (command.id == id || (command.replaced && command.replace_id == id)) {
        command_json = command.encoded;
        return {0, "OK", {}, {}, command.id};
      }
    }
    return {2, "ID_NOT_ACTIVE", "No active command with this ID", "/id", std::string(id)};
  });
}

Status World::serialize(std::string& scene_json) const noexcept {
  return transact([&]() -> Status {
    const auto state = current();
    if (!state) {
      return unavailable();
    }
    std::string text = R"({"schema":1,"generator":)" + std::to_string(state->generator.version);
    // Replay tapes pin these exact bytes. Keep the original encoding for
    // unseeded generator 1, whose revision is already the command count.
    if (state->generator != Generator{}) {
      text += R"(,"seed":)" + std::to_string(state->generator.seed) + R"(,"revision":)" +
              std::to_string(state->log.size());
    }
    text += R"(,"base_world_hash":")" + base_hash(state->generator.version) + R"(","tick":)" +
            std::to_string(state->frame->tick) + R"(,"command_ticks":[)";
    std::string commands = R"(],"commands":[)";
    for (std::size_t i = 0; i < state->log.size(); ++i) {
      const auto& command = *state->log[i];
      if (i != 0) {
        text += ',';
        commands += ',';
      }
      text += std::to_string(command.tick);
      commands += "\n  " + command.encoded;
    }
    scene_json = text + commands + "\n]}\n";
    return {};
  });
}

} // namespace wind::world
