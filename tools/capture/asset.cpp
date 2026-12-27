#include "asset.hpp"

#include "failure.hpp"
#include "scan.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fstream>
#include <lodepng.h>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace wind::capture {
namespace {
namespace fg = fastgltf;
namespace fs = std::filesystem;
using Json = nlohmann::json;

void require(bool ok, std::string_view reason, std::string_view code = "INVALID_GLTF") {
  if (!ok) {
    throw Failure{{2, std::string(code), std::string(reason), {}, "live-model"}};
  }
}

std::string read(const fs::path& path, std::size_t maximum) {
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

Json metadata(const std::string& bytes) {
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

void material(const fg::Asset& model, render::LiveAsset& out) {
  require(model.materials.size() == 1 && model.textures.size() == 1 && model.images.size() == 1 &&
              model.textures.front().imageIndex && *model.textures.front().imageIndex == 0,
          "Expected one material and one color texture");
  const auto& mat = model.materials.front();
  const auto& pbr = mat.pbrData;
  require(pbr.baseColorTexture && pbr.baseColorTexture->textureIndex == 0 &&
              pbr.baseColorTexture->texCoordIndex == 0 && !pbr.baseColorTexture->transform &&
              !pbr.metallicRoughnessTexture && !mat.normalTexture && !mat.occlusionTexture &&
              !mat.emissiveTexture && mat.emissiveFactor == fg::math::fvec3(0) &&
              mat.alphaMode == fg::AlphaMode::Opaque && model.samplers.empty(),
          "Only opaque baseColorTexture with default sampling is supported");
  out.metallic = pbr.metallicFactor;
  out.roughness = pbr.roughnessFactor;
  const auto& color = pbr.baseColorFactor;
  out.color = {color[0], color[1], color[2]};
  for (const auto value : {out.metallic, out.roughness, out.color.x, out.color.y, out.color.z}) {
    require(value >= 0 && value <= 1, "Invalid material factor");
  }
}

world::Vec3 z_up(const fg::math::fvec3& point) {
  return {point[0], -point[2], point[1]};
}
void validate_range(const fg::Asset& asset, const fg::Accessor& field) {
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

void decode(const std::string& gltf, const std::string& raw, render::LiveAsset& out) {
  const auto description = metadata(gltf);
  require(description.at("buffers").size() == 1 &&
              description.at("buffers").at(0).at("uri") == "model.bin" &&
              description.at("images").size() == 1 &&
              description.at("images").at(0).at("uri") == "color.png",
          "Unverified glTF resource URI");
  auto data =
      fg::GltfDataBuffer::FromBytes(reinterpret_cast<const std::byte*>(gltf.data()), gltf.size());
  require(data, "invalid glTF input");
  fg::Parser parser;
  // No LoadExternalBuffers or LoadExternalImages. Only attach bytes already covered by the
  // manifest.
  auto parsed = parser.loadGltfJson(data.get(), {});
  if (!parsed) {
    require(false, fg::getErrorMessage(parsed.error()));
  }
  auto& asset = parsed.get();
  require(asset.assetInfo.version.major == 2 && asset.assetInfo.version.minor == 0 &&
              asset.buffers.size() == 1 && asset.buffers[0].byteLength == raw.size(),
          "expected glTF 2.0 and one complete buffer");
  asset.buffers[0].data = fg::sources::ByteView{std::as_bytes(std::span(raw))};
  const auto validation = fg::validate(asset);
  require(validation == fg::Error::None, fg::getErrorMessage(validation));
  require(asset.scenes.size() == 1 && asset.scenes[0].nodeIndices == std::vector<std::size_t>{0} &&
              asset.nodes.size() == 1 && asset.nodes[0].meshIndex &&
              *asset.nodes[0].meshIndex == 0 && asset.nodes[0].children.empty() &&
              asset.skins.empty() && asset.animations.empty() && asset.meshes.size() == 1 &&
              asset.meshes[0].primitives.size() == 1 && asset.extensionsUsed.empty() &&
              fg::getTransformMatrix(asset.nodes[0]) == fg::math::fmat4x4(),
          "expected a static mesh with baked transforms");
  material(asset, out);
  const auto& primitive = asset.meshes[0].primitives[0];
  require(primitive.type == fg::PrimitiveType::Triangles && primitive.indicesAccessor &&
              primitive.targets.empty() && primitive.materialIndex && *primitive.materialIndex == 0,
          "invalid triangle primitive or slot");
  const auto& indices = asset.accessors.at(*primitive.indicesAccessor);
  require(indices.type == fg::AccessorType::Scalar && indices.count >= 3 &&
              indices.count % 3 == 0 && !indices.normalized &&
              (indices.componentType == fg::ComponentType::UnsignedByte ||
               indices.componentType == fg::ComponentType::UnsignedShort ||
               indices.componentType == fg::ComponentType::UnsignedInt),
          "invalid indices");
  validate_range(asset, indices);
  const auto attribute = [&](std::string_view name, fg::AccessorType type) -> const fg::Accessor& {
    const auto it = primitive.findAttribute(name);
    require(it != primitive.attributes.end(), name);
    const auto& field = asset.accessors.at(it->accessorIndex);
    require(field.type == type && field.componentType == fg::ComponentType::Float &&
                !field.normalized,
            name);
    validate_range(asset, field);
    return field;
  };
  const auto& positions = attribute("POSITION", fg::AccessorType::Vec3);
  const auto& normals = attribute("NORMAL", fg::AccessorType::Vec3);
  const auto& uvs = attribute("TEXCOORD_0", fg::AccessorType::Vec2);
  require(positions.count == normals.count && positions.count == uvs.count,
          "surface attribute count");
  out.vertices.reserve(indices.count);
  for (std::size_t index = 0; index < indices.count; ++index) {
    const auto i = fg::getAccessorElement<std::uint32_t>(asset, indices, index);
    require(i < positions.count, "index outside vertex buffer");
    const auto p = fg::getAccessorElement<fg::math::fvec3>(asset, positions, i);
    const auto n = fg::getAccessorElement<fg::math::fvec3>(asset, normals, i);
    const auto uv = fg::getAccessorElement<fg::math::fvec2>(asset, uvs, i);
    require(fg::math::dot(p, p) < 10000 && std::abs(fg::math::dot(n, n) - 1) < .002F &&
                std::abs(uv[0]) < 1000 && std::abs(uv[1]) < 1000,
            "non-finite or invalid geometry");
    const auto q = z_up(p);
    if (index == 0) {
      out.low = out.high = q;
    }
    out.low = {std::min(q.x, out.low.x), std::min(q.y, out.low.y), std::min(q.z, out.low.z)};
    out.high = {std::max(q.x, out.high.x), std::max(q.y, out.high.y), std::max(q.z, out.high.z)};
    out.vertices.push_back({q, z_up(n), {uv[0], uv[1]}});
  }
  require(out.low != out.high, "Empty mesh");
}

void texture(const std::string& png, render::LiveAsset& model) {
  const auto* data = reinterpret_cast<const unsigned char*>(png.data());
  lodepng::State state;
  auto& w = model.width;
  auto& h = model.height;
  require(!lodepng_inspect(&w, &h, &state, data, png.size()) && w > 0 && h > 0 && w <= 4096 &&
              h <= 4096,
          "Expected PNG within 4096 x 4096", "INVALID_TEXTURE");
  state.decoder.read_text_chunks = 0;
  state.decoder.zlibsettings.max_output_size = std::size_t{144} << 20U;
  require(!lodepng::decode(model.rgba, w, h, state, data, png.size()) &&
              model.rgba.size() == std::size_t{4} * w * h,
          "Could not decode PNG", "INVALID_TEXTURE");
}
} // namespace

ModelResult load_asset(const fs::path& directory) noexcept try {
  require(fs::is_directory(fs::symlink_status(directory)), "Invalid model directory", "ASSET_FILE");
  const auto manifest = read(directory / "manifest.json", 65536);
  const auto info = metadata(manifest);
  const auto license = info.value("license", "");
  require(info.at("schema") == 1 && info.at("schema").is_number_unsigned() &&
              !info.value("source", "").empty() &&
              (license == "CC0-1.0" || license == "project-original"),
          "Missing model provenance or license", "LICENSE_REQUIRED");
  const auto& files = info.at("sha256");
  require(files.is_object() && files.size() == 3, "Missing model pins", "ASSET_HASH");
  const auto verified = [&](const char* name, std::size_t size) {
    auto bytes = read(directory / name, size);
    require(files.value(name, "") == assets::digest(bytes), name, "ASSET_HASH");
    return bytes;
  };
  const auto gltf = verified("model.gltf", 1U << 20U);
  const auto raw = verified("model.bin", 16U << 20U);
  const auto png = verified("color.png", 64U << 20U);
  auto model = std::make_shared<render::LiveAsset>();
  decode(gltf, raw, *model);
  texture(png, *model);
  model->manifest_hash = assets::digest(manifest);
  model->mesh_hash = assets::digest(assets::digest(gltf) + assets::digest(raw));
  model->texture_hash = assets::digest(png);
  require(read(directory / "manifest.json", 65536) == manifest, "Changed during import",
          "ASSET_HASH");
  return {{}, std::move(model)};
} catch (Failure& error) {
  return {std::move(error.status), {}};
} catch (const std::bad_alloc&) {
  return {{4, "OUT_OF_MEMORY", {}, {}, {}}, {}};
} catch (...) {
  return {{2, "INVALID_ASSET", "Unreadable model or invalid metadata", {}, "live-model"}, {}};
}
} // namespace wind::capture
