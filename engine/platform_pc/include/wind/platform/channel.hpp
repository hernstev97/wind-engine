#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace wind::platform {

inline constexpr std::size_t packet_limit = std::size_t{64} * 1024;

// Explicit local endpoint, polled by the owner at frame boundaries. One packet
// per connection, so a client that sends a partial command cannot block the UI.
class Channel final {
public:
  Channel() = default;
  ~Channel();
  Channel(const Channel&) = delete;
  Channel& operator=(const Channel&) = delete;
  [[nodiscard]] bool listen(const std::filesystem::path& path);
  [[nodiscard]] std::optional<std::string> receive();
  void reply(std::string_view packet) noexcept;

private:
  struct Peer {
    int fd{-1};
    std::chrono::steady_clock::time_point deadline{};
  };
  std::array<Peer, 8> peers_;
  int listener_{-1}, current_{-1};
  std::filesystem::path bound_;
  std::uint64_t device_{}, inode_{};
};

} // namespace wind::platform
