#include "../placement/heap_counter.hpp"
#include "application.hpp"

#include <cstddef>
#include <span>

namespace wind::capture {
int rapids(std::span<char*> args, std::size_t (*)());
}

// The Release probe wraps calls from the capture executable and its static
// archives. A sanitizer build also sees allocations from shared libraries.
int main(int argc, char** argv) {
#if __has_feature(address_sanitizer)
  if (__sanitizer_install_malloc_and_free_hooks([](const volatile void*, std::size_t) { ++calls; },
                                                [](const volatile void*) {}) <= 0) {
    return 1;
  }
#endif
  if (argc > 1 && std::string_view(argv[1]) == "rapids") {
    return wind::capture::rapids(std::span(argv, static_cast<std::size_t>(argc)).subspan(1),
                                 []() { return calls.load(); });
  }
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), nullptr,
                            []() noexcept { return calls.load(); });
}
