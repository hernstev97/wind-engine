#include "failure.hpp"
#include "lod.hpp"
#include "meshlet.hpp"
#include "scan.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mikktspace.h>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <variant>
#include <vector>

namespace {
namespace fg = fastgltf;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using wind::assets::Corner;
using wind::world::Vec3;
using Mesh = std::vector<Corner>;

void require(bool ok, std::string_view message) {
  if (!ok) {
    throw wind::Failure{
        {2, "INVALID_GLTF", "boulder_01: " + std::string(message), {}, "boulder_01"}};
  }
}

void check(wind::world::Status status) {
  if (!status) {
    throw wind::Failure{std::move(status)};
  }
}

Vec3 z_up(const fg::math::fvec3& v) {
  return {v[0], -v[2], v[1]};
}

const Mesh& mesh(const SMikkTSpaceContext* context) {
  return *static_cast<Mesh*>(context->m_pUserData);
}

Corner& at(const SMikkTSpaceContext* context, int face, int corner) {
  return (*static_cast<Mesh*>(context->m_pUserData))[(3U * static_cast<std::size_t>(face) +
                                                      static_cast<std::size_t>(corner))];
}

void xyz(float* dest, Vec3 point) {
  dest[0] = point.x;
  dest[1] = point.y;
  dest[2] = point.z;
}

std::size_t tangents(Mesh& corners) {
  SMikkTSpaceInterface methods{};
  methods.m_getNumFaces = [](const SMikkTSpaceContext* ctx) {
    return static_cast<int>(mesh(ctx).size() / 3);
  };
  methods.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, int) { return 3; };
  methods.m_getPosition = [](const SMikkTSpaceContext* ctx, float* out, int f, int c) {
    xyz(out, at(ctx, f, c).position);
  };
  methods.m_getNormal = [](const SMikkTSpaceContext* ctx, float* out, int f, int c) {
    xyz(out, at(ctx, f, c).normal);
  };
  methods.m_getTexCoord = [](const SMikkTSpaceContext* ctx, float* out, int f, int c) {
    // Use the +V-up baking frame for the supplied OpenGL normal map. Sampling retains glTF UVs.
    const auto uv = at(ctx, f, c).uv;
    out[0] = uv[0];
    out[1] = 1 - uv[1];
  };
  methods.m_setTSpaceBasic = [](const SMikkTSpaceContext* ctx, const float* t, float sign, int f,
                                int c) { at(ctx, f, c).tangent = {t[0], t[1], t[2], sign}; };
  const SMikkTSpaceContext context{&methods, &corners};
  require(genTangSpaceDefault(&context) != 0, "MikkTSpace failed");
  // Opposing contributions can cancel at a cusp. Recover only zero-length Mikk
  // results from the local signed UV derivative. Never weld a tangent seam.
  std::size_t recovered = 0;
  for (std::size_t i = 0; i < corners.size(); ++i) {
    auto& t = corners[i].tangent;
    if (t[0] * t[0] + t[1] * t[1] + t[2] * t[2] > .000001F) {
      continue;
    }
    const auto& a = corners[i - i % 3];
    const auto& b = corners[i - i % 3 + 1];
    const auto& c = corners[i - i % 3 + 2];
    const auto point = [](Vec3 v) { return fg::math::fvec3(v.x, v.y, v.z); };
    const auto dv1 = b.uv[1] - a.uv[1], dv2 = c.uv[1] - a.uv[1];
    const auto determinant = (b.uv[0] - a.uv[0]) * dv2 - (c.uv[0] - a.uv[0]) * dv1;
    require(std::abs(determinant) > 1e-12F, "degenerate UV basis");
    const auto ab = point(b.position) - point(a.position);
    const auto ac = point(c.position) - point(a.position);
    const auto du = (ab * dv2 - ac * dv1) / determinant;
    const auto n = point(corners[i].normal);
    const auto tangent = du - n * fg::math::dot(n, du);
    const auto length = std::sqrt(fg::math::dot(tangent, tangent));
    require(length > 1e-8F, "collapsed tangent");
    // The baking frame flips V. Match Mikk's triangle-wide UV orientation
    // even when a smoothed cusp normal points across the face plane.
    const auto sign = determinant < 0 ? 1.0F : -1.0F;
    t = {tangent[0] / length, tangent[1] / length, tangent[2] / length, sign};
    ++recovered;
  }
  return recovered;
}

void uri(const fg::DataSource& source, std::string_view expected) {
  const auto* file = std::get_if<fg::sources::URI>(&source);
  require(file && file->fileByteOffset == 0 && file->uri->string() == expected,
          "URI does not match the licensed source");
}

void material(const fg::Asset& asset, const std::string& id) {
  require(asset.materials.size() == 1 && asset.textures.size() == 3 && asset.images.size() == 3,
          "expected one PBR slot and three texture inputs");
  const auto& mat = asset.materials.front();
  const auto& pbr = mat.pbrData;
  require(pbr.baseColorTexture && pbr.metallicRoughnessTexture && mat.normalTexture &&
              pbr.metallicFactor == 0 && pbr.roughnessFactor == 1 &&
              pbr.baseColorFactor == fg::math::fvec4(1) && mat.normalTexture->scale == 1 &&
              mat.alphaMode == fg::AlphaMode::Opaque,
          "unsupported PBR factors or missing map");
  const auto map = [&](const fg::TextureInfo& tex, std::string_view file) {
    require(tex.texCoordIndex == 0 && tex.textureIndex < asset.textures.size() && !tex.transform,
            "texture slot");
    const auto& index = asset.textures[tex.textureIndex].imageIndex;
    require(index && *index < asset.images.size(), "missing image");
    uri(asset.images[*index].data, file);
  };
  map(*pbr.baseColorTexture, "textures/" + id + "_diff_4k.jpg");
  map(*pbr.metallicRoughnessTexture, "textures/" + id + "_arm_4k.jpg");
  map(*mat.normalTexture, "textures/" + id + "_nor_gl_4k.jpg");
}

void validate_range(const fg::Asset& asset, const fg::Accessor& field) {
  require(field.bufferViewIndex && !field.sparse && field.count > 0 && field.count <= 1'000'000,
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

Mesh decode(const wind::assets::Sources& inputs, const std::string& id) {
  auto data = fg::GltfDataBuffer::FromBytes(reinterpret_cast<const std::byte*>(inputs.gltf.data()),
                                            inputs.gltf.size());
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
              asset.buffers.size() == 1 && asset.buffers[0].byteLength == inputs.buffer.size(),
          "expected glTF 2.0 and one complete buffer");
  uri(asset.buffers[0].data, id + ".bin");
  asset.buffers[0].data = fg::sources::ByteView{std::as_bytes(std::span(inputs.buffer))};
  const auto validation = fg::validate(asset);
  require(validation == fg::Error::None, fg::getErrorMessage(validation));
  require(asset.scenes.size() == 1 && asset.scenes[0].nodeIndices == std::vector<std::size_t>{0} &&
              asset.nodes.size() == 1 && asset.nodes[0].meshIndex &&
              *asset.nodes[0].meshIndex == 0 && asset.nodes[0].children.empty() &&
              asset.skins.empty() && asset.animations.empty() && asset.meshes.size() == 1 &&
              asset.meshes[0].primitives.size() == 1 && asset.extensionsUsed.empty() &&
              fg::getTransformMatrix(asset.nodes[0]) == fg::math::fmat4x4(),
          "expected a static mesh with baked transforms");
  material(asset, id);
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
  Mesh result;
  result.reserve(indices.count);
  fg::iterateAccessor<std::uint32_t>(asset, indices, [&](std::uint32_t i) {
    require(i < positions.count, "index outside vertex buffer");
    const auto p = fg::getAccessorElement<fg::math::fvec3>(asset, positions, i);
    const auto n = fg::getAccessorElement<fg::math::fvec3>(asset, normals, i);
    const auto uv = fg::getAccessorElement<fg::math::fvec2>(asset, uvs, i);
    require(fg::math::dot(p, p) < 10000 && std::abs(fg::math::dot(n, n) - 1) < .002F &&
                std::abs(uv[0]) < 1000 && std::abs(uv[1]) < 1000,
            "non-finite or invalid geometry");
    result.push_back({z_up(p), z_up(n), {uv[0], uv[1]}, {}});
  });

  return result;
}

struct Stage {
  fs::path directory;
  explicit Stage(const fs::path& output) {
    auto name = (output.parent_path() / ".wind-import-XXXXXX").string();
    if (!mkdtemp(name.data())) {
      throw wind::Failure{{5, "WRITE_FAILED", "missing destination directory", {}, {}}};
    }
    directory = name;
  }
  ~Stage() {
    std::error_code ec;
    fs::remove_all(directory, ec);
  }
};

// Separate inspection export. Renderer setup uses the same builder directly
// on the verified scan. No second trusted cache or alternate source of truth.
Json export_clusters(const fs::path& source, const fs::path& output, const std::string& model) {
  wind::assets::Rock rock;
  check(wind::assets::load_rock(source, model, rock));
  const Stage stage(output);
  Json levels = Json::array();
  for (std::size_t level = 0; level < rock.levels.size(); ++level) {
    wind::assets::ClusterMesh mesh;
    check(wind::assets::build_clusters(rock.lod(level), mesh));
    const std::array header{static_cast<std::uint32_t>(mesh.vertices.size()),
                            static_cast<std::uint32_t>(mesh.indices.size()),
                            static_cast<std::uint32_t>(mesh.clusters.size())};
    std::string data = "WM01";
    const auto append = [&data](const auto& items) {
      data.append(reinterpret_cast<const char*>(items.data()), std::span(items).size_bytes());
    };
    append(header);
    append(mesh.vertices);
    append(mesh.indices);
    append(mesh.clusters);
    const auto file = stage.directory / ("lod" + std::to_string(level) + ".meshlets");
    check(wind::world::save_atomic(file, data));
    std::ifstream input(file, std::ios::binary);
    std::string copy(data.size(), '\0');
    if (!input.read(copy.data(), static_cast<std::streamsize>(copy.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad() || copy != data) {
      throw wind::Failure{{5, "WRITE_FAILED", "meshlet readback", {}, model}};
    }
    levels.push_back({{"vertices", mesh.vertices.size()},
                      {"triangles", mesh.indices.size() / 3},
                      {"meshlets", mesh.clusters.size()},
                      {"sha256", wind::assets::digest(copy)}});
  }
  fs::rename(stage.directory, output);
  return {{"asset_id", model}, {"lods", std::move(levels)}};
}

Json cook(const fs::path& source, const fs::path& output, const std::string& model) {
  wind::assets::Sources inputs;
  check(wind::assets::sources(source, inputs, model));
  auto corners = decode(inputs, model.empty() ? "boulder_01" : model);
  const Stage stage(output);
  Json levels = Json::array();
  const auto original = corners.size() / 3;
  for (unsigned level = 0; level < (model.empty() ? 1U : 3U); ++level) {
    if (level > 0) {
      const auto count = corners.size();
      corners = wind::importer::simplify(corners, original >> level);
      require(corners.size() < count, "failed to reduce scan");
    }
    const auto recovered = tangents(corners);
    const std::string_view raw(reinterpret_cast<const char*>(corners.data()),
                               corners.size() * sizeof(Corner));
    const auto pin = wind::assets::digest(raw);
    const auto file = stage.directory / ("lod" + std::to_string(level) + ".mesh");
    check(wind::world::save_atomic(file, raw));
    wind::assets::Scan scan;
    check(wind::assets::read_mesh(file, pin, scan));
    const auto lo = scan.low;
    const auto hi = scan.high;
    const auto axis = [](Vec3 v) { return Json::array({v.x, v.y, v.z}); };
    Json report = {{"manifest_sha256", inputs.manifest_hash},
                   {"mesh_sha256", pin},
                   {"triangles", scan.corners.size() / 3},
                   {"axes", "x,-z,y"},
                   {"meters_min", axis(lo)},
                   {"meters_max", axis(hi)},
                   {"material_slot", 0},
                   {"normal_map", "OpenGL"},
                   {"tangents", "MikkTSpace"},
                   {"recovered_tangents", recovered},
                   {"validated_corners", scan.corners.size()}};
    if (model.empty()) {
      fs::rename(file, output);
      return report;
    }
    if (level == 0) {
      const auto proxy = wind::assets::make_proxy(scan);
      const std::string_view bytes(reinterpret_cast<const char*>(&proxy), sizeof(proxy));
      check(wind::world::save_atomic(stage.directory / "proxy.bin", bytes));
      report["proxy_sha256"] = wind::assets::digest(bytes);
    }
    levels.push_back(std::move(report));
  }
  fs::rename(stage.directory, output);
  return {{"asset_id", model}, {"lods", std::move(levels)}};
}
} // namespace

int main(int argc, char** argv) try {
  const auto start = std::chrono::steady_clock::now();
  Json report = {{"schema", 1},
                 {"file", argc > 1 ? argv[1] : ""},
                 {"asset_id", "boulder_01"},
                 {"tick", 0},
                 {"world_hash", ""}};
  wind::world::Status status;
  const std::string model = argc == 5 ? argv[4] : "";
  try {
    const bool meshlets = argc == 5 && std::string_view(argv[3]) == "--meshlets";
    require(argc == 3 || (argc == 5 && (meshlets || std::string_view(argv[3]) == "--lods") &&
                          !model.empty()),
            "usage: wind_import SOURCE DESTINATION [--lods MODEL | --meshlets MODEL]");
    report.update(meshlets ? export_clusters(argv[1], argv[2], model)
                           : cook(argv[1], argv[2], model));
  } catch (wind::Failure& error) {
    status = std::move(error.status);
  } catch (const std::bad_alloc&) {
    status = {4, "OUT_OF_MEMORY", {}, {}, "boulder_01"};
  } catch (const fs::filesystem_error&) {
    status = {5, "WRITE_FAILED", "boulder_01: cannot publish asset", {}, "boulder_01"};
  } catch (...) {
    status = {2, "INVALID_GLTF", "boulder_01: malformed document", {}, "boulder_01"};
  }
  if (!status) {
    if (!model.empty()) {
      status.op_id = model;
      if (status.message.starts_with("boulder_01:")) {
        status.message.replace(0, 10, model);
      }
    }
    std::cerr << status.code << " " << status.message << '\n';
  }
  report.update({{"code", status.code},
                 {"exit_code", status.exit_code},
                 {"status", status ? "ok" : "error"},
                 {"op_id", status.op_id},
                 {"pointer", status.pointer},
                 {"elapsed_ms", std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - start)
                                    .count()}});
  if (!status.op_id.empty()) {
    report["asset_id"] = status.op_id;
  }
  std::cout << report.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
  return status.exit_code;
} catch (...) {
  std::fputs("OUT_OF_MEMORY boulder_01: import report failed\n", stderr);
  std::puts(
      R"({"schema":1,"status":"error","code":"OUT_OF_MEMORY","exit_code":4,"file":"","asset_id":"boulder_01","pointer":"","op_id":"","tick":0,"world_hash":"","elapsed_ms":0})");
  return 4;
}
