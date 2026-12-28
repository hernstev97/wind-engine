#include "../placement/heap_counter.hpp"
#include "application.hpp"

#include <cstddef>
#include <span>

// Run the stock rendercheck path with link-time heap interposition. Do
// not instrument normal builds, the Vulkan driver or validation layers.
int main(int argc, char** argv) {
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), nullptr,
                            []() noexcept { return calls.load(); });
}
