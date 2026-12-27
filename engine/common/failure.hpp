#pragma once

#include <exception>
#include <utility>
#include <wind/world/world.hpp>

namespace wind {
// Private unwinding for multi-step initialization. Module interfaces return Status.
struct Failure final : std::exception {
  explicit Failure(world::Status value) : status(std::move(value)) {}
  [[nodiscard]] const char* what() const noexcept override {
    return status.message.c_str();
  }
  world::Status status;
};
} // namespace wind
