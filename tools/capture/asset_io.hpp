#pragma once
#include "failure.hpp"

#include <cstddef>
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <wind/world/terrain.hpp>

namespace wind::capture::asset_io {
namespace fg = fastgltf;
namespace fs = std::filesystem;
using Json = nlohmann::json;

inline void require(bool ok, std::string_view reason, std::string_view code = "INVALID_GLTF") {
  if (!ok) {
    throw Failure{{2, std::string(code), std::string(reason), {}, "live-model"}};
  }
}

inline std::string read(const fs::path& path, std::size_t maximum) {
  require(fs::is_regular_file(fs::symlink_status(path)), path.filename().string(), "ASSET_FILE");
  const auto size = fs::file_size(path);
  require(size > 0 && size <= maximum, path.filename().string(), "ASSET_SIZE");
  std::string bytes(size, '\0');
  std::ifstream input(path, std::ios::binary);
  require(input.read(bytes.data(), static_cast<std::streamsize>(size)) &&
              input.peek() == std::char_traits<char>::eof() && !input.bad(),
          path.filename().string(), "ASSET_FILE");
  return bytes;
}

inline Json metadata(const std::string& bytes) {
  std::vector<std::set<std::string>> fields;
  require(bytes.find('\0') == std::string::npos, "Embedded NUL");
  return Json::parse(bytes, [&](int depth, Json::parse_event_t event, const Json& value) {
    require(depth <= 32, "Too many nested objects");
    if (event == Json::parse_event_t::object_start) {
      fields.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      fields.pop_back();
    } else if (event == Json::parse_event_t::key) {
      require(fields.back().insert(value.get<std::string>()).second, "Duplicate field");
    }
    return true;
  });
}

inline world::Vec3 z_up(const fg::math::fvec3& point) {
  return {point[0], -point[2], point[1]};
}
inline void validate_range(const fg::Asset& asset, const fg::Accessor& field) {
  require(field.bufferViewIndex && !field.sparse && field.count > 0 && field.count <= 300'000,
          "unsupported accessor");
  const auto& view = asset.bufferViews.at(*field.bufferViewIndex);
  const auto limit = asset.buffers[0].byteLength;
  const auto bytes = fg::getElementByteSize(field.type, field.componentType);
  const auto stride = view.byteStride.value_or(bytes);
  require(view.bufferIndex == 0 && view.byteOffset <= limit &&
              view.byteLength <= limit - view.byteOffset && field.byteOffset <= view.byteLength &&
              bytes > 0 && bytes <= view.byteLength - field.byteOffset && stride >= bytes &&
              field.count - 1 <= (view.byteLength - field.byteOffset - bytes) / stride,
          "accessor exceeds verified buffer");
}

} // namespace wind::capture::asset_io
