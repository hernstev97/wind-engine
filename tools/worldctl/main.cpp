#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <wind/world/world.hpp>

namespace {

using wind::world::Status;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Args = std::span<const std::string_view>;

bool same_file(std::string_view a, std::string_view b) {
  std::error_code error;
  return a == b || std::filesystem::equivalent(a, b, error);
}

Status usage() {
  return {2, "USAGE", "Use schema --json, validate, apply, inspect, or replay", {}, {}};
}

struct Invocation {
  wind::world::World world;
  std::string_view file;
  std::string_view report;
  Json details = Json::object();

  [[nodiscard]] Status apply(Args args) {
    const bool flags = args.size() == 6 && args[2] == "--command" && args[4] == "--out";
    const bool positional = (args.size() == 3 || (args.size() == 5 && args[3] == "--out")) &&
                            !args[2].starts_with("--");
    if (!flags && !positional) {
      return usage();
    }
    const auto command = flags ? args[3] : args[2];
    const auto output = args.size() == 3 ? args[1] : args.back();
    if (same_file(output, command)) {
      return {2, "OUTPUT_CONFLICT", "Refusing to overwrite the input command", {}, {}};
    }
    if (auto loaded = world.load_file(file); !loaded) {
      return loaded;
    }
    file = command;
    auto result = world.apply_file(command);
    if (!result) {
      return result;
    }
    file = output;
    if (auto saved = world.save_file(output); !saved) {
      saved.op_id = std::move(result.op_id);
      return saved;
    }
    return result;
  }

  [[nodiscard]] Status replay(Args args) {
    if (args.size() != 8 || args[2] != "--inputs" || args[4] != "--ticks" ||
        args[6] != "--report") {
      return usage();
    }
    std::uint64_t tick{};
    const auto* first = args[5].data();
    const auto* end = first + args[5].size();
    const auto parsed = std::from_chars(first, end, tick);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
      return {2, "INVALID_TICK", "Expected a nonnegative tick", "/tick", {}};
    }
    if (same_file(args[7], args[1]) || same_file(args[7], args[3])) {
      return {2, "OUTPUT_CONFLICT", "Refusing to overwrite a replay input", {}, {}};
    }
    if (auto loaded = world.load_file(file); !loaded) {
      return loaded;
    }
    file = args[3];
    auto result = world.replay_file(file, tick);
    if (result) {
      report = args[7];
      file = args[1];
    }
    return result;
  }

  [[nodiscard]] Status run(Args args) {
    if (args.size() < 2) {
      return usage();
    }
    if (args[0] == "schema" && args.size() == 2 && args[1] == "--json") {
      std::string text;
      auto result = wind::world::schema(text);
      if (result) {
        details["contract"] = Json::parse(text);
      }
      return result;
    }
    file = args[1];
    if (args[0] == "validate" && args.size() == 2) {
      return world.load_file(file);
    }
    if (args[0] == "apply") {
      return apply(args);
    }
    if (args[0] == "inspect" && args.size() == 4 && args[2] == "--id") {
      if (auto loaded = world.load_file(file); !loaded) {
        return loaded;
      }
      std::string text;
      auto result = world.inspect(args[3], text);
      if (result) {
        details["command"] = Json::parse(text);
      }
      return result;
    }
    if (args[0] == "replay") {
      return replay(args);
    }
    return usage();
  }

  [[nodiscard]] std::string output(const Status& result, Clock::time_point start) const {
    const auto snapshot = world.snapshot();
    const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
    Json response = {{"schema", 1},
                     {"status", result ? "ok" : "error"},
                     {"code", result.code},
                     {"exit_code", result.exit_code},
                     {"file", file},
                     {"pointer", result.pointer},
                     {"op_id", result.op_id},
                     {"tick", snapshot ? snapshot->tick : 0U},
                     {"world_hash", snapshot ? snapshot->world_hash : ""},
                     {"elapsed_ms", elapsed.count()}};
    if (snapshot) {
      response["playing"] = snapshot->playing;
      response["placement_count"] = snapshot->placements.size();
    }
    response.update(details);
    return response.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
  }
};

} // namespace

int main(int argc, char** argv) {
  const auto start = Clock::now();
  try {
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) {
      args.emplace_back(argv[i]);
    }
    Invocation invocation;
    auto result = invocation.run(args);
    auto text = invocation.output(result, start);
    if (!invocation.report.empty()) {
      if (auto saved = wind::world::save_atomic(invocation.report, text); !saved) {
        result = std::move(saved);
        invocation.file = invocation.report;
        text = invocation.output(result, start);
      }
    }
    if (!result) {
      std::cerr << result.message << '\n';
    }
    std::cout << text;
    return result.exit_code;
  } catch (...) {
    const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
    std::cerr << "Unexpected command failure\n";
    std::cout
        << R"({"schema":1,"status":"error","code":"CLI_FAILURE","exit_code":3,"file":"","pointer":"","op_id":"","tick":0,"world_hash":"","elapsed_ms":)"
        << elapsed.count() << "}" << '\n';
    return 3;
  }
}
