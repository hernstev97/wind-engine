#include "output.hpp"

#include "failure.hpp"
#include "fingerprint.hpp"
#include "scan.hpp"
#include "staging.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <lodepng.h>
#include <map>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace wind::capture {
namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<unsigned char>;
using RGB = std::array<unsigned char, 3>;
static_assert(sizeof(float) == 4 && std::endian::native == std::endian::little);

[[noreturn]] void reject(int exit_code, std::string code, std::string context) {
  throw Failure{{exit_code, std::move(code), std::move(context), {}, {}}};
}

RGB rgb(std::uint32_t value) {
  return {static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8U),
          static_cast<unsigned char>(value >> 16U)};
}

RGB label(std::uint32_t id) {
  if (id == 0) {
    return {};
  }
  if (id == render::terrain_id) {
    return {39, 57, 78};
  }
  if (id == render::water_id) {
    return {54, 211, 199};
  }
  // Golden-angle spacing, with moving parts opposite the parent on the hue wheel.
  const unsigned hue = ((id * 0x9e3779b9U) >> 16U) * 6;
  const auto ramp = static_cast<unsigned char>(55U + (hue & 0xffffU) * 185U / 65536U);
  const auto inverse = static_cast<unsigned char>(295U - ramp);
  const std::array<RGB, 6> wheel{{{240, ramp, 55},
                                  {inverse, 240, 55},
                                  {55, 240, ramp},
                                  {55, inverse, 240},
                                  {ramp, 55, 240},
                                  {240, 55, inverse}}};
  return wheel[hue >> 16U];
}

RGB depth_color(float z, float low, float high) {
  if (z == 0.0F) {
    return {};
  }
  // The scale is fixed for a given pose, independent of the visible geometry.
  constexpr std::array<RGB, 5> stops{
      {{255, 201, 99}, {243, 141, 81}, {70, 194, 183}, {56, 95, 155}, {21, 33, 65}}};
  const float scaled =
      std::clamp(low > 0 ? 4.0F * (z - low) / (high - low) : std::log2(z), 0.0F, 4.0F);
  const auto index = std::min(static_cast<std::size_t>(scaled), stops.size() - 2);
  RGB color{};
  for (std::size_t i = 0; i < color.size(); ++i) {
    color[i] = static_cast<unsigned char>(std::lerp(static_cast<float>(stops[index][i]),
                                                    static_cast<float>(stops[index + 1][i]),
                                                    scaled - static_cast<float>(index)));
  }
  return color;
}

std::string write_bytes(const fs::path& path, std::span<const std::byte> bytes) {
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
  out.close();
  if (!out) {
    reject(5, "WRITE_FAILED", path.filename().string());
  }
  Fingerprint hash;
  hash.update(bytes);
  return hash.result();
}

template <class Sample>
std::string write_png(const fs::path& path, Sample sample, unsigned cols, unsigned rows) {
  const auto count = static_cast<std::size_t>(cols) * rows;
  Bytes input(count * 3);
  for (std::size_t i = 0; i < count; ++i) {
    const auto color = sample(i);
    std::copy(color.begin(), color.end(), input.data() + 3 * i);
  }
  lodepng::State state;
  state.info_raw.colortype = LCT_RGB;
  state.info_png.color.colortype = LCT_RGB;
  state.encoder.auto_convert = 0;
  state.encoder.filter_strategy = LFS_ZERO;
  auto& compression = state.encoder.zlibsettings;
  if (path.filename() == "rgb.png" || path.filename() == "window.png") {
    compression.windowsize = 2048;
  } else {
    // Short, eager matches capture the repeated scalar and ID runs without
    // long dictionary searches. Keep every diagnostic plane lossless.
    compression.windowsize = 256;
    compression.nicematch = 32;
    compression.lazymatching = 0;
  }
  Bytes encoded;
  if (const auto error = lodepng::encode(encoded, input, cols, rows, state)) {
    reject(3, "PNG_ENCODE", lodepng_error_text(error));
  }
  auto hash = write_bytes(path, std::as_bytes(std::span(encoded)));
  Bytes decoded;
  unsigned w = 0;
  unsigned h = 0;
  if (const auto error = lodepng::decode(decoded, w, h, path.string(), LCT_RGB, 8)) {
    reject(3, "PNG_DECODE", lodepng_error_text(error));
  }
  if (w != cols || h != rows || decoded != input) {
    reject(3, "PNG_MISMATCH", path.filename().string());
  }
  return hash;
}

void write_water(const fs::path& folder, const render::Readback& image, Json& hashes) {
  if (!image.water_optics.empty()) {
    hashes["opaque-id.u32.bin"] =
        write_bytes(folder / "opaque-id.u32.bin", std::as_bytes(std::span(image.opaque_ids)));
    hashes["opaque-depth.f32.bin"] = write_bytes(folder / "opaque-depth.f32.bin",
                                                 std::as_bytes(std::span(image.opaque_depth_m)));
    hashes["water-optics.u32.bin"] =
        write_bytes(folder / "water-optics.u32.bin", std::as_bytes(std::span(image.water_optics)));
  }
}

void write_grass(const fs::path& folder, const render::Readback& image, Json& hashes) {
  if (image.grass.valid) {
    hashes["grass-id.u32.bin"] =
        write_bytes(folder / "grass-id.u32.bin", std::as_bytes(std::span(image.grass_ids)));
    hashes["grass-draw.u32.bin"] =
        write_bytes(folder / "grass-draw.u32.bin", std::as_bytes(std::span(image.grass_drawn)));
    hashes["grass-cpu.u32.bin"] =
        write_bytes(folder / "grass-cpu.u32.bin", std::as_bytes(std::span(image.grass_reference)));
    hashes["tillers-draw.u32.bin"] = write_bytes(
        folder / "tillers-draw.u32.bin", std::as_bytes(std::span(image.grass_detail_drawn)));
    hashes["tillers-cpu.u32.bin"] = write_bytes(
        folder / "tillers-cpu.u32.bin", std::as_bytes(std::span(image.grass_detail_reference)));
    if (!image.grass_tips.empty()) {
      hashes["grass-tips.f32.bin"] =
          write_bytes(folder / "grass-tips.f32.bin", std::as_bytes(std::span(image.grass_tips)));
    }
    hashes["grass.std430.bin"] = write_bytes(folder / "grass.std430.bin", image.grass_rows);
  }
}

Json write_view(const fs::path& folder, const Shot& shot) {
  fs::create_directory(folder);
  const auto& image = shot.image;
  Json hashes = Json::object();
  // Three independent encoders per view. Each job owns its file and hash
  // entries, and decodes the final on-disk bytes before returning.
  const auto plane = [&](const fs::path& path, auto sample) {
    return write_png(path, sample, image.cols, image.rows);
  };
  const auto color = [&](const char* path, const std::vector<std::uint32_t>& data) {
    return plane(folder / path, [&](std::size_t i) { return rgb(data[i]); });
  };
  auto materials = std::async(std::launch::async, [&] {
    Json result = Json::object();
    result["albedo.png"] = color("albedo.png", image.albedo_roughness);
    result["roughness.png"] = plane(folder / "roughness.png", [&](std::size_t i) {
      const auto r = static_cast<unsigned char>(image.albedo_roughness[i] >> 24U);
      return RGB{r, r, r};
    });
    return result;
  });
  auto illumination = std::async(std::launch::async, [&] {
    Json result = Json::object();
    result["lighting.png"] = color("lighting.png", image.lighting);
    result["normal.png"] = color("normal.png", image.normals);
    if (!image.terrain.empty()) {
      const auto mask = [&](const char* path, auto member) {
        result[path] = plane(folder / path, [&](std::size_t i) {
          const auto value = image.terrain[i].*member;
          return RGB{value, value, value};
        });
      };
      mask("wetness.png", &render::TerrainSample::wetness);
      mask("triplanar_rock.png", &render::TerrainSample::rock);
    }
    return result;
  });
  hashes["rgb.png"] = color("rgb.png", image.rgba);
  if (!image.presented_rgba.empty()) {
    hashes["window.png"] = write_png(
        folder / "window.png", [&](std::size_t i) { return rgb(image.presented_rgba[i]); },
        image.presented_cols, image.presented_rows);
  }
  const auto scalar = [&](const char* path, const auto& packed) {
    hashes[path] = plane(folder / path, [&](std::size_t i) {
      const auto s = static_cast<unsigned char>(packed[i] >> 24U);
      return RGB{s, s, s};
    });
  };
  scalar("gtao.png", image.lighting);
  scalar("shadow.png", image.geometry);
  if (!image.contacts.empty()) {
    scalar("contact.png", image.contacts);
  }
  hashes["hdr.rgba16f.bin"] =
      write_bytes(folder / "hdr.rgba16f.bin", std::as_bytes(std::span(image.linear_rgba)));
  hashes["depth.f32.bin"] =
      write_bytes(folder / "depth.f32.bin", std::as_bytes(std::span(image.depth_m)));
  hashes["id.u32.bin"] = write_bytes(folder / "id.u32.bin", std::as_bytes(std::span(image.ids)));
  write_grass(folder, image, hashes);
  write_water(folder, image, hashes);
  const auto eye = shot.camera.eye;
  const auto target = shot.camera.target;
  const auto range = std::hypot(eye.x - target.x, eye.y - target.y, eye.z - target.z);
  const float low = image.terrain.empty() ? 0.0F : range * 0.4F;
  const float high = image.terrain.empty() ? 16.0F : range * 1.6F;
  hashes["depth.png"] = plane(folder / "depth.png", [&](std::size_t i) {
    return depth_color(image.depth_m[i], low, high);
  });
  hashes["id.png"] = plane(folder / "id.png", [&](std::size_t i) { return label(image.ids[i]); });

  float closest = image.far_clip;
  float farthest = 0.0F;
  std::map<std::uint32_t, std::size_t> coverage;
  std::size_t occluded = 0, shadowed = 0, sky_pixels = 0, normal_pixels = 0, highlights = 0;
  std::size_t rock = 0, wet = 0, reflected = 0;
  for (std::size_t i = 0; i < image.ids.size(); ++i) {
    const auto z = image.depth_m[i];
    const auto id = image.ids[i];
    if (!std::isfinite(z) || z < 0 || z > image.far_clip || ((z == 0) != (id == 0))) {
      reject(3, "DEPTH_ID_MISMATCH", "Visible pixel lacks a valid matching depth or ID");
    }
    bool bright = false;
    for (std::size_t c = 0; c < 3; ++c) {
      const auto bits = image.linear_rgba[4 * i + c];
      if ((bits & 0x7c00U) == 0x7c00U) {
        reject(3, "INVALID_HDR", "Non-finite scene radiance");
      }
      bright |= bits > 0x3c00U && bits < 0x8000U;
    }
    highlights += bright ? 1U : 0U;
    if (id == 0 && (image.rgba[i] & 0xffffffU) != 0) {
      ++sky_pixels;
    }
    if (id != 0) {
      if ((image.lighting[i] >> 24U) < 252) {
        ++occluded;
      }
      if ((image.geometry[i] >> 24U) < 250 && image.linear_rgba[4 * i + 3] == 0x3c00U) {
        ++shadowed;
      }
      if ((image.normals[i] & 0xffffffU) != (image.geometry[i] & 0xffffffU)) {
        ++normal_pixels;
      }
      ++coverage[id];
      if (!image.terrain.empty()) {
        rock += image.terrain[i].rock >= 250U ? 1U : 0U;
        wet += image.terrain[i].wetness >= 128U ? 1U : 0U;
        reflected += image.terrain[i].reflection >= 128U ? 1U : 0U;
      }
      closest = std::min(z, closest);
      farthest = std::max(z, farthest);
    }
  }
  if (coverage.empty() || farthest <= closest) {
    reject(3, "EMPTY_VIEW", "No visible depth range");
  }
  Json visible = Json::object();
  for (const auto& [id, count] : coverage) {
    visible[std::to_string(id)] = count;
  }
  hashes.update(materials.get());
  hashes.update(illumination.get());
  Json row{{"camera_pose", pose(shot.camera, image.far_clip)},
           {"frame_ms", shot.frame_ms},
           {"gpu_ms", shot.gpu_ms},
           {"width", image.cols},
           {"height", image.rows},
           {"visible_draws", shot.visible_draws},
           {"visible_pixels", visible},
           {"grass", grass_counts(image.grass)},
           {"gtao_pixels", occluded},
           {"gi_pixels", image.gi_pixels},
           {"thin_spray_contacts", image.thin_spray_contacts},
           {"shadow_pixels", shadowed},
           {"contact_pixels",
            std::ranges::count_if(image.contacts, [](auto v) { return (v >> 24U) < 255U; })},
           {"sky_pixels", sky_pixels},
           {"mapped_normal_pixels", normal_pixels},
           {"hdr_highlight_pixels", highlights},
           {"triplanar_rock_pixels", rock},
           {"wet_pixels", wet},
           {"reflected_pixels", reflected},
           {"water_pixels", coverage[render::water_id]},
           {"depth_scale_m", {image.terrain.empty() ? 1.0F : low, high}},
           {"depth_range_m", {closest, farthest}},
           {"hashes", hashes}};
  if (image.water_level_m) {
    row["water_level_m"] = *image.water_level_m;
    row["underwater"] = shot.camera.eye.z < *image.water_level_m;
  }
  if (shot.meshlets.candidates) {
    row["meshlets"] = meshlet_counts(shot.meshlets);
  }
  if (!image.wind_probes.empty()) {
    auto& list = row["wind_probes"] = Json::array();
    for (const auto& probe : image.wind_probes) {
      list.push_back({{"velocity_m_s", {probe[0], probe[1], probe[2]}}, {"shelter", probe[3]}});
    }
  }
  add_optics(row, image);
  return row;
}
} // namespace

Json grass_counts(const render::GrassMetrics& stats) {
  return {{"valid", stats.valid},         {"drawn", stats.drawn},
          {"detail", stats.detail},       {"sampled", stats.sampled},
          {"untouched", stats.untouched}, {"deflected_1cm", stats.deflected},
          {"pressed", stats.pressed}};
}

Json meshlet_counts(const render::MeshletMetrics& m) {
  return {{"source_triangles", m.source_triangles},
          {"candidates", m.candidates},
          {"lod_rejected", m.lod_rejected},
          {"frustum", m.frustum},
          {"cone", m.cone},
          {"deferred", m.deferred},
          {"recovered", m.recovered},
          {"visible", m.visible},
          {"triangles", m.triangles},
          {"lod0", m.lod0},
          {"lod1", m.lod1},
          {"lod2", m.lod2},
          {"transitions", m.transitions}};
}

Json write_editor_frame(const fs::path& folder, std::uint32_t rows,
                        std::span<const std::uint32_t> rgba, const render::Readback* scene,
                        std::span<const float> depth) {
  const auto cols = rows * 16 / 9;
  if (rgba.size() != static_cast<std::size_t>(cols) * rows ||
      (scene && (scene->ids.size() != std::size_t{scene->cols} * scene->rows ||
                 scene->depth_m.size() != scene->ids.size()))) {
    reject(3, "OFFSCREEN_SIZE", "Mismatched editor attachments");
  }
  Json hashes;
  hashes["rgb.png"] =
      write_png(folder / "rgb.png", [&](std::size_t i) { return rgb(rgba[i]); }, cols, rows);
  if (scene) {
    hashes["scene.png"] = write_png(
        folder / "scene.png", [&](std::size_t i) { return rgb(scene->rgba[i]); }, scene->cols,
        scene->rows);
    write_grass(folder, *scene, hashes);
    write_water(folder, *scene, hashes);
    if (!scene->columns.empty()) {
      hashes["foam.png"] = write_png(
          folder / "foam.png",
          [&](std::size_t i) {
            const auto amount = static_cast<unsigned char>(
                scene->ids[i] == render::water_id ? scene->albedo_roughness[i] & 255U : 0U);
            return RGB{amount, amount, amount};
          },
          scene->cols, scene->rows);
    }
    if (!scene->water_optics.empty()) {
      hashes["wetness.png"] = write_png(
          folder / "wetness.png",
          [&](std::size_t i) {
            const auto value = scene->terrain[i].wetness;
            return RGB{value, value, value};
          },
          scene->cols, scene->rows);
    }
    if (!depth.empty()) {
      hashes["meadow-depth.f32.bin"] =
          write_bytes(folder / "meadow-depth.f32.bin", std::as_bytes(depth));
    }
    hashes["id.u32.bin"] = write_bytes(folder / "id.u32.bin", std::as_bytes(std::span(scene->ids)));
    hashes["depth.f32.bin"] =
        write_bytes(folder / "depth.f32.bin", std::as_bytes(std::span(scene->depth_m)));
  }
  return hashes;
}

std::string binary_hash() {
  std::ifstream input("/proc/self/exe", std::ios::binary);
  Fingerprint hash;
  std::array<char, 65536> bytes{};
  while (input) {
    input.read(bytes.data(), bytes.size());
    hash.update(std::as_bytes(std::span(bytes.data(), static_cast<std::size_t>(input.gcount()))));
  }
  if (!input.eof() || input.bad()) {
    reject(5, "BINARY_READ", "Cannot fingerprint running executable");
  }
  return hash.result();
}

Motion compare(const render::Readback& first, const render::Readback& second, std::uint64_t ticks,
               float displacement, std::uint32_t ball_id) {
  std::size_t changed = 0;
  for (std::size_t i = 0; i < first.ids.size(); ++i) {
    const bool in_mask = ball_id ? (first.ids[i] == ball_id || second.ids[i] == ball_id)
                                 : ((first.ids[i] | second.ids[i]) & render::moving_bit) != 0;
    if (in_mask && first.ids[i] != second.ids[i] && first.rgba[i] != second.rgba[i]) {
      ++changed;
    }
  }
  if (changed < 16) {
    reject(3, "INACTIVE_MOTION", "Moving part has no visible pixel displacement");
  }
  return {changed, displacement, ticks};
}

void add_optics(Json& row, const render::Readback& image) {
  row["fog_froxels"] = image.fog_froxels;
  row["bloom_levels"] = image.bloom_levels;
  row["exposure_samples"] = image.exposure_samples;
  row["exposure"] = image.exposure;
}

Json pose(const render::Camera& camera, float far_clip) {
  const auto xyz = [](world::Vec3 p) { return Json::array({p.x, p.y, p.z}); };
  return {{"eye_m", xyz(camera.eye)},
          {"target_m", xyz(camera.target)},
          {"vertical_fov_deg", camera.vertical_fov_deg},
          {"metric_grid", camera.metric_grid},
          {"near_m", render::near_m},
          {"far_m", far_clip}};
}

Json write_sample(const fs::path& folder, const Shot& shot, std::uint64_t tick) {
  fs::create_directory(folder);
  const auto& image = shot.image;
  Json hashes;
  hashes["rgb.png"] = write_png(
      folder / "rgb.png", [&](std::size_t i) { return rgb(image.rgba[i]); }, image.cols,
      image.rows);
  hashes["id.u32.bin"] = write_bytes(folder / "id.u32.bin", std::as_bytes(std::span(image.ids)));
  hashes["shadow.png"] = write_png(
      folder / "shadow.png",
      [&](std::size_t i) {
        const auto value = static_cast<unsigned char>(image.geometry[i] >> 24U);
        return RGB{value, value, value};
      },
      image.cols, image.rows);
  if (shot.meshlets.candidates) {
    hashes["depth.f32.bin"] =
        write_bytes(folder / "depth.f32.bin", std::as_bytes(std::span(image.depth_m)));
  }
  auto row = film_sample(shot, tick);
  if (shot.meshlets.candidates) {
    const auto pin = [](auto& plane) {
      auto bytes = std::as_bytes(std::span(plane));
      return assets::digest({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    };
    hashes["meshlets.u16"] =
        write_bytes(folder / "meshlets.u16", std::as_bytes(std::span(image.cluster_coverage)));
    row["sha256"] = {{"id.u32.bin", pin(image.ids)},
                     {"depth.f32.bin", pin(image.depth_m)},
                     {"meshlets.u16", pin(image.cluster_coverage)}};
  }
  row["hashes"] = std::move(hashes);
  return row;
}

Json film_sample(const Shot& shot, std::uint64_t tick) {
  const auto& image = shot.image;
  Json row{{"camera_pose", pose(shot.camera, image.far_clip)},
           {"motion_tick", tick},
           {"grass", grass_counts(image.grass)},
           {"gpu_ms", shot.gpu_ms}};
  if (image.water_level_m) {
    row["water_level_m"] = *image.water_level_m;
    row["underwater"] = shot.camera.eye.z < *image.water_level_m;
  }
  if (shot.meshlets.candidates) {
    row["meshlets"] = meshlet_counts(shot.meshlets);
    row["rock_pixels"] = std::ranges::count(image.ids, render::rock_id);
    std::array<unsigned, 4> levels{};
    unsigned recovered{};
    for (auto v : image.cluster_coverage) {
      ++levels[v & 3U];
      recovered += (v & 4U) >> 2U;
    }
    row["lod_pixels"] = {levels[1], levels[2], levels[3]};
    row["recovered_pixels"] = recovered;
    row["gi_pixels"] = image.gi_pixels;
  }
  add_optics(row, image);
  return row;
}

Json write_capture(const fs::path& output, std::span<const Shot> views, Json report,
                   std::chrono::steady_clock::time_point start) {
  PendingDirectory directory(output);
  std::vector<std::future<Json>> tasks;
  tasks.reserve(views.size());
  for (std::size_t i = 0; i < views.size(); ++i) {
    tasks.push_back(std::async(std::launch::async, write_view,
                               directory.path() / ("view-" + std::to_string(i)),
                               std::cref(views[i])));
  }
  report["views"] = Json::array();
  for (auto& task : tasks) {
    report["views"].push_back(task.get());
  }
  report["hashes"] = report["views"].front()["hashes"];
  report["hashes"]["binary"] = binary_hash();
  report["output"] = output.string();
  const std::chrono::duration<double, std::milli> elapsed =
      std::chrono::steady_clock::now() - start;
  report["elapsed_ms"] = elapsed.count();
  write_report(directory.path(), report);
  directory.publish(output);
  return report;
}

void write_report(const fs::path& folder, const Json& report) {
  const auto serialized = report.dump(2) + "\n";
  // The pending directory is already private. Check the report like the other
  // derived planes and publish them together with a single directory rename.
  const auto path = folder / "report.json";
  write_bytes(path, std::as_bytes(std::span(serialized)));
  std::ifstream input(path, std::ios::binary);
  std::string readback(serialized.size(), '\0');
  if (!input.read(readback.data(), static_cast<std::streamsize>(readback.size())) ||
      input.peek() != std::char_traits<char>::eof() || input.bad() || readback != serialized) {
    reject(5, "READ_FAILED", "Staged capture report failed readback");
  }
}
} // namespace wind::capture
