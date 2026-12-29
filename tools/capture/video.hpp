#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <sys/types.h>

namespace wind::capture {

// Linux encoder pipe. No shell, display server, hardware codec or desktop capture.
class Video final {
public:
  Video() = default;
  ~Video();
  Video(const Video&) = delete;
  Video& operator=(const Video&) = delete;
  Video(Video&&) = delete;
  Video& operator=(Video&&) = delete;

  void open(const std::filesystem::path& path, std::uint32_t rows, unsigned fps);
  void frame(std::span<const std::uint32_t> pixels) const;
  void finish();

private:
  [[nodiscard]] bool close_encoder() noexcept;
  int pipe_{-1};
  pid_t pid_{-1};
};
} // namespace wind::capture
