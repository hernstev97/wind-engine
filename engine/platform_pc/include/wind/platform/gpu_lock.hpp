#pragma once

namespace wind::platform {

// One inode for all processes and sessions. Hold until after the last GPU call.
class GpuLock final {
public:
  GpuLock() noexcept;
  ~GpuLock();

  GpuLock(const GpuLock&) = delete;
  GpuLock& operator=(const GpuLock&) = delete;
  GpuLock(GpuLock&&) = delete;
  GpuLock& operator=(GpuLock&&) = delete;

  [[nodiscard]] bool held() const noexcept {
    return fd_ >= 0;
  }
  [[nodiscard]] bool busy() const noexcept {
    return busy_;
  }

private:
  int fd_{-1};
  bool busy_{};
};
} // namespace wind::platform
