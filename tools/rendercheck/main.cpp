#include "application.hpp"

#include <cstddef>
#include <span>

int main(int argc, char** argv) {
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), nullptr);
}
