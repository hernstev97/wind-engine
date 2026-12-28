#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <source_location>
#include <string_view>
#include <utility>
#include <wind/nature/types.hpp>

namespace wind::nature::test {

inline void require(bool condition, std::string_view message,
                    std::source_location where = std::source_location::current()) {
  if (!condition) {
    std::cerr << where.file_name() << ':' << where.line() << " " << message << '\n';
    std::abort();
  }
}

inline void checked(Status status, std::source_location where = std::source_location::current()) {
  require(static_cast<bool>(status), status.message, where);
}

template <typename T>
T checked(Result<T> result, std::source_location where = std::source_location::current()) {
  checked(result.status, where);
  return std::move(result.value);
}

inline void near(double actual, double expected, double tolerance,
                 std::source_location where = std::source_location::current()) {
  if (!(std::abs(actual - expected) <= tolerance)) {
    std::cerr << std::setprecision(16) << "expected " << expected << ", measured " << actual
              << ", absolute tolerance " << tolerance << '\n';
    require(false, "oracle mismatch", where);
  }
}

inline void oracle(std::string_view quantity, double actual, double expected,
                   double relative = 1e-12,
                   std::source_location where = std::source_location::current()) {
  require(expected != 0.0, "relative error needs a nonzero reference", where);
  std::cout << std::setprecision(12) << quantity << " expected=" << expected
            << " measured=" << actual
            << " error_pct=" << 100.0 * std::abs((actual - expected) / expected) << '\n';
  near(actual, expected, relative * std::abs(expected), where);
}

void wind();
void meadow();
void surface();
void bridge();
void replay();
void water();
void lake();
#if __has_feature(address_sanitizer)
void allocations();
#endif

} // namespace wind::nature::test
