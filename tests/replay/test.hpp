#pragma once

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <source_location>
#include <string_view>
#include <wind/replay/status.hpp>

namespace wind::replay::test {

namespace fs = std::filesystem;
constexpr std::string_view empty = R"({"schema":1,"commands":[]})";
constexpr std::string_view play = R"({"op":"play", "schema":1, "id":"run"})";

inline void expect(bool ok, std::string_view message,
                   std::source_location where = std::source_location::current()) {
  if (!ok) {
    std::cerr << where.file_name() << " line " << where.line() << " failed: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

template <class T>
T present(const std::optional<T>& frame,
          std::source_location where = std::source_location::current()) {
  if (!frame) {
    std::cerr << "Missing frame at line " << where.line() << '\n';
    std::exit(EXIT_FAILURE);
  }
  return *frame;
}

template <class Result>
void checked(const Result& result, std::source_location where = std::source_location::current()) {
  expect(static_cast<bool>(result), result.message, where);
}

void save_tests(const fs::path& directory);
void record(const fs::path& file, bool loaded);
void run(const fs::path& tape, const fs::path& output);

} // namespace wind::replay::test
