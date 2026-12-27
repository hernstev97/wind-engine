#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <sys/inotify.h>
#include <unistd.h>
#include <wind/platform/watcher.hpp>

namespace wind::platform {

Watcher::~Watcher() {
  if (fd_ >= 0) {
    close(fd_);
  }
}

bool Watcher::add(const std::filesystem::path& file, std::uint32_t tag) {
  if (fd_ < 0) {
    fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd_ < 0) {
      return false;
    }
  }
  const auto parent = file.has_parent_path() ? file.parent_path() : ".";
  const auto wd = inotify_add_watch(fd_, parent.c_str(),
                                    IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE |
                                        IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
  if (wd < 0) {
    return false;
  }
  files_.push_back({wd, file.filename(), tag});
  return true;
}

std::uint32_t Watcher::changes() {
  std::uint32_t result{};
  if (fd_ < 0) {
    return result;
  }
  std::array<char, 16384> events;
  // Bound the work on the editor thread even if another tool is flooding
  // an unrelated file in the same directory.
  for (int batch = 0; batch < 4; ++batch) {
    const auto count = read(fd_, events.data(), events.size());
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      break;
    }
    std::size_t offset = 0;
    while (offset + sizeof(inotify_event) <= static_cast<std::size_t>(count)) {
      inotify_event event{};
      std::memcpy(&event, events.data() + offset, sizeof(event));
      offset += sizeof(event);
      for (const auto& file : files_) {
        if ((event.mask & IN_Q_OVERFLOW) ||
            (event.wd == file.wd && (!event.len || file.name.native() == events.data() + offset))) {
          result |= file.tag;
        }
      }
      offset += event.len;
    }
  }
  return result;
}
} // namespace wind::platform
