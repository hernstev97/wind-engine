#include "application.hpp"

#include <cstddef>
#include <span>

namespace wind::capture {
int overwash(std::span<char*> args);
}
int main(int argc, char** argv) {
  if (argc > 1 && std::string_view(argv[1]) == "overwash") {
    return wind::capture::overwash(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
  }
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), nullptr);
}
