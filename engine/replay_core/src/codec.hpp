#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <new>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <wind/replay/status.hpp>

namespace wind::replay::detail {

using Json = nlohmann::json;
constexpr std::size_t max_bytes = std::size_t{8} * 1024U * 1024U;
constexpr auto max_tick = std::numeric_limits<std::uint32_t>::max();

// Only unwind private staging objects. All diagnostics have static lifetime.
struct Rejection final : std::exception {
  explicit Rejection(Status reason) : status(reason) {}
  Status status;
};
template <class Operation> Status attempt(Operation operation) noexcept {
  try {
    operation();
    return {};
  } catch (const Rejection& rejection) {
    return rejection.status;
  } catch (const std::bad_alloc&) {
    return {Error::budget, "Out of memory"};
  } catch (const Json::exception&) {
    return {Error::malformed, "Invalid JSON value"};
  } catch (...) {
    return {Error::invalid_state, "Could not stage replay data"};
  }
}

inline void require(bool condition, Error error, std::string_view message) {
  if (!condition) {
    throw Rejection({error, message});
  }
}

inline void check(Status status) {
  if (!status) {
    throw Rejection(status);
  }
}

Json parse(std::string_view text);
void fields(const Json& object, std::initializer_list<std::string_view> names);
std::uint64_t number(const Json& value,
                     std::uint64_t limit = std::numeric_limits<std::uint64_t>::max());
std::uint64_t version(const Json& object, std::uint32_t latest);
std::string seal(Json document);
void verify(Json& document, std::string_view text);
Status read(const std::filesystem::path& file, std::string& text) noexcept;
Status write(const std::filesystem::path& file, std::string_view text) noexcept;

} // namespace wind::replay::detail
