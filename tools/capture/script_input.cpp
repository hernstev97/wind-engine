#include "script.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <poll.h>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace wind::capture {
namespace {
using Kind = Event::Kind;
constexpr std::size_t max_bytes = 1'048'576;

[[noreturn]] void reject(const std::string& reason) {
  throw Failure{{2, "INVALID_SCRIPT", reason, {}, {}}};
}

Json decode(std::string_view bytes) {
  if (bytes.size() > max_bytes || bytes.find('\0') != std::string_view::npos) {
    reject("Script exceeds 1 MiB or contains NUL");
  }
  std::vector<std::set<std::string>> keys;
  return Json::parse(bytes, [&](int depth, Json::parse_event_t token, const Json& value) {
    if (depth > 12) {
      reject("Excessive nesting");
    }
    if (token == Json::parse_event_t::object_start) {
      keys.emplace_back();
    } else if (token == Json::parse_event_t::object_end) {
      keys.pop_back();
    } else if (token == Json::parse_event_t::key &&
               !keys.back().insert(value.get<std::string>()).second) {
      reject("Duplicate field");
    }
    return true;
  });
}

int integer(const Json& value, int lo, int hi) {
  if (!value.is_number_integer() || value < lo || value > hi ||
      (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(hi))) {
    reject("Expected an in-range integer");
  }
  return value.get<int>();
}

void fields(const Json& object, std::string_view allowed) {
  if (!object.is_object()) {
    reject("Expected a JSON object");
  }
  for (const auto& [key, unused] : object.items()) {
    if (key.empty() || key.find(' ') != std::string::npos ||
        allowed.find(" " + key + " ") == std::string_view::npos) {
      reject("Unknown field: " + key);
    }
  }
}
} // namespace

Script::Script(const Arguments& config) : config_(config), live_(config.script == "-") {
  if (live_) {
    if (!config.video.empty()) {
      reject("Use a fixed script for --video");
    }
    return;
  }
  const auto size = fs::is_regular_file(config.script) ? fs::file_size(config.script) : 0;
  if (!size || size > max_bytes) {
    reject("Expected a regular script of at most 1 MiB");
  }
  std::ifstream input(config.script, std::ios::binary);
  std::string bytes(static_cast<std::size_t>(size), '\0');
  if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
      input.peek() != std::char_traits<char>::eof() || input.bad()) {
    reject("Unreadable or changing script");
  }
  const auto data = decode(bytes);
  fields(data, " schema events planes panel_width panel_height ");
  const auto& events = data.at("events");
  if (integer(data.at("schema"), 1, 1) != 1 || !events.is_array() || events.size() > 4096) {
    reject("Expected schema 1 and at most 4096 events");
  }
  planes_ = data.value("planes", false);
  if (data.contains("panel_width")) {
    panel_size_.width = integer(data.at("panel_width"), 64, 400);
  }
  if (data.contains("panel_height")) {
    panel_size_.height = integer(data.at("panel_height"), 64, 400);
  }
  std::size_t count = 0;
  for (const auto& event : events) {
    steps_.push_back(parse_step(event));
    count += steps_.back().frames;
    if (count > 18000) {
      reject("Script exceeds ten minutes");
    }
  }
}

Step Script::parse_step(const Json& input) {
  Step step;
  step.input = input;
  const auto name = input.at("event").get<std::string>();
  std::string allowed = " event capture expect ";
  if (input.contains("capture")) {
    step.capture = input.at("capture").get<std::string>();
    if (step.capture.empty() || step.capture.size() > 64 ||
        step.capture.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") !=
            std::string::npos ||
        !names_.insert(step.capture).second) {
      reject("Use a unique alphanumeric capture name");
    }
  }
  if (input.contains("expect") && !input.at("expect").is_object()) {
    reject("Expected an object of state assertions");
  }
  const int height = static_cast<int>(config_.gpu.image_height);
  const auto position = [&](Event& sample, const Json& x, const Json& y) {
    sample.x = integer(x, 0, height * 16 / 9 - 1);
    sample.y = integer(y, 0, height - 1);
  };
  const auto add = [&](const Event& sample) {
    step.samples.push_back(sample);
    // ImGui resolves widget actions during drawing. Drain the resulting
    // pending command before feeding the next pointer or key transition.
    step.samples.emplace_back();
  };
  Event sample;
  if (name == "flight") {
    allowed += "path_mm ";
    const auto& path = input.at("path_mm");
    if (config_.preset == Scene::custom || !path.is_array() || path.empty() ||
        path.size() > 18000) {
      reject("Use a bounded camera path in a gallery scene");
    }
    for (const auto& pose : path) {
      if (!pose.is_array() || pose.size() != 6) {
        reject("Expected eye and target in millimetres");
      }
      const auto point = [&](std::size_t i) {
        const auto axis = [&](std::size_t j) {
          return float(integer(pose.at(i + j), -100000, 100000)) * .001F;
        };
        return world::Vec3{axis(0), axis(1), axis(2)};
      };
      const auto eye = point(0), target = point(3);
      if (eye.x == target.x && eye.y == target.y) {
        reject("Vertical camera has no azimuth");
      }
      step.path.push_back({eye, target});
    }
    step.frames = static_cast<unsigned>(step.path.size());
  } else if (name == "wait") {
    allowed += "frames ";
    step.frames = static_cast<unsigned>(integer(input.at("frames"), 1, 18000));
  } else if (name == "await_ipc") {
    allowed += "changes ";
    if (config_.ipc.empty()) {
      reject("await_ipc requires --ipc");
    }
    step.changes = static_cast<unsigned>(integer(input.at("changes"), 1, 1000000));
  } else if (name == "focus") {
    allowed += "focused ";
    sample.kind = Kind::focus;
    sample.focused = input.at("focused").get<bool>();
    add(sample);
  } else if (name == "key_down" || name == "key_up") {
    allowed += "key ";
    sample.kind = name == "key_down" ? Kind::key_down : Kind::key_up;
    sample.key = input.at("key").get<std::string>();
    constexpr std::array<std::string_view, 6> keys{"w", "a", "s", "d", "shift", "space"};
    const bool vertical =
        config_.preset != Scene::custom && (sample.key == "q" || sample.key == "e");
    if (!vertical && std::ranges::find(keys, sample.key) == keys.end()) {
      reject("Unknown movement key");
    }
    add(sample);
  } else if (name == "key") {
    allowed += "key ";
    sample.kind = Kind::key;
    sample.key = input.at("key").get<std::string>();
    constexpr std::array<std::string_view, 13> keys{
        "ctrl+z", "ctrl+y", "ctrl+shift+z", "ctrl+s", "space", "w", "e", "p", "b",
        "c",      "g",      "escape",       "f9"};
    const bool hide_ui = config_.preset != Scene::custom && sample.key == "h";
    if (!hide_ui && std::ranges::find(keys, sample.key) == keys.end()) {
      reject("Unknown editor shortcut");
    }
    sample.ctrl = sample.key.starts_with("ctrl+");
    sample.shift = sample.key.starts_with("ctrl+shift+");
    sample.key.erase(0, sample.key.rfind('+') + 1);
    add(sample);
    if (!sample.ctrl && sample.key == "w") {
      // A shortcut is a tap. Only an explicit key_down can latch movement.
      step.samples.back() = sample;
      step.samples.back().kind = Kind::key_up;
    }
  } else if (name == "drag") {
    allowed += "points button continuous ";
    const auto& points = input.at("points");
    if (!points.is_array() || points.size() < 2 || points.size() > 256) {
      reject("Expected 2..256 drag points");
    }
    sample.button = integer(input.value("button", Json(1)), 1, 3);
    const bool continuous = input.value("continuous", false);
    if (continuous && sample.button == 1) {
      reject("Continuous drags require a camera button");
    }
    for (const auto& point : points) {
      if (!point.is_array() || point.size() != 2) {
        reject("Expected [x, y]");
      }
      position(sample, point.at(0), point.at(1));
      sample.kind = Kind::move;
      if (continuous && !step.samples.empty()) {
        // A held camera drag can supply one new position every video frame.
        // Keep the normal drain frames on button transitions and brush edits.
        step.samples.push_back(sample);
      } else {
        add(sample);
        if (step.samples.size() == 2) {
          sample.kind = Kind::down;
          add(sample);
        }
      }
    }
    sample.kind = Kind::up;
    add(sample);
  } else if (name == "click" || name == "move" || name == "down" || name == "up" ||
             name == "wheel") {
    if (name == "click" && input.contains("widget")) {
      allowed += "widget ";
      step.widget = input.at("widget").get<std::string>();
      if (step.widget.empty()) {
        reject("Empty widget label");
      }
    } else {
      allowed += "x y ";
      position(sample, input.at("x"), input.at("y"));
    }
    if (name == "wheel") {
      allowed += "delta ctrl shift ";
      sample.delta = integer(input.at("delta"), -32, 32);
      if (sample.delta == 0) {
        reject("Zero scroll");
      }
      sample.ctrl = input.value("ctrl", false);
      sample.shift = input.value("shift", false);
      sample.kind = Kind::move;
      add(sample);
      sample.kind = Kind::wheel;
    } else {
      if (name != "move") {
        allowed += "button ";
        sample.button = integer(input.value("button", Json(1)), 1, 3);
      }
      if (name == "click") {
        sample.kind = Kind::move;
        add(sample);
        sample.kind = Kind::down;
        add(sample);
      }
      sample.kind = name == "move" ? Kind::move : name == "down" ? Kind::down : Kind::up;
    }
    add(sample);
  } else if (name != "capture" && !(name == "end" && live_)) {
    reject("Unknown event: " + name);
  }
  fields(input, allowed);
  if (!step.frames) {
    step.frames = std::max(1U, static_cast<unsigned>(step.samples.size()));
  }
  return step;
}

std::optional<Step> Script::read_step() {
  if (!live_) {
    if (next_ == steps_.size()) {
      return {};
    }
    return std::move(steps_[next_++]);
  }
  if (incoming_.find('\n') == std::string::npos) {
    pollfd input{STDIN_FILENO, POLLIN, 0};
    if (poll(&input, 1, 0) <= 0) {
      return {};
    }
    std::array<char, 8192> buffer{};
    const auto size = read(STDIN_FILENO, buffer.data(), buffer.size());
    if (size < 0 || (!size && !incoming_.empty())) {
      reject("Incomplete JSONL on stdin");
    }
    if (size == 0) {
      eof_ = true;
      return {};
    }
    incoming_.append(buffer.data(), static_cast<std::size_t>(size));
    if (incoming_.size() > max_bytes) {
      reject("Oversize live event");
    }
  }
  const auto newline = incoming_.find('\n');
  if (newline == std::string::npos) {
    return {};
  }
  auto step = parse_step(decode(incoming_.substr(0, newline)));
  incoming_.erase(0, newline + 1);
  eof_ = step.input.at("event") == "end";
  ++next_;
  return step;
}

void Script::target(Step& step, const Layout& layout) {
  const Widget* match = nullptr;
  for (const auto& panel : layout.panels) {
    for (const auto& widget : panel.widgets) {
      if (widget.id && widget.label == step.widget) {
        if (match || widget.disabled || widget.clipped) {
          fail("WIDGET_UNAVAILABLE", step.widget);
          return;
        }
        match = &widget;
      }
    }
  }
  if (!match) {
    fail("WIDGET_MISSING", step.widget);
    return;
  }
  for (auto& sample : step.samples) {
    sample.x = static_cast<int>((match->rect[0] + match->rect[2]) * .5F);
    sample.y = static_cast<int>((match->rect[1] + match->rect[3]) * .5F);
  }
}

Input Script::next(Session& session) {
  const Event idle;
  if (!frame_) {
    return session.editor->poll(&idle);
  }
  if (!active_) {
    active_ = read_step();
    offset_ = 0;
    widget_.clear();
    widget_id_ = 0;
    action_.clear();
    action_frame_ = 0;
    command_.clear();
    outcome_ = {};
    if (active_ && !active_->widget.empty()) {
      target(*active_, session.editor->layout());
    }
    if (active_ && active_->changes) {
      const auto deadline = Clock::now() + std::chrono::seconds(15);
      while (session.ipc_changes < active_->changes) {
        session.poll_channel(this);
        if (Clock::now() >= deadline) {
          fail("IPC_TIMEOUT", "No matching live transaction");
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
  }
  if (!active_ || !status_) {
    return session.editor->poll(&idle);
  }
  ++offset_;
  if (!active_->path.empty()) {
    if (session.paused || session.draft || session.editor->poll(&idle).action != Action::none) {
      reject("A flight needs a free editor camera");
    }
    auto pose = active_->path.at(offset_ - 1);
    pose.vertical_fov_deg = session.cameras[session.selected].vertical_fov_deg;
    return {Action::camera, 0, pose};
  }
  return session.editor->poll(active_->samples.empty() ? &idle : &active_->samples.at(offset_ - 1));
}

bool Script::end_step() const {
  return active_ && offset_ == active_->frames;
}

bool Script::done() const {
  return !status_ || eof_ || (!live_ && next_ == steps_.size() && (!active_ || end_step()));
}

bool Script::needs_planes() const {
  return planes_ && (done() || (active_ && !active_->capture.empty() && end_step()));
}
} // namespace wind::capture
