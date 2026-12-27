#include "codec.hpp"

#include "integrity.hpp"

#include <fstream>
#include <set>
#include <utility>
#include <vector>
#include <wind/world/world.hpp>

namespace wind::replay::detail {

Json parse(std::string_view text) {
  require(text.size() <= max_bytes, Error::budget, "Input exceeds 8 MiB");
  require(text.find('\0') == std::string_view::npos, Error::malformed, "Embedded NUL");
  std::vector<std::set<std::string>> keys;
  return Json::parse(text, [&](int depth, Json::parse_event_t event, const Json& value) {
    require(depth <= 16, Error::malformed, "Excessive nesting");
    if (event == Json::parse_event_t::object_start) {
      keys.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      keys.pop_back();
    } else if (event == Json::parse_event_t::key) {
      require(keys.back().insert(value.get<std::string>()).second, Error::duplicate_key,
              "Duplicate field");
    }
    return true;
  });
}

void fields(const Json& object, std::initializer_list<std::string_view> names) {
  require(object.is_object(), Error::malformed, "Expected an object");
  for (const auto name : names) {
    require(object.contains(name), Error::missing_field, name);
  }
  require(object.size() == names.size(), Error::unexpected_field, "Unknown field");
}

std::uint64_t number(const Json& value, std::uint64_t limit) {
  require(value.is_number_unsigned() && value.get<std::uint64_t>() <= limit, Error::malformed,
          "Expected a bounded unsigned integer");
  return value.get<std::uint64_t>();
}

std::uint64_t version(const Json& object, std::uint32_t latest) {
  require(object.contains("schema_version"), Error::missing_field, "schema_version");
  const auto found = number(object.at("schema_version"));
  require(found > 0 && found <= latest, Error::unsupported_version, "Unsupported schema version");
  return found;
}

std::string seal(Json document) {
  const auto payload = document.dump();
  document["fnv1a64"] = fnv1a64(payload);
  document["sha256"] = sha256(payload);
  auto text = document.dump() + '\n';
  require(text.size() <= max_bytes, Error::budget, "Output exceeds 8 MiB");
  return text;
}

void verify(Json& document, std::string_view text) {
  // Reject changes to wire bytes (including whitespace or a missing final LF)
  // even when a permissive parser would return the same values.
  require(document.dump() + '\n' == text, Error::malformed, "Noncanonical or truncated JSON");
  const auto fnv = document.at("fnv1a64");
  const auto sha = document.at("sha256");
  document.erase("fnv1a64");
  document.erase("sha256");
  const auto payload = document.dump();
  require(fnv == fnv1a64(payload), Error::integrity, "FNV-1a mismatch");
  require(sha == sha256(payload), Error::integrity, "SHA-256 mismatch");
}

Status read(const std::filesystem::path& file, std::string& text) noexcept try {
  if (file.native().find('\0') != std::string::npos || !std::filesystem::is_regular_file(file)) {
    return {Error::io, "Expected a regular file"};
  }
  std::ifstream input(file, std::ios::binary | std::ios::ate);
  const auto size = input.tellg();
  if (size < 0 || !input.seekg(0)) {
    return {Error::io, "Could not open file"};
  }
  if (size > static_cast<std::streamoff>(max_bytes)) {
    return {Error::budget, "File exceeds 8 MiB"};
  }
  text.resize(static_cast<std::size_t>(size));
  if (!input.read(text.data(), static_cast<std::streamsize>(size)) ||
      input.peek() != std::char_traits<char>::eof() || input.bad()) {
    return {Error::io, "Incomplete or changing file"};
  }
  return {};
} catch (const std::bad_alloc&) {
  return {Error::budget, "Out of memory"};
} catch (...) {
  return {Error::io, "Could not read file"};
}

Status write(const std::filesystem::path& file, std::string_view text) noexcept {
  if (file.native().find('\0') != std::string::npos || !world::save_atomic(file, text)) {
    return {Error::io, "Could not atomically replace file"};
  }
  return {};
}

} // namespace wind::replay::detail
