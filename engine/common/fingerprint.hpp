#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace wind {

// Reproducible state/file identifier. Asset verification uses SHA-256 separately.
class Fingerprint {
public:
  void update(std::span<const std::byte> bytes) {
    for (auto byte : bytes) {
      hash_ = (hash_ ^ std::to_integer<unsigned char>(byte)) * 1099511628211ULL;
    }
  }

  void append(std::string_view text) {
    update(std::as_bytes(std::span(text)));
  }

  [[nodiscard]] std::string result() const {
    std::array<char, 16> text{};
    const auto end = std::to_chars(text.data(), text.data() + text.size(), hash_, 16);
    return "fnv1a64:" + std::string(text.data(), end.ptr);
  }

private:
  std::uint64_t hash_{14695981039346656037ULL};
};

} // namespace wind
