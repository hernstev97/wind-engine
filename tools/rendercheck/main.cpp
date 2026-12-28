#include "application.hpp"

#include <cstddef>
#include <span>

namespace wind::capture {
int gi_wall(std::span<char*> args);
int rapids(std::span<char*> args, std::size_t (*)());
int wading(std::span<char*> args);
int overwash(std::span<char*> args);
} // namespace wind::capture
int main(int argc, char** argv) {
  if (argc > 1 && std::string_view(argv[1]) == "gi-wall") {
    return wind::capture::gi_wall(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
  }
  if (argc > 1 && std::string_view(argv[1]) == "rapids") {
    return wind::capture::rapids(std::span(argv, static_cast<std::size_t>(argc)).subspan(1),
                                 nullptr);
  }
  if (argc > 1 && std::string_view(argv[1]) == "wading") {
    return wind::capture::wading(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
  }
  if (argc > 1 && std::string_view(argv[1]) == "overwash") {
    return wind::capture::overwash(std::span(argv, static_cast<std::size_t>(argc)).subspan(1));
  }
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), nullptr);
}
