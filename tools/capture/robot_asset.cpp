#include "robot_asset.hpp"

#include "asset_io.hpp"
#include "scan.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <lodepng.h>
#include <memory>
#include <span>
#include <string_view>
#include <variant>

namespace wind::capture {
namespace {
using namespace asset_io;
using Rig = sim::RobotRig;
using Model = render::RobotAsset;
using V = world::Vec3;
using F3 = fg::math::fvec3;
using F2 = fg::math::fvec2;
constexpr std::size_t triangles = 44482;

void textures(const fg::Asset& glb, Model& model) {
  constexpr std::size_t side = Model::map_side;
  require(glb.images.size() == 3, "Missing embedded enamel or roughness");
  model.maps.resize(4 * side * side, 255);
  for (std::size_t k = 0; k < glb.images.size(); ++k) {
    const auto* src = std::get_if<fg::sources::BufferView>(&glb.images[k].data);
    require(src && src->mimeType == fg::MimeType::PNG, "Expected embedded PNG");
    const auto& view = glb.bufferViews.at(src->bufferViewIndex);
    require(view.bufferIndex == 0 && view.byteOffset <= glb.buffers[0].byteLength &&
                view.byteLength <= glb.buffers[0].byteLength - view.byteOffset,
            "Invalid texture range");
    const auto bytes = fg::DefaultBufferDataAdapter{}(glb, src->bufferViewIndex);
    const auto* png = reinterpret_cast<const unsigned char*>(bytes.data());
    std::vector<unsigned char> rgba;
    unsigned w = 0, h = 0;
    lodepng::State state;
    state.decoder.read_text_chunks = 0;
    state.decoder.zlibsettings.max_output_size = 4 * side * (side + 1);
    require(!lodepng_inspect(&w, &h, &state, png, bytes.size()) && w == side && h == side &&
                !lodepng::decode(rgba, w, h, state, png, bytes.size()),
            "Bad robot texture");
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
      if (k == 0) {
        require(rgba[i] == rgba[i + 1] && rgba[i + 1] == rgba[i + 2], "Non-monochrome enamel");
        const auto srgb = rgba[i] / 255.0;
        const double linear = srgb <= .04045 ? srgb / 12.92 : std::pow((srgb + .055) / 1.055, 2.4);
        model.maps[i] = static_cast<unsigned char>(std::lround(255 * linear));
      } else {
        require(rgba[i + 2] == 255, "Non-constant metallic multiplier");
        model.maps[i + k] = rgba[i + 1];
      }
    }
  }
  std::size_t start = 0;
  for (auto width = side; width > 1; width /= 2) {
    for (std::size_t y = 0; y < width; y += 2) {
      for (std::size_t x = 0; x < width; x += 2) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
          const auto i = start + 4 * (width * y + x) + channel;
          const auto& data = model.maps;
          const auto total = data[i] + data[i + 4] + data[i + 4 * width] + data[i + 4 * width + 4];
          model.maps.push_back(static_cast<unsigned char>((total + 2) / 4));
        }
      }
    }
    start += 4 * width * width;
  }
}

struct Decoder {
  const fg::Asset& glb;
  Model& out;
  const Rig& expected;
  Rig& actual;
  std::array<bool, Rig::count> seen{};
  std::array<bool, 14> used{};
  std::array<bool, 233> reached{};
  float low{1}, high{};

  [[nodiscard]] std::uint32_t image(const fg::TextureInfo& tex) const {
    const auto& texture = glb.textures.at(tex.textureIndex);
    require(tex.texCoordIndex == 0 && texture.imageIndex && !tex.transform,
            "Unexpected texture source");
    return static_cast<std::uint32_t>(*texture.imageIndex);
  }

  void geometry(const fg::Primitive& part, std::size_t joint, V offset, std::string_view name) {
    require(part.type == fg::PrimitiveType::Triangles && part.indicesAccessor &&
                part.materialIndex && part.targets.empty(),
            "Expected indexed rigid triangles");
    const auto& mat = glb.materials.at(*part.materialIndex);
    used.at(*part.materialIndex) = true;
    const auto& pbr = mat.pbrData;
    require(mat.alphaMode == fg::AlphaMode::Opaque && !mat.normalTexture && !mat.emissiveTexture &&
                !mat.occlusionTexture,
            "Unexpected material channels");
    const auto& base = pbr.baseColorFactor;
    const auto light = mat.emissiveFactor * mat.emissiveStrength;
    render::RobotVertex v{{},
                          {base[0], base[1], base[2]},
                          {light[0], light[1], light[2]},
                          pbr.roughnessFactor,
                          pbr.metallicFactor,
                          static_cast<std::uint32_t>(joint),
                          0};
    // The exported eye LEDs are emissive. In Play the dark glass also
    // receives a faint cyan backlight and the two inspection lamps are lit.
    if (name == "visor") {
      v.emission = {.001F, .019F, .028F};
    } else if (name == "boom_inspection.L" || name == "boom_inspection.R") {
      v.emission = {1.35F, .18F, .012F};
    }
    if (pbr.metallicRoughnessTexture) {
      v.maps = image(*pbr.metallicRoughnessTexture);
      require(v.maps == 1 || v.maps == 2, "Invalid roughness map");
    }
    if (pbr.baseColorTexture) {
      require(image(*pbr.baseColorTexture) == 0, "Invalid base color map");
      v.maps |= 4U;
    }
    const auto& indices = glb.accessors.at(*part.indicesAccessor);
    validate_range(glb, indices);
    require(indices.type == fg::AccessorType::Scalar && indices.count % 3 == 0 &&
                out.indices.size() + indices.count <= 3 * triangles && !indices.normalized &&
                (indices.componentType == fg::ComponentType::UnsignedShort ||
                 indices.componentType == fg::ComponentType::UnsignedInt ||
                 indices.componentType == fg::ComponentType::UnsignedByte),
            "Bad indices");
    const auto attribute = [&](std::string_view semantic,
                               fg::AccessorType type) -> const fg::Accessor& {
      const auto it = part.findAttribute(semantic);
      require(it != part.attributes.end(), semantic);
      const auto& field = glb.accessors.at(it->accessorIndex);
      validate_range(glb, field);
      require(field.type == type && field.componentType == fg::ComponentType::Float &&
                  !field.normalized,
              semantic);
      return field;
    };
    const auto& positions = attribute("POSITION", fg::AccessorType::Vec3);
    const auto& normals = attribute("NORMAL", fg::AccessorType::Vec3);
    const auto* uv = v.maps ? &attribute("TEXCOORD_0", fg::AccessorType::Vec2) : nullptr;
    require(positions.count == normals.count && (!uv || uv->count == positions.count) &&
                out.vertices.size() + positions.count <= 3 * triangles,
            "Invalid channels");
    if (v.emission != V{}) {
      out.emissive_triangles += static_cast<std::uint32_t>(indices.count / 3);
    }
    const auto first = static_cast<std::uint32_t>(out.vertices.size());
    for (std::size_t at = 0; at < positions.count; ++at) {
      const auto p = z_up(fg::getAccessorElement<F3>(glb, positions, at));
      const auto n = fg::getAccessorElement<F3>(glb, normals, at);
      const auto t = uv ? fg::getAccessorElement<F2>(glb, *uv, at) : F2(0);
      require(std::abs(fg::math::dot(n, n) - 1) < .002F && std::abs(t[0]) < 100 &&
                  std::abs(t[1]) < 100 && std::abs(p.x) < 1 && std::abs(p.y) < 1 &&
                  std::abs(p.z) < 1,
              "Invalid vertex");
      v.vertex = {{p.x + offset.x, p.y + offset.y, p.z + offset.z}, z_up(n), {t[0], t[1]}};
      const float z = actual.bind_m[joint].z + v.vertex.position.z;
      low = std::min(low, z);
      high = std::max(high, z);
      out.vertices.push_back(v);
    }
    for (std::size_t i = 0; i < indices.count; ++i) {
      const auto at = fg::getAccessorElement<std::uint32_t>(glb, indices, i);
      require(at < positions.count, "Invalid triangle corner");
      out.indices.push_back(first + at);
    }
  }

  void visit(std::size_t index, std::size_t parent) {
    require(!reached.at(index), "Repeated node");
    reached[index] = true;
    const auto& node = glb.nodes.at(index);
    const auto* trs = std::get_if<fg::TRS>(&node.transform);
    require(trs && trs->scale == F3(1) && trs->rotation == fg::math::fquat(0, 0, 0, 1) &&
                !node.skinIndex,
            "Expected rigid translation in bind pose");
    const auto offset = z_up(trs->translation);
    if (node.meshIndex) {
      require(parent < Rig::count && node.children.empty(), "Unparented rigid part");
      ++out.parts;
      for (const auto& part : glb.meshes.at(*node.meshIndex).primitives) {
        geometry(part, parent, offset, node.name);
      }
      return;
    }
    const auto j = static_cast<std::size_t>(
        std::ranges::find(Rig::names, std::string_view(node.name)) - Rig::names.begin());
    require(j < Rig::count && !seen[j] &&
                (j == 0 ? parent == Rig::count : parent == Rig::parent[j]),
            "Unexpected joint parent or name");
    seen[j] = true;
    ++out.joint_count;
    const auto a = j == 0 ? V{} : actual.bind_m[parent];
    const V p{a.x + offset.x, a.y + offset.y, a.z + offset.z};
    const auto e = expected.bind_m[j];
    const auto error = 1000 * std::hypot(p.x - e.x, p.y - e.y, p.z - e.z);
    require(error < .001F, "Pivot differs from millimetre specification");
    out.max_pivot_error_mm = std::max(out.max_pivot_error_mm, error);
    actual.bind_m[j] = p;
    for (const auto child : node.children) {
      visit(child, j);
    }
  }
};

void decode_robot(const std::string& raw, const Rig& expected, Model& model, Rig& rig) {
  auto data =
      fg::GltfDataBuffer::FromBytes(reinterpret_cast<const std::byte*>(raw.data()), raw.size());
  require(data, "Invalid GLB");
  fg::Parser parser(fg::Extensions::KHR_materials_emissive_strength);
  // Only the bind hierarchy drives gameplay. The authored pose study and
  // its material pointer animation must never take ownership of a joint.
  auto parsed =
      parser.loadGltfBinary(data.get(), {}, fg::Options::None, fg::Category::OnlyRenderable);
  if (!parsed) {
    require(false, fg::getErrorMessage(parsed.error()));
  }
  const auto& glb = parsed.get();
  require(glb.assetInfo.version.major == 2 && glb.assetInfo.version.minor == 0 &&
              glb.scenes.size() == 1 && glb.scenes[0].nodeIndices.size() == 1 &&
              glb.buffers.size() == 1 && glb.nodes.size() == 233 && glb.meshes.size() == 210 &&
              glb.materials.size() == 14,
          "Unexpected unit-07 structure");
  const auto validation = fg::validate(glb);
  require(validation == fg::Error::None, fg::getErrorMessage(validation));
  textures(glb, model);
  model.vertices.reserve(triangles * 2);
  model.indices.reserve(triangles * 3);
  Decoder decoder{glb, model, expected, rig};
  decoder.visit(glb.scenes[0].nodeIndices.front(), Rig::count);
  model.materials = static_cast<std::uint32_t>(std::ranges::count(decoder.used, true));
  require(model.joint_count == Rig::count && model.parts == 210 &&
              model.indices.size() == triangles * 3 && model.materials == 14 &&
              model.emissive_triangles > 0 && std::abs(decoder.low) < .00001F &&
              std::abs(decoder.high - 1) < .00001F,
          "Incomplete rig, wrong scale or missing material");
}
} // namespace

RobotModel load_robot(const std::filesystem::path& directory,
                      const std::filesystem::path& specification) noexcept try {
  using namespace asset_io;
  const auto manifest = read(directory / "unit-07.manifest.json", 65536);
  const auto info = metadata(manifest);
  require(info.at("schema") == 1 && info.at("designation") == "unit-07" &&
              info.at("file") == "unit-07.glb" &&
              info.at("license") == "LicenseRef-WindEngine-Original" &&
              !info.value("origin", "").empty(),
          "Missing robot provenance", "LICENSE_REQUIRED");
  const auto raw = read(directory / "unit-07.glb", 4U << 20U);
  const auto spec = read(specification, 65536);
  const auto hash = assets::digest(raw);
  require(assets::digest(manifest) == WIND_ROBOT_MANIFEST &&
              hash == info.at("sha256").get<std::string>() &&
              assets::digest(spec) == info.at("spec_sha256").get<std::string>(),
          "Robot asset pin mismatch", "ASSET_HASH");
  const auto expected = sim::parse_robot_rig(spec);
  require(bool(expected), expected.status.message);
  auto model = std::make_shared<render::RobotAsset>();
  sim::RobotRig rig;
  model->mesh_hash = hash;
  decode_robot(raw, expected.value, *model, rig);
  return {{}, std::move(model), rig};
} catch (Failure& error) {
  error.status.op_id = "unit-07";
  return {std::move(error.status), {}, {}};
} catch (const std::bad_alloc&) {
  return {{4, "OUT_OF_MEMORY", {}, {}, {}}, {}, {}};
} catch (...) {
  return {{2, "INVALID_ASSET", "Unreadable robot metadata or GLB", {}, "unit-07"}, {}, {}};
}
} // namespace wind::capture
