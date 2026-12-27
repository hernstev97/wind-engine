#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wind/platform/gpu_lock.hpp>

namespace wind::platform {

GpuLock::GpuLock() noexcept {
  // A fixed system temp path also covers competing users with different XDG_RUNTIME_DIR.
  // Never truncate or unlink the file. A replacement inode would break exclusion.
  constexpr auto path = "/tmp/wind-engine-gpu.lock";
  constexpr unsigned flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
  // Linux protected_regular can deny O_CREAT on another user's existing file in /tmp.
  int fd = open(path, flags);
  if (fd < 0 && errno == ENOENT) {
    fd = open(path, static_cast<int>(flags | O_CREAT | O_EXCL), 0644);
    if (fd < 0 && errno == EEXIST) {
      fd = open(path, flags);
    }
  }
  if (fd < 0) {
    return;
  }
  struct stat info{};
  if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_nlink == 1) {
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
      fd_ = fd;
      return;
    }
    busy_ = errno == EWOULDBLOCK;
  }
  close(fd);
}

GpuLock::~GpuLock() {
  if (held()) {
    close(fd_);
  }
}

} // namespace wind::platform
