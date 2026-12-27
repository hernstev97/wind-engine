#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace wind::platform {

// Keep the socket in the caller's directory even in deeply nested worktrees.
// The Linux path through the open directory is local to bind/connect. It
// neither changes the working directory nor creates a shared alias on disk.
class SocketPath final {
public:
  explicit SocketPath(const std::filesystem::path& path) {
    if (!path.has_filename()) {
      return;
    }
    if (path.native().size() < sizeof(address_.sun_path)) {
      std::ranges::copy(path.native(), address_.sun_path);
    } else {
      const auto name = path.filename();
      directory_ = open(path.parent_path().c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
      if (directory_ < 0) {
        return;
      }
      const auto length = std::snprintf(address_.sun_path, sizeof(address_.sun_path),
                                        "/proc/self/fd/%d/%s", directory_, name.c_str());
      if (length < 0 || static_cast<std::size_t>(length) >= sizeof(address_.sun_path)) {
        return;
      }
    }
    address_.sun_family = AF_UNIX;
  }
  ~SocketPath() {
    if (directory_ >= 0) {
      close(directory_);
    }
  }
  SocketPath(const SocketPath&) = delete;
  SocketPath& operator=(const SocketPath&) = delete;

  [[nodiscard]] const sockaddr_un& address() const noexcept {
    return address_;
  }

private:
  sockaddr_un address_{};
  int directory_{-1};
};
} // namespace wind::platform
