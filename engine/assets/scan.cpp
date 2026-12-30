#include "scan.hpp"

#include "failure.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <string_view>
#include <utility>

extern "C" {
#include <sha256.h>
}

namespace wind::assets {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;

void expect(bool ok, std::string_view code, std::string_view context,
            std::string_view id = "boulder_01") {
  if (!ok) {
    throw Failure{
        {2, std::string(code), std::string(id) + ": " + std::string(context), {}, std::string(id)}};
  }
}

template <class Function> world::Status checked(Function work) noexcept try {
  work();
  return {};
} catch (Failure& error) {
  return std::move(error.status);
} catch (const std::bad_alloc&) {
  return {4, "OUT_OF_MEMORY", {}, {}, "boulder_01"};
} catch (...) {
  return {
      2, "INVALID_ASSET", "boulder_01: malformed or unreadable asset metadata", {}, "boulder_01"};
}

std::string read(const fs::path& path, std::size_t limit, std::string_view reason,
                 std::string_view id = "boulder_01") {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  expect(!ec && size > 0 && size <= limit && fs::is_regular_file(fs::symlink_status(path)), reason,
         path.filename().string(), id);
  std::ifstream input(path, std::ios::binary);
  std::string bytes(size, '\0');
  expect(input.read(bytes.data(), static_cast<std::streamsize>(size)) &&
             input.peek() == std::char_traits<char>::eof() && !input.bad(),
         reason, path.filename().string(), id);
  return bytes;
}

Json metadata(const std::string& bytes) {
  std::vector<std::set<std::string>> keys;
  return Json::parse(bytes, [&](int depth, Json::parse_event_t event, const Json& value) {
    expect(depth <= 10, "INVALID_ASSET", "excessive nesting");
    if (event == Json::parse_event_t::object_start) {
      keys.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      keys.pop_back();
    } else if (event == Json::parse_event_t::key) {
      expect(keys.back().insert(value.get<std::string>()).second, "INVALID_ASSET",
             "duplicate field");
    }
    return true;
  });
}

float length2(world::Vec3 v) {
  return v.x * v.x + v.y * v.y + v.z * v.z;
}

void inspect(Scan& scan) {
  scan.low = scan.high = scan.corners.front().position;
  for (std::size_t i = 0; i < scan.corners.size(); ++i) {
    const auto& c = scan.corners[i];
    expect(c.tangent[3] == scan.corners[i - i % 3].tangent[3], "INVALID_BASIS",
           "mixed tangent handedness within a triangle");
    if (i % 3 == 0) {
      const auto a = c.position, b = scan.corners[i + 1].position, d = scan.corners[i + 2].position;
      const world::Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{d.x - a.x, d.y - a.y, d.z - a.z};
      expect(length2({u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x}) > 0,
             "INVALID_MESH", "degenerate triangle");
    }
    const auto p = c.position;
    const auto n = c.normal;
    const world::Vec3 t{c.tangent[0], c.tangent[1], c.tangent[2]};
    expect(length2(p) < 10000 && std::abs(length2(n) - 1) < .002F &&
               std::abs(length2(t) - 1) < .002F &&
               std::abs(t.x * n.x + t.y * n.y + t.z * n.z) < .002F && std::abs(c.tangent[3]) == 1 &&
               std::isfinite(c.uv[0]) && std::isfinite(c.uv[1]),
           "INVALID_BASIS", "position, normal, UV or MikkTSpace frame");
    scan.low = {std::min(p.x, scan.low.x), std::min(p.y, scan.low.y), std::min(p.z, scan.low.z)};
    scan.high = {std::max(p.x, scan.high.x), std::max(p.y, scan.high.y),
                 std::max(p.z, scan.high.z)};
  }
  expect(scan.high.x > scan.low.x && scan.high.y > scan.low.y && scan.high.z > scan.low.z,
         "INVALID_MESH", "expected a three-dimensional scan");
}

std::array<unsigned char, 32> fingerprint(std::string_view bytes) {
  SHA256_CTX state{};
  sha256_init(&state);
  // This implementation expects one update for the entire bounded asset.
  sha256_update(&state, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
  std::array<unsigned char, 32> result{};
  sha256_final(&state, result.data());
  return result;
}
} // namespace

std::string digest(std::string_view bytes) {
  // Serialize the C library's first CPU feature probe before parallel map reads.
  static const auto empty = fingerprint({});
  if (bytes.size() > std::numeric_limits<std::uint32_t>::max()) {
    return {};
  }
  const auto raw = bytes.empty() ? empty : fingerprint(bytes);
  constexpr std::string_view hex = "0123456789abcdef";
  std::string result;
  result.reserve(64);
  for (auto b : raw) {
    result += hex[b >> 4U];
    result += hex[b & 15U];
  }
  return result;
}

world::Status sources(const fs::path& directory, Sources& result, std::string_view model) noexcept {
  return checked([&] {
    const auto manifest = read(directory / "manifest.json", 65536, "LICENSE_REQUIRED");
    const auto data = metadata(manifest);
    expect(data.at("schema") == 1 && data.at("assets").is_array() && data.at("assets").size() == 2,
           "LICENSE_REQUIRED", "expected model and ground");
    expect(!fs::is_symlink(directory) && !fs::is_symlink(directory / "textures"), "INVALID_ASSET",
           "symlinked source directory");
    Sources candidate;
    candidate.manifest_hash = digest(manifest);
    if (!model.empty()) {
      expect(candidate.manifest_hash == WIND_SCAN_MANIFEST, "LICENSE_REQUIRED",
             "unreviewed nature manifest", model);
    }
    const auto& group = data.at(model.empty() || model == "boulder_01" ? "assets" : "nature");
    for (std::size_t i = 0; i < group.size(); ++i) {
      const auto& asset = group.at(i);
      if (!model.empty() && asset.at("id") != model) {
        continue;
      }
      const std::string id =
          model.empty() ? (i == 0 ? "boulder_01" : "stony_dirt_path") : std::string(model);
      const bool rock = !model.empty() || i == 0;
      expect(asset.at("id") == id && asset.at("kind") == (rock ? "model" : "ground") &&
                 asset.value("license", "") == "CC0-1.0" &&
                 asset.value("source_url", "") == "https://polyhaven.com/a/" + id,
             "LICENSE_REQUIRED", "missing CC0 provenance", id);
      std::set<std::string> required;
      for (const auto* slot : {"arm", "diff", "nor_gl"}) {
        required.insert("textures/" + id + "_" + slot + "_4k.jpg");
      }
      if (rock) {
        required.insert(id + ".bin");
        required.insert(id + "_4k.gltf");
      }
      const auto& files = asset.at("files");
      expect(files.is_array(), "LICENSE_REQUIRED", "missing files", id);
      for (const auto& item : files) {
        const auto name = item.at("path").get<std::string>();
        const auto url = item.value("source_url", "");
        expect(required.erase(name) == 1 &&
                   url.starts_with("https://dl.polyhaven.org/file/ph-assets/") &&
                   url.ends_with("/" + id + "/" + fs::path(name).filename().string()),
               "LICENSE_REQUIRED", "undeclared path or origin", id);
        auto bytes = read(directory / name, 64U << 20U, "ASSET_HASH", id);
        const auto pin = item.value("sha256", "");
        expect(pin.size() == 64 && item.at("bytes") == bytes.size() && digest(bytes) == pin,
               "ASSET_HASH", name, id);
        if (name.ends_with(".gltf")) {
          candidate.gltf = std::move(bytes);
        } else if (name.ends_with(".bin")) {
          candidate.buffer = std::move(bytes);
        }
      }
      expect(required.empty(), "LICENSE_REQUIRED", "incomplete manifest", id);
    }
    expect(!candidate.gltf.empty(), "LICENSE_REQUIRED", "unknown scan", model);
    result = std::move(candidate);
  });
}

world::Status verify(const fs::path& directory) noexcept {
  Sources input;
  if (auto status = sources(directory / "source", input); !status) {
    return status;
  }
  if (input.manifest_hash != WIND_SCAN_MANIFEST) {
    return {2, "ASSET_HASH", "boulder_01: manifest differs from the build pin", {}, "boulder_01"};
  }
  return {};
}

world::Status read_mesh(const fs::path& path, std::string_view expected, Scan& result) noexcept {
  return checked([&] {
    const auto bytes = read(path, 64U << 20U, "INVALID_MESH");
    expect(bytes.size() % (3 * sizeof(Corner)) == 0 && expected.size() == 64 &&
               digest(bytes) == expected,
           "INVALID_MESH", "mesh read-back");
    Scan candidate;
    candidate.corners.resize(bytes.size() / sizeof(Corner));
    std::memcpy(candidate.corners.data(), bytes.data(), bytes.size());
    inspect(candidate);
    result = std::move(candidate);
  });
}

world::Status load_nature_map(const fs::path& imported, std::string_view id, bool normal,
                              std::span<char> destination) noexcept {
  return checked([&] {
    const auto lock = read(imported / "nature.lock.json", 65536, "MISSING_PACK", id);
    expect(!fs::is_symlink(imported) && digest(lock) == WIND_NATURE_PACKAGE, "ASSET_HASH",
           "nature lock", id);
    const auto package = metadata(lock);
    const auto name = std::string(id) + (normal ? "/pbr-normal.rgba" : "/pbr-color.rgba");
    const auto path = imported / name;
    expect(destination.size() == map_bytes && package.at("manifest_sha256") == WIND_SCAN_MANIFEST &&
               package.at("files").contains(name) && !fs::is_symlink(path.parent_path()) &&
               fs::is_regular_file(fs::symlink_status(path)),
           "INVALID_ASSET", "nature map", id);
    std::ifstream input(path, std::ios::binary);
    expect(input.read(destination.data(), map_bytes) &&
               input.peek() == std::char_traits<char>::eof() && !input.bad() &&
               digest({destination.data(), map_bytes}) ==
                   package.at("files").at(name).get<std::string>(),
           "ASSET_HASH", name, id);
  });
}

world::Status load_nature_disp(const fs::path& imported, std::string_view id,
                               std::span<char> destination) noexcept {
  return checked([&] {
    const auto lock = read(imported / "nature.lock.json", 65536, "MISSING_PACK", id);
    expect(!fs::is_symlink(imported) && digest(lock) == WIND_NATURE_PACKAGE, "ASSET_HASH",
           "nature lock", id);
    const auto package = metadata(lock);
    const auto name = std::string(id) + "/disp.r8";
    const auto path = imported / name;
    expect(destination.size() == disp_bytes &&
               package.at("manifest_sha256") == WIND_SCAN_MANIFEST &&
               package.at("files").contains(name) && !fs::is_symlink(path.parent_path()) &&
               fs::is_regular_file(fs::symlink_status(path)),
           "INVALID_ASSET", "nature disp", id);
    std::ifstream input(path, std::ios::binary);
    expect(input.read(destination.data(), disp_base_bytes) &&
               input.peek() == std::char_traits<char>::eof() && !input.bad() &&
               digest({destination.data(), disp_base_bytes}) ==
                   package.at("files").at(name).get<std::string>(),
           "ASSET_HASH", name, id);
    // Generate the remaining 12 linear box-filtered mip levels in-place for shimmer-free sampling.
    auto* bytes = reinterpret_cast<unsigned char*>(destination.data());
    std::size_t src_off = 0;
    std::size_t dst_off = disp_base_bytes;
    for (unsigned mip = 1; mip < mip_count; ++mip) {
      const std::size_t src_side = std::size_t{resolution} >> (mip - 1U);
      const std::size_t dst_side = src_side >> 1U;
      const unsigned char* src = bytes + src_off;
      unsigned char* dst = bytes + dst_off;
      for (std::size_t y = 0; y < dst_side; ++y) {
        const unsigned char* row0 = src + (2U * y) * src_side;
        const unsigned char* row1 = src + (2U * y + 1U) * src_side;
        for (std::size_t x = 0; x < dst_side; ++x) {
          const unsigned sum = unsigned(row0[2U * x]) + unsigned(row0[2U * x + 1U]) +
                               unsigned(row1[2U * x]) + unsigned(row1[2U * x + 1U]);
          dst[y * dst_side + x] = static_cast<unsigned char>((sum + 2U) >> 2U);
        }
      }
      src_off = dst_off;
      dst_off += dst_side * dst_side;
    }
  });
}

world::Status load_pack_ground(const fs::path& directory, std::span<char> color_dst,
                               std::span<char> normal_dst) noexcept {
  return checked([&] {
    const auto pack = directory / "pack";
    const auto text = read(pack / "package.json", 65536, "MISSING_PACK", "stony_dirt_path");
    expect(!fs::is_symlink(pack) && digest(text) == WIND_SCAN_PACKAGE, "ASSET_HASH",
           "derived package differs from the build pin", "stony_dirt_path");
    const auto data = metadata(text);
    expect(data.at("schema") == 1 && data.at("manifest_sha256") == WIND_SCAN_MANIFEST &&
               data.at("resolution") == resolution && data.at("mips") == mip_count &&
               color_dst.size() == map_bytes && normal_dst.size() == map_bytes,
           "INVALID_ASSET", "stale derived package", "stony_dirt_path");
    const auto load_slot = [&](const char* name, std::span<char> dst) {
      const auto path = pack / name;
      expect(fs::is_regular_file(fs::symlink_status(path)), "INVALID_ASSET", name,
             "stony_dirt_path");
      std::ifstream input(path, std::ios::binary);
      expect(input.read(dst.data(), map_bytes) && input.peek() == std::char_traits<char>::eof() &&
                 !input.bad() &&
                 digest({dst.data(), map_bytes}) == data.at("maps").at(name).get<std::string>(),
             "ASSET_HASH", name, "stony_dirt_path");
    };
    load_slot("ground-color.rgba", color_dst);
    load_slot("ground-normal.rgba", normal_dst);
  });
}

world::Status load_rock(const fs::path& imported, std::string_view id, Rock& result) noexcept {
  return checked([&] {
    const auto lock = read(imported / "nature.lock.json", 65536, "MISSING_PACK", id);
    expect(!fs::is_symlink(imported) && digest(lock) == WIND_NATURE_PACKAGE, "ASSET_HASH",
           "nature lock", id);
    const auto package = metadata(lock);
    const auto& files = package.at("files");
    const auto dir = imported / id;
    const auto pin = [&](const std::string& name) {
      return files.at(std::string(id) + "/" + name).get<std::string>();
    };
    expect(package.at("manifest_sha256") == WIND_SCAN_MANIFEST &&
               files.contains(std::string(id) + "/proxy.bin") && !fs::is_symlink(dir),
           "INVALID_ASSET", "unknown or stale rock", id);
    Rock next;
    for (std::size_t i = 0; i < next.levels.size(); ++i) {
      const auto name = "lod" + std::to_string(i) + ".mesh";
      auto& scan = next.levels[i];
      if (auto status = read_mesh(dir / name, pin(name), scan); !status) {
        throw Failure{std::move(status)};
      }
      expect(i == 0 || scan.corners.size() < next.levels[i - 1].corners.size(), "INVALID_MESH",
             "LOD order", id);
    }
    const auto bytes = read(dir / "proxy.bin", sizeof(RockProxy), "INVALID_MESH", id);
    expect(bytes.size() == sizeof(RockProxy) && digest(bytes) == pin("proxy.bin"), "ASSET_HASH",
           "proxy", id);
    std::memcpy(&next.proxy, bytes.data(), sizeof(RockProxy));
    result = std::move(next);
  });
}

world::Status load(const fs::path& directory, Package& package) noexcept {
  if (auto status = verify(directory); !status) {
    return status;
  }
  return checked([&] {
    const auto pack = directory / "pack";
    const auto text = read(pack / "package.json", 65536, "MISSING_PACK");
    expect(!fs::is_symlink(pack) && digest(text) == WIND_SCAN_PACKAGE, "ASSET_HASH",
           "derived package differs from the build pin");
    const auto data = metadata(text);
    expect(data.at("schema") == 1 && data.at("manifest_sha256") == WIND_SCAN_MANIFEST &&
               data.at("material_slot") == 0 && data.at("resolution") == resolution &&
               data.at("mips") == mip_count,
           "INVALID_ASSET", "stale derived package");
    Package next;
    if (auto status =
            read_mesh(pack / "rock.mesh", data.at("mesh_sha256").get<std::string>(), next.rock);
        !status) {
      throw Failure{std::move(status)};
    }
    const auto& rock = next.rock;
    expect(rock.corners.size() == 198366 &&
               std::abs(rock.high.x - rock.low.x - 1.272136F) < .0001F &&
               std::abs(rock.high.y - rock.low.y - 1.830334F) < .0001F &&
               std::abs(rock.high.z - rock.low.z - 1.003830F) < .0001F,
           "INVALID_MESH", "unexpected scale or axes");
    for (std::size_t i = 0; i < maps.size(); ++i) {
      next.hashes[i] = data.at("maps").at(maps[i]).get<std::string>();
      expect(next.hashes[i].size() == 64, "ASSET_HASH", maps[i]);
    }
    package = std::move(next);
  });
}
} // namespace wind::assets
