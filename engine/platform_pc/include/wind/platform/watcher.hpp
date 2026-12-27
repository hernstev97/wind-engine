#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace wind::platform {

// Directory watches survive atomic rename over the watched file. Tags are
// caller-defined bits and collapse bursts from a single save operation.
class Watcher final {
public:
  Watcher() = default;
  ~Watcher();
  Watcher(const Watcher&) = delete;
  Watcher& operator=(const Watcher&) = delete;
  [[nodiscard]] bool add(const std::filesystem::path& file, std::uint32_t tag);
  [[nodiscard]] std::uint32_t changes();

private:
  struct Entry {
    int wd;
    std::filesystem::path name;
    std::uint32_t tag;
  };
  std::vector<Entry> files_;
  int fd_{-1};
};

} // namespace wind::platform
