#include <algorithm>
#include <chrono>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <wind/platform/channel.hpp>

namespace wind::platform {
namespace {
void release(int& fd) {
  if (fd >= 0) {
    close(std::exchange(fd, -1));
  }
}
} // namespace

Channel::~Channel() {
  release(current_);
  for (auto& peer : peers_) {
    release(peer.fd);
  }
  release(listener_);
  struct stat info{};
  if (!bound_.empty() && lstat(bound_.c_str(), &info) == 0 && S_ISSOCK(info.st_mode) &&
      info.st_dev == device_ && info.st_ino == inode_) {
    unlink(bound_.c_str());
  }
}

bool Channel::listen(const std::filesystem::path& path) {
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  if (listener_ >= 0 || path.empty() || path.native().size() >= sizeof(address.sun_path)) {
    return false;
  }
  std::ranges::copy(path.native(), address.sun_path);
  listener_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  // Never unlink an existing path, even when it looks like a stale endpoint.
  if (listener_ < 0 ||
      bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
    return false;
  }
  struct stat info{};
  if (lstat(path.c_str(), &info) != 0 || !S_ISSOCK(info.st_mode) || info.st_uid != geteuid()) {
    return false;
  }
  bound_ = path;
  inode_ = info.st_ino;
  device_ = info.st_dev;
  return chmod(path.c_str(), 0600) == 0 &&
         ::listen(listener_, static_cast<int>(peers_.size())) == 0;
}

std::optional<std::string> Channel::receive() {
  if (listener_ < 0 || current_ >= 0) {
    return {};
  }
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  bool accepting = true;
  for (auto& peer : peers_) {
    if (peer.fd >= 0 && now >= peer.deadline) {
      release(peer.fd);
    }
    if (peer.fd < 0 && accepting) {
      peer.fd = accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
      if (peer.fd < 0) {
        accepting = false;
        continue;
      }
      ucred identity{};
      socklen_t bytes = sizeof(identity);
      if (getsockopt(peer.fd, SOL_SOCKET, SO_PEERCRED, &identity, &bytes) != 0 ||
          bytes != sizeof(identity) || identity.uid != geteuid()) {
        release(peer.fd);
        continue;
      }
      peer.deadline = now + std::chrono::seconds(2);
    }
    if (peer.fd < 0) {
      continue;
    }
    std::array<char, packet_limit> buffer;
    const auto n = recv(peer.fd, buffer.data(), buffer.size(), MSG_TRUNC | MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
      continue;
    }
    if (n <= 0) {
      release(peer.fd);
      continue;
    }
    current_ = std::exchange(peer.fd, -1);
    // Oversized datagrams must never execute a valid-looking prefix.
    if (static_cast<std::size_t>(n) > buffer.size()) {
      return std::string{};
    }
    return std::string(buffer.data(), static_cast<std::size_t>(n));
  }
  return {};
}

void Channel::reply(std::string_view packet) noexcept {
  if (current_ >= 0) {
    (void)send(current_, packet.data(), packet.size(), MSG_DONTWAIT | MSG_NOSIGNAL);
    release(current_);
  }
}
} // namespace wind::platform
