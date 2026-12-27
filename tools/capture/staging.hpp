#pragma once

#include "failure.hpp"

#include <cstdlib>
#include <filesystem>

namespace wind::capture {
class PendingDirectory {
public:
  explicit PendingDirectory(const std::filesystem::path& output) {
    if (output.empty() || output.filename().empty() || std::filesystem::exists(output)) {
      throw Failure{{2, "OUTPUT_EXISTS", "Use a fresh capture directory", {}, {}}};
    }
    const auto parent = output.parent_path();
    if (!parent.empty()) {
      std::filesystem::create_directories(parent);
    }
    auto name = (parent / ".wind-frame-XXXXXX").string();
    if (!mkdtemp(name.data())) {
      throw Failure{{5, "WRITE_FAILED", "Could not create capture staging directory", {}, {}}};
    }
    path_ = name;
  }
  ~PendingDirectory() {
    if (!path_.empty()) {
      std::error_code ignored;
      std::filesystem::remove_all(path_, ignored);
    }
  }
  PendingDirectory(const PendingDirectory&) = delete;
  PendingDirectory& operator=(const PendingDirectory&) = delete;
  PendingDirectory(PendingDirectory&&) = delete;
  PendingDirectory& operator=(PendingDirectory&&) = delete;
  [[nodiscard]] const std::filesystem::path& path() const {
    return path_;
  }

  void publish(const std::filesystem::path& output) {
    std::filesystem::rename(path_, output);
    path_.clear();
  }

private:
  std::filesystem::path path_;
};

} // namespace wind::capture
