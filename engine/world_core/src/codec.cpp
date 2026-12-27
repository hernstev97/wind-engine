#include "model.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace wind::world {
namespace {

using Json = nlohmann::json;
using namespace detail;

Json object(Json properties, std::initializer_list<std::string_view> optional = {}) {
  auto required = Json::array();
  for (const auto& [name, property] : properties.items()) {
    if (std::find(optional.begin(), optional.end(), name) == optional.end()) {
      required.push_back(name);
    }
  }
  return {{"type", "object"},
          {"additionalProperties", false},
          {"required", required},
          {"properties", std::move(properties)}};
}

Json integer(std::int64_t low, std::int64_t high) {
  return {{"type", "integer"}, {"minimum", low}, {"maximum", high}};
}

Json array(const Json& item, std::size_t low, std::size_t high) {
  return {{"type", "array"}, {"minItems", low}, {"maxItems", high}, {"items", item}};
}

// Keep the machine-readable contract and the accepted fields/ranges in one place.
Json make_schema() {
  const Json version = {{"type", "integer"}, {"const", 1}};
  const Json token = {{"type", "string"}, {"pattern", "^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"}};
  const Json axis = integer(-32000, 32000);
  const Json point = array(axis, 2, 2);
  const Json tick = integer(0, max_tick);
  const auto command = [&](std::string_view op, Json properties,
                           std::initializer_list<std::string_view> optional = {}) {
    properties["schema"] = version;
    properties["op"] = {{"type", "string"}, {"const", op}};
    properties["id"] = token;
    return object(std::move(properties), optional);
  };
  Json brush = {{"center_mm", point},
                {"radius_mm", integer(1000, 32000)},
                {"falloff", {{"type", "string"}, {"enum", {"linear", "smooth"}}}}};
  Json stroke = brush;
  stroke["delta_mm"] = integer(-16000, 16000);
  stroke["delta_mm"]["not"] = {{"const", 0}};
  stroke["profile"] = {{"type", "string"}, {"enum", {"plain", "crater", "ridge"}}};
  stroke["trail_mm"] = array(point, 1, 127);
  auto sculpt = command("terrain.stroke", stroke, {"profile", "trail_mm"});
  sculpt["if"] = {{"required", {"profile"}}, {"properties", {{"profile", {{"const", "crater"}}}}}};
  sculpt["then"] = {{"properties", {{"delta_mm", {{"maximum", -1}}}}}};
  brush["depth_mm"] = integer(1, 16000);
  brush["level_mm"] = integer(-16000, 0);
  brush["water_level_mm"] = integer(-16000, 0);
  brush["wet_band_mm"] = integer(1, 4000);
  auto basin = command("lake", brush, {"level_mm", "water_level_mm", "wet_band_mm"});
  basin["oneOf"] =
      Json::array({Json{{"required", {"water_level_mm"}}}, Json{{"required", {"level_mm"}}}});
  auto place = command("place",
                       {{"position_mm", array(axis, 3, 3)},
                        {"prefab", token},
                        {"end_mm", array(axis, 3, 3)},
                        {"replace_id", token},
                        {"anchor", {{"type", "string"}, {"const", "ground"}}}},
                       {"end_mm", "replace_id", "anchor"});
  place["if"] = {{"properties", {{"prefab", {{"const", "timber-bridge"}}}}}};
  place["then"] = {{"required", {"end_mm"}}};
  place["else"] = {{"not", {{"required", {"end_mm"}}}}};
  place["dependentSchemas"] = {
      {"anchor", {{"properties", {{"prefab", {{"const", "jolt-ball"}}}}}}},
      {"replace_id", {{"properties", {{"prefab", {{"const", "jolt-ball"}}}}}}}};
  Json commands = Json::array(
      {sculpt, basin,
       command("lake.level", {{"lake_id", token}, {"water_level_mm", integer(-16000, 0)}}),
       command("path",
               {{"points_mm", array(point, 2, 128)},
                {"width_mm", integer(1500, 32000)},
                {"replace_id", token}},
               {"replace_id"}),
       place});
  for (const auto op : {"play", "stop", "undo", "redo"}) {
    commands.push_back(command(op, Json::object()));
  }
  const Json reference = {{"$ref", "#/$defs/command"}};
  const Json scene =
      object({{"schema", version},
              {"generator", integer(1, 2)},
              {"seed", integer(0, max_tick)},
              {"revision", integer(0, max_commands)},
              {"tick", tick},
              {"base_world_hash", {{"type", "string"}, {"enum", {base_hash(1), base_hash(2)}}}},
              {"commands", array(reference, 0, max_commands)},
              {"command_ticks", array(tick, 0, max_commands)}},
             {"generator", "seed", "revision", "base_world_hash", "tick", "command_ticks"});
  const Json event = object({{"tick", tick}, {"command", reference}});
  const Json inputs = object({{"schema", version}, {"events", array(event, 0, max_commands)}});
  return {{"$schema", "https://json-schema.org/draft/2020-12/schema"},
          {"$defs", {{"command", {{"oneOf", commands}}}, {"scene", scene}, {"inputs", inputs}}},
          {"oneOf", Json::array({reference, Json{{"$ref", "#/$defs/scene"}},
                                 Json{{"$ref", "#/$defs/inputs"}}})}};
}

const Json& contract() {
  static const Json value = make_schema();
  return value;
}

struct Rejection final : std::exception {
  explicit Rejection(Status reason) : status(std::move(reason)) {}
  [[nodiscard]] const char* what() const noexcept override {
    return status.message.c_str();
  }
  Status status;
};

[[noreturn]] void reject(std::string code, std::string pointer, std::string message) {
  throw Rejection{{2, std::move(code), std::move(message), std::move(pointer), {}}};
}

std::string escape_key(const std::string& key) {
  std::string result;
  for (char c : key) {
    if (c == '~') {
      result += "~0";
    } else if (c == '/') {
      result += "~1";
    } else {
      result += c;
    }
  }
  return result;
}

bool token_matches(const std::string& value) {
  const auto alnum = [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  };
  return !value.empty() && value.size() <= 64 && alnum(value.front()) &&
         std::all_of(value.begin(), value.end(),
                     [alnum](char c) { return alnum(c) || c == '.' || c == '_' || c == '-'; });
}

// Only the built-in contract is interpreted. JSON Schema treats 1.0 as integral; the
// wire format additionally requires an actual integer token (no decimal or exponent).
void validate(const Json& value, const Json& spec, const std::string& pointer) {
  if (spec.contains("$ref") || !spec.contains("type")) {
    if (!value.is_object() || !value.contains("op") || !value.at("op").is_string()) {
      reject("INVALID_OP", pointer + "/op", "Expected an operation name");
    }
    const auto& variants = contract().at("$defs").at("command").at("oneOf");
    for (const auto& variant : variants) {
      if (value.at("op") == variant.at("properties").at("op").at("const")) {
        try {
          validate(value, variant, pointer);
        } catch (Rejection& error) {
          if (value.contains("id") && value.at("id").is_string()) {
            error.status.op_id = value.at("id").get<std::string>();
          }
          throw;
        }
        return;
      }
    }
    reject("INVALID_OP", pointer + "/op", "Unsupported operation");
  }
  const auto& type = spec.at("type");
  if (type == "object") {
    if (!value.is_object()) {
      reject("INVALID_TYPE", pointer, "Expected an object");
    }
    const auto& properties = spec.at("properties");
    for (const auto& field : spec.at("required")) {
      const auto& key = field.get_ref<const std::string&>();
      if (!value.contains(key)) {
        reject("MISSING_FIELD", std::string(pointer).append("/").append(key),
               "Missing required field");
      }
    }
    for (const auto& [key, child] : value.items()) {
      if (!properties.contains(key)) {
        reject("UNKNOWN_FIELD", pointer + "/" + escape_key(key), "Unknown field");
      }
      validate(child, properties.at(key), std::string(pointer).append("/").append(key));
    }
    if (value.contains("op") && value.at("op") == "lake" &&
        value.contains("level_mm") == value.contains("water_level_mm")) {
      reject("INVALID_LEVEL", pointer + "/water_level_mm", "Specify exactly one water level");
    }
    if (value.contains("profile") && value.at("profile") == "crater" && value.at("delta_mm") >= 0) {
      reject("INVALID_CRATER", pointer + "/delta_mm", "Crater depth requires a negative delta");
    }
  } else if (type == "array") {
    if (!value.is_array() || value.size() < spec.at("minItems").get<std::size_t>() ||
        value.size() > spec.at("maxItems").get<std::size_t>()) {
      reject("INVALID_ARRAY", pointer, "Expected an array within the declared bounds");
    }
    for (std::size_t i = 0; i < value.size(); ++i) {
      validate(value[i], spec.at("items"), pointer + "/" + std::to_string(i));
    }
  } else if (type == "integer") {
    if (!value.is_number_integer() ||
        (value.is_number_unsigned() && value.get<std::uint64_t>() > max_tick)) {
      reject("INVALID_INTEGER", pointer, "Expected a bounded integer token");
    }
    if (spec.contains("minimum") && (value < spec.at("minimum") || value > spec.at("maximum"))) {
      reject("OUT_OF_RANGE", pointer, "Integer outside the declared range");
    }
  } else if (!value.is_string() ||
             (spec.contains("pattern") && !token_matches(value.get_ref<const std::string&>()))) {
    reject("INVALID_STRING", pointer, "Invalid string or identifier");
  }
  if ((spec.contains("const") && value != spec.at("const")) ||
      (spec.contains("not") && value == spec.at("not").at("const")) ||
      (spec.contains("enum") &&
       std::find(spec.at("enum").begin(), spec.at("enum").end(), value) == spec.at("enum").end())) {
    reject("INVALID_VALUE", pointer, "Value is not allowed by this schema");
  }
}

Point point_mm(const Json& point) {
  return {point.at(0).get<int>(), point.at(1).get<int>()};
}

Edit decode_edit(const Json& value, const std::string& pointer) {
  const auto& op = value.at("op");
  if (op == "lake" || op == "terrain.stroke") {
    const bool lake = op == "lake";
    const auto profile = value.value("profile", "plain");
    Brush brush{point_mm(value.at("center_mm")),
                value.at("radius_mm").get<int>(),
                lake ? -value.at("depth_mm").get<int>() : value.at("delta_mm").get<int>(),
                value.at("falloff") == "smooth",
                lake ? std::optional<int>{value.contains("water_level_mm")
                                              ? value.at("water_level_mm").get<int>()
                                              : value.at("level_mm").get<int>()}
                     : std::nullopt,
                value.value("wet_band_mm", 350),
                profile == "crater" ? Profile::Crater
                                    : (profile == "ridge" ? Profile::Ridge : Profile::Plain),
                {}};
    if (value.contains("trail_mm")) {
      auto previous = brush.center;
      for (const auto& pair : value.at("trail_mm")) {
        const auto point = point_mm(pair);
        if (previous == point) {
          reject("DEGENERATE_STROKE", pointer + "/trail_mm/" + std::to_string(brush.trail.size()),
                 "Consecutive samples must differ");
        }
        brush.trail.push_back(point);
        previous = point;
      }
    }
    return brush;
  }
  if (op == "lake.level") {
    return WaterLevel{value.at("lake_id").get<std::string>(),
                      value.at("water_level_mm").get<int>()};
  }
  if (op == "path") {
    Route route;
    route.width = value.at("width_mm").get<int>();
    for (const auto& point : value.at("points_mm")) {
      const Point next = point_mm(point);
      if (!route.points.empty() && route.points.back() == next) {
        reject("DEGENERATE_PATH", pointer + "/points_mm/" + std::to_string(route.points.size()),
               "Consecutive points must differ");
      }
      route.points.push_back(next);
    }
    return route;
  }
  if (op == "place") {
    const auto vector = [](const Json& p) {
      return Vec3{meters(p.at(0).get<int>()), meters(p.at(1).get<int>()),
                  meters(p.at(2).get<int>())};
    };
    const auto prefab = value.at("prefab").get<std::string>();
    if ((prefab == "timber-bridge") != value.contains("end_mm")) {
      reject("INVALID_BRIDGE", pointer + "/end_mm", "Only a bridge needs a second bank");
    }
    if (prefab != "jolt-ball" && (value.contains("anchor") || value.contains("replace_id"))) {
      reject("INVALID_PLACEMENT", pointer + "/prefab", "Only the rolling ball can be repositioned");
    }
    return Placement{value.value("replace_id", value.at("id").get<std::string>()),
                     prefab,
                     vector(value.at("position_mm")),
                     {},
                     value.contains("end_mm") ? vector(value.at("end_mm")) : Vec3{},
                     value.contains("anchor")};
  }
  if (op == "play") {
    return Control::Play;
  }
  if (op == "stop") {
    return Control::Stop;
  }
  return op == "undo" ? Control::Undo : Control::Redo;
}

Command decode(const Json& value, const std::string& pointer, std::uint64_t tick) {
  return {value.at("id").get<std::string>(), value.dump(), decode_edit(value, pointer), tick,
          value.value("replace_id", "")};
}

template <class Accept> Status parse(std::string_view text, std::string_view kind, Accept accept) {
  if (text.size() > max_file_size) {
    return {4, "INPUT_BUDGET", "Input exceeds 4 MiB", {}, {}};
  }
  try {
    if (text.find('\0') != std::string_view::npos) {
      reject("INVALID_JSON", {}, "Unexpected NUL");
    }
    std::vector<std::unordered_set<std::string>> keys;
    const auto check = [&keys](int depth, Json::parse_event_t event, const Json& value) {
      if (depth > 16) {
        reject("INVALID_JSON", {}, "Excessive nesting");
      }
      if (event == Json::parse_event_t::object_start) {
        keys.emplace_back();
      } else if (event == Json::parse_event_t::object_end) {
        keys.pop_back();
      } else if (event == Json::parse_event_t::key &&
                 !keys.back().insert(value.get<std::string>()).second) {
        reject("DUPLICATE_KEY", {}, "Duplicate object key");
      }
      return true;
    };
    const auto root = Json::parse(text, check);
    validate(root, contract().at("$defs").at(kind), {});
    accept(root);
    return {};
  } catch (Rejection& error) {
    return std::move(error.status);
  } catch (const Json::exception&) {
    return {2, "INVALID_JSON", "Malformed UTF-8 JSON", {}, {}};
  }
}

} // namespace

Status schema(std::string& schema_json) noexcept {
  try {
    schema_json = contract().dump();
    return {};
  } catch (...) {
    return {3, "SCHEMA_ERROR", {}, {}, {}};
  }
}

namespace detail {

Status parse_command(std::string_view text, Command& command) {
  return parse(text, "command", [&command](const Json& root) { command = decode(root, {}, 0); });
}

Status parse_scene(std::string_view text, Scene& scene) {
  return parse(text, "scene", [&scene](const Json& root) {
    scene.tick = root.value("tick", std::uint64_t{});
    scene.generator = {root.value("generator", 1U), root.value("seed", 0U)};
    if (root.contains("base_world_hash") &&
        root.at("base_world_hash") != base_hash(scene.generator.version)) {
      reject("BASE_MISMATCH", "/base_world_hash", "Base fingerprint does not match generator");
    }
    const auto& commands = root.at("commands");
    if (root.contains("revision") && root.at("revision") != commands.size()) {
      reject("REVISION_CONFLICT", "/revision", "Expected one revision per command");
    }
    const bool timed = root.contains("command_ticks");
    if (timed && root.at("command_ticks").size() != commands.size()) {
      reject("INVALID_TIMELINE", "/command_ticks", "One tick per command is required");
    }
    std::uint64_t previous = 0;
    for (std::size_t i = 0; i < commands.size(); ++i) {
      const auto tick = timed ? root.at("command_ticks").at(i).get<std::uint64_t>() : 0U;
      if (tick < previous || tick > scene.tick) {
        reject("INVALID_TIMELINE", "/command_ticks/" + std::to_string(i),
               "Expected nondecreasing ticks within the scene");
      }
      scene.commands.push_back(decode(commands[i], "/commands/" + std::to_string(i), tick));
      previous = tick;
    }
  });
}

Status parse_inputs(std::string_view text, std::vector<Command>& commands) {
  return parse(text, "inputs", [&commands](const Json& root) {
    for (const auto& event : root.at("events")) {
      const auto i = std::to_string(commands.size());
      const auto tick = event.at("tick").get<std::uint64_t>();
      if (!commands.empty() && tick < commands.back().tick) {
        reject("INVALID_TIMELINE", "/events/" + i + "/tick", "Expected nondecreasing ticks");
      }
      commands.push_back(decode(event.at("command"), "/events/" + i + "/command", tick));
    }
  });
}

} // namespace detail
} // namespace wind::world
