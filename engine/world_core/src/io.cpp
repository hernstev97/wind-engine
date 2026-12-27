#include "model.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace wind::world {
namespace {

template <class Process>
Status read_file(const std::filesystem::path& file, Process process) noexcept {
  try {
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
      return {5, "MISSING_FILE", "Expected a readable regular file", {}, {}};
    }
    const auto size = std::filesystem::file_size(file, error);
    if (error) {
      return {5, "READ_FAILED", "Could not determine file size", {}, {}};
    }
    if (size > detail::max_file_size) {
      return {4, "INPUT_BUDGET", "Input exceeds 4 MiB", {}, {}};
    }
    std::ifstream input(file, std::ios::binary);
    std::string text(static_cast<std::size_t>(size), '\0');
    if (!input.read(text.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
      return {5, "READ_FAILED", "File unavailable or changed during read", {}, {}};
    }
    return process(text);
  } catch (const std::bad_alloc&) {
    return {4, "CPU_BUDGET", {}, {}, {}};
  } catch (...) {
    return {5, "READ_FAILED", {}, {}, {}};
  }
}

// A unique file in the destination directory keeps the rename on one filesystem.
class PendingSave {
public:
  explicit PendingSave(const std::filesystem::path& directory)
      : name_((directory / ".wind-XXXXXX").string()), fd_(::mkstemp(name_.data())) {
    if (fd_ == -1) {
      name_.clear();
    }
  }

  PendingSave(const PendingSave&) = delete;
  PendingSave& operator=(const PendingSave&) = delete;

  ~PendingSave() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
    if (!name_.empty()) {
      ::unlink(name_.c_str());
    }
  }

  [[nodiscard]] bool commit(const std::filesystem::path& file, std::string_view text) {
    if (fd_ < 0) {
      return false;
    }
    while (!text.empty()) {
      const auto written = ::write(fd_, text.data(), text.size());
      if (written < 0 && errno == EINTR) {
        continue;
      }
      if (written <= 0) {
        return false;
      }
      text.remove_prefix(static_cast<std::size_t>(written));
    }
    if (::fsync(fd_) != 0 || ::close(std::exchange(fd_, -1)) != 0 ||
        std::rename(name_.c_str(), file.c_str()) != 0) {
      return false;
    }
    name_.clear();
    return true;
  }

private:
  std::string name_;
  int fd_;
};

} // namespace

Status World::load_file(const std::filesystem::path& file) noexcept {
  return read_file(file, [this](std::string_view text) { return load(text); });
}

Status World::apply_file(const std::filesystem::path& file) noexcept {
  return read_file(file, [this](std::string_view text) { return apply(text); });
}

Status World::replay_file(const std::filesystem::path& file, std::uint64_t target_tick) noexcept {
  return read_file(
      file, [this, target_tick](std::string_view text) { return replay(text, target_tick); });
}

Status save_atomic(const std::filesystem::path& file, std::string_view text) noexcept {
  try {
    PendingSave pending(file.parent_path());
    if (!pending.commit(file, text)) {
      return {5, "WRITE_FAILED", "Could not atomically replace destination", {}, {}};
    }
    return {};
  } catch (...) {
    return {5, "WRITE_FAILED", {}, {}, {}};
  }
}

Status World::save_file(const std::filesystem::path& file) const noexcept {
  std::string text;
  if (auto result = serialize(text); !result) {
    return result;
  }
  return save_atomic(file, text);
}

} // namespace wind::world
