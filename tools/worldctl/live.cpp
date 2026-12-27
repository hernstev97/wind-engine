#include "live.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <wind/platform/channel.hpp>

namespace wind::cli {
namespace {
struct Connection {
  int fd{socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)};
  ~Connection() {
    if (fd >= 0) {
      close(fd);
    }
  }
};
} // namespace

world::Status live(std::string_view endpoint, std::span<const std::string_view> args,
                   std::optional<std::uint32_t> revision, std::optional<std::uint32_t> generation,
                   nlohmann::json& reply) {
  using Json = nlohmann::json;
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (endpoint.empty() || endpoint.size() >= sizeof(address.sun_path)) {
    return {2, "INVALID_SOCKET", "Expected a local socket pathname", {}, {}};
  }
  std::string packet;
  if (args.size() == 1 && args[0] == "status" && !revision && !generation) {
    packet = R"({"schema":1,"query":"status"})";
  } else if ((args.size() == 2 || (args.size() == 3 && args[1] == "--command")) &&
             args[0] == "apply") {
    if (!revision) {
      return {2,
              "REVISION_REQUIRED",
              "Use --if-revision with the current live revision",
              "/revision",
              {}};
    }
    const std::filesystem::path file(args.back());
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
      return {5, "MISSING_FILE", "Expected a readable command file", {}, {}};
    }
    std::ifstream input(file, std::ios::binary);
    std::array<char, platform::packet_limit> buffer;
    input.read(buffer.data(), buffer.size());
    if (!input.eof() || input.bad()) {
      return {input.bad() ? 5 : 4,
              input.bad() ? "READ_FAILED" : "INPUT_BUDGET",
              "Expected a command under 64 KiB",
              {},
              {}};
    }
    // Preserve the exact JSON tokens, including duplicate keys and invalid
    // integer spellings. Only the editor's World may interpret this command.
    const std::string command(buffer.data(), static_cast<std::size_t>(input.gcount()));
    try {
      Json request{{"schema", 1}, {"if_revision", *revision}, {"command_json", command}};
      if (generation) {
        request["if_generation"] = *generation;
      }
      packet = request.dump();
    } catch (const Json::exception&) {
      return {2, "INVALID_JSON", "Expected a UTF-8 command", {}, {}};
    }
    if (packet.size() > platform::packet_limit) {
      return {4, "INPUT_BUDGET", "Local packet exceeds 64 KiB", {}, {}};
    }
  } else {
    return {2,
            "USAGE",
            "Use --ipc SOCKET status or --ipc SOCKET apply COMMAND --if-revision N",
            {},
            {}};
  }

  std::ranges::copy(endpoint, address.sun_path);
  struct stat info{};
  const Connection connection;
  const int fd = connection.fd;
  ucred identity{};
  socklen_t bytes = sizeof(identity);
  if (fd < 0 || lstat(address.sun_path, &info) != 0 || !S_ISSOCK(info.st_mode) ||
      info.st_uid != geteuid() ||
      connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
      getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &identity, &bytes) != 0 ||
      bytes != sizeof(identity) || identity.uid != geteuid()) {
    return {5, "IPC_UNAVAILABLE", "Cannot reach a local editor owned by this user", {}, {}};
  }
  pollfd wait{fd, POLLIN, 0};
  if (send(fd, packet.data(), packet.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(packet.size()) ||
      poll(&wait, 1, 4000) <= 0) {
    return {5, "IPC_TIMEOUT", "Check the live revision before retrying", {}, {}};
  }
  std::array<char, platform::packet_limit> buffer;
  const auto count = recv(fd, buffer.data(), buffer.size(), MSG_TRUNC);
  if (count > 0 && static_cast<std::size_t>(count) <= buffer.size()) {
    try {
      auto data = Json::parse(buffer.data(), buffer.data() + count);
      if (data.at("schema") == 1 && data.at("revision").is_number_unsigned() &&
          data.at("world_hash").is_string() && data.at("exit_code").is_number_unsigned() &&
          data.at("exit_code") <= 5) {
        world::Status result{data.at("exit_code").get<int>(), data.at("code").get<std::string>(),
                             data.value("message", ""), data.value("pointer", ""),
                             data.value("op_id", "")};
        reply = std::move(data);
        return result;
      }
    } catch (const Json::exception&) {
      return {5, "IPC_PROTOCOL", "Malformed editor acknowledgement", {}, {}};
    }
  }
  return {5, "IPC_PROTOCOL", "No valid editor acknowledgement", {}, {}};
}
} // namespace wind::cli
