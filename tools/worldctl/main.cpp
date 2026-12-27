#include "fingerprint.hpp"
#include "live.hpp"

#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
#include <wind/placement/layout.hpp>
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

// Lock a stable inode across the complete load/check/rename cycle. Locking
// the scene file itself would lose exclusion on the first atomic rename.
class DirectoryLock {
public:
  explicit DirectoryLock(const std::filesystem::path& output) {
    const auto parent = output.has_parent_path() ? output.parent_path() : ".";
    fd_ = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd_ >= 0) {
      while (::flock(fd_, LOCK_EX) != 0) {
        if (errno != EINTR) {
          ::close(fd_);
          fd_ = -1;
          break;
        }
      }
    }
  }
  ~DirectoryLock() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }
  DirectoryLock(const DirectoryLock&) = delete;
  DirectoryLock& operator=(const DirectoryLock&) = delete;
  [[nodiscard]] bool held() const {
    return fd_ >= 0;
  }

private:
  int fd_{-1};
};

// Independently identify the *produced* geometry across process restarts.
std::string mesh_hash(const wind::world::TerrainChunkMesh& mesh) {
  using namespace wind::world;
  static_assert(std::endian::native == std::endian::little && sizeof(Vec3) == 12 &&
                sizeof(Triangle) == 16 && sizeof(WaterVertex) == 16 && sizeof(ShoreSample) == 4);
  wind::Fingerprint hash;
  hash.append(std::to_string(mesh.id));
  const auto plane = [&hash](const auto& data) {
    hash.append("/" + std::to_string(data.size()) + "/");
    hash.update(std::as_bytes(std::span(data)));
  };
  plane(mesh.positions);
  plane(mesh.normals);
  plane(mesh.triangles);
  plane(mesh.shore);
  plane(mesh.water);
  return hash.result();
}

struct Invocation {
  wind::world::World world;
  std::shared_ptr<const wind::world::Snapshot> accepted;
  std::string_view file;
  std::string_view report;
  Json details = Json::object();
  std::optional<std::uint32_t> expected_revision;

  [[nodiscard]] Status layout() {
    wind::placement::Layout design;
    if (auto result = design.build(*world.snapshot()); !result) {
      return result;
    }
    accepted = world.snapshot();
    details["paths"] = design.paths.size();
    details["crossings"] = design.crossings.size();
    return {};
  }

  [[nodiscard]] Status load() {
    auto result = world.load_file(file);
    if (result && expected_revision && *expected_revision != world.snapshot()->revision) {
      return {2, "REVISION_CONFLICT", "The source revision changed", "/revision", {}};
    }
    return result ? layout() : result;
  }

  [[nodiscard]] Status apply(Args args) {
    const bool flags =
        (args.size() == 4 || (args.size() == 6 && args[4] == "--out")) && args[2] == "--command";
    const bool positional = (args.size() == 3 || (args.size() == 5 && args[3] == "--out")) &&
                            !args[2].starts_with("--");
    if (!flags && !positional) {
      return usage();
    }
    const auto command = flags ? args[3] : args[2];
    const auto output = args.size() <= 4 ? args[1] : args.back();
    if (same_file(output, command)) {
      return {2, "OUTPUT_CONFLICT", "Refusing to overwrite the input command", {}, {}};
    }
    const DirectoryLock lock(output);
    if (!lock.held()) {
      return {5, "WRITE_FAILED", "Could not lock destination directory", {}, {}};
    }
    if (auto loaded = load(); !loaded) {
      return loaded;
    }
    file = command;
    auto result = world.apply_file(command);
    if (!result) {
      return result;
    }
    if (auto status = layout(); !status) {
      return status;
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
    if (auto loaded = load(); !loaded) {
      return loaded;
    }
    file = args[3];
    auto result = world.replay_file(file, tick);
    if (result) {
      result = layout();
    }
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
    std::optional<std::uint32_t> generation;
    while (args.size() >= 4) {
      const auto option = args[args.size() - 2];
      const bool live_guard = args[0] == "--ipc" && option == "--if-generation";
      if (!live_guard && option != "--if-revision") {
        break;
      }
      auto& expected = live_guard ? generation : expected_revision;
      const auto token = args.back();
      std::uint32_t revision{};
      const auto* first = token.data();
      const auto* end = first + token.size();
      const auto parsed = std::from_chars(first, end, revision);
      if (expected || parsed.ec != std::errc{} || parsed.ptr != end) {
        return {2, "INVALID_REVISION", "Expected a single unsigned precondition", "/revision", {}};
      }
      expected = revision;
      args = args.first(args.size() - 2);
    }
    if (args[0] == "--ipc") {
      return wind::cli::live(file, args.subspan(2), expected_revision, generation, details);
    }
    if (args[0] == "validate" && args.size() == 2) {
      return load();
    }
    if (args[0] == "apply") {
      return apply(args);
    }
    if (args[0] == "inspect" && args.size() == 4 && args[2] == "--id") {
      if (auto loaded = load(); !loaded) {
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
    const auto snapshot = accepted ? accepted : world.snapshot();
    Json response = {{"schema", 1},
                     {"status", result ? "ok" : "error"},
                     {"code", result.code},
                     {"exit_code", result.exit_code},
                     {"file", file},
                     {"pointer", result.pointer},
                     {"op_id", result.op_id},
                     {"tick", snapshot ? snapshot->tick : 0U},
                     {"world_hash", snapshot ? snapshot->world_hash : ""}};
    if (snapshot) {
      response["revision"] = snapshot->revision;
      response["seed"] = snapshot->seed;
      for (const auto& chunk : snapshot->chunks) {
        response["mesh_hashes"].push_back(mesh_hash(*chunk));
      }
      response["playing"] = snapshot->playing;
      response["placement_count"] = snapshot->placements.size();
    }
    response.update(details);
    response["elapsed_ms"] =
        std::chrono::duration<double, std::milli>(Clock::now() - start).count();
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
