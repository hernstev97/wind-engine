#include "failure.hpp"
#include "fingerprint.hpp"
#include "output.hpp"
#include "river.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <numbers>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::capture {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using river::falls;
using river::hero;
using river::lip;
using river::rocks;
using river::travel;
using river::vista;

void check(world::Status status) {
  if (!status) {
    throw Failure{std::move(status)};
  }
}
void bytes(std::ofstream& file, const auto& values) {
  auto data = std::as_bytes(std::span(values));
  file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!file) {
    throw std::runtime_error("Failed to write rapids sample");
  }
}
void save(const fs::path& path, const auto& values) {
  std::ofstream file(path, std::ios::binary);
  bytes(file, values);
}

struct DiveProbe {
  const nature::LakeWaveField* contacts{};
  bool absorption{true};
};

struct Trial {
  platform::GpuLock lock;
  render::Metrics m;
  render::Renderer renderer;
  fs::path root;
  Json report;
  render::Effects light;
  std::vector<std::uint32_t> baseline;
  Clock::time_point edit_start{};
  Trial(const fs::path& folder, bool validation, unsigned height) : root(folder) {
    if (!fs::create_directories(root)) {
      throw std::runtime_error("Use a fresh output directory");
    }
    render::Options options;
    options.validation = validation;
    options.image_height = height;
    options.single_sample = true;
    check(renderer.start(lock, options, m));
  }
  [[nodiscard]] Json switches() const {
    return {{"gi", light.gi},
            {"contact_shadows", light.contacts},
            {"sun_elevation_deg", light.sun_elevation_deg},
            {"fog", light.fog},
            {"clouds", light.fog && light.clouds},
            {"spray_light", light.fog && light.spray_light},
            {"bloom", light.bloom},
            {"auto_exposure", light.auto_exposure},
            {"volume_shadows", light.fog && light.volume_shadows},
            {"spray_layer", light.spray_layer},
            {"horizon", light.horizon}};
  }
  void draw(const Reach& reach, render::Rapids effects, unsigned tick, render::Camera camera,
            render::Readback* image = nullptr, bool taa = false, bool audit = true,
            DiveProbe probe = {}) {
    const auto state = reach.water.read();
    render::Frame frame{reach.scene, camera, tick};
    reach.bind(frame, state, effects);
    frame.water_audit = audit;
    frame.effects = light;
    frame.effects.taa = taa;
    frame.terrain.water_probe = audit;
    frame.terrain.wind = false;
    frame.terrain.absorption = probe.absorption;
    frame.waves = probe.contacts;
    check(renderer.draw(frame, image));
  }
  [[nodiscard]] Json setup(const Reach& reach) const {
    auto metadata = switches();
    metadata["revision"] = reach.scene.revision;
    metadata["world_hash"] = reach.scene.world_hash;
    auto& instances = metadata["river_rocks"] = Json::array();
    for (const auto& a : reach.scans) {
      instances.push_back({{"asset", render::river_materials.at(a.layer)},
                           {"lod", a.lod},
                           {"center_m", {a.center.x, a.center.y, a.center.z}},
                           {"scale", a.scale},
                           {"yaw_rad", a.yaw}});
    }
    return metadata;
  }
  void still(const Reach& reach, render::Rapids effects, unsigned tick, const std::string& name,
             render::Camera camera = hero, bool triple = false, DiveProbe probe = {}) {
    auto start = Clock::now();
    std::array<Shot, 3> shots{};
    shots[0].camera = camera;
    shots[1].camera = light.horizon ? travel(0) : rocks;
    shots[2].camera = light.horizon ? travel(.75F) : lip;
    auto span = std::span(shots).first(triple ? 3U : 1U);
    for (auto& shot : span) {
      draw(reach, effects, tick, shot.camera, &shot.image, false, true, probe);
      shot.gpu_ms = m.gpu_ms;
      shot.frame_ms = m.frame_ms;
      shot.visible_draws = m.visible_draws;
    }
    if (name == "main") {
      baseline = shots[0].image.rgba;
    }
    if (name == "moved") {
      if (baseline == shots[0].image.rgba) {
        throw std::runtime_error("No pixel delta after moving rock");
      }
      // Offscreen rendercheck has no client window.
      report["e2e_change_to_window_ms"] = nullptr;
      report["e2e_change_to_readback_ms"] =
          std::chrono::duration<double, std::milli>(Clock::now() - edit_start).count();
    }
    auto dir = root / name;
    auto metadata = setup(reach);
    metadata["motion_tick"] = tick;
    if (name.starts_with("dive-")) {
      const auto& image = shots.front().image;
      metadata["particles"] = image.columns.size() / 5;
      metadata["absorption"] = probe.absorption;
      metadata["adaptive_diagonal"] = probe.contacts != nullptr;
      metadata["eye_head_m"] = image.water_level_m ? Json(*image.water_level_m) : Json(nullptr);
    }
    (void)write_capture(dir, span, std::move(metadata), start);
    if (name == "moved") {
      report["e2e_change_to_png_ms"] =
          std::chrono::duration<double, std::milli>(Clock::now() - edit_start).count();
    }
    auto& data = shots.front().image;
    save(dir / "shore.f32", data.shore);
    save(dir / "flow.f32", data.flow);
    save(dir / "details.f32", data.whitewater);
    if (triple && name == "main") {
      // Export actual triangle corners for the independent Cycles reference.
      std::ofstream terrain(dir / "terrain.f32", std::ios::binary);
      for (const auto& chunk : reach.scene.chunks) {
        for (const auto& tri : chunk->triangles) {
          for (auto k : tri.indices) {
            const auto v = chunk->positions[k];
            const auto n = chunk->normals[k];
            bytes(terrain, std::array{v.x, v.y, v.z, n.x, n.y, n.z});
          }
        }
      }
    }
    if (triple) {
      save(dir / "particles.f32", data.columns);
      save(dir / "flights.f32", data.flights);
    }
  }
  void dive() {
    Reach stream(true, true);
    auto clear = falls;
    clear.sediment = 0;
    nature::LakeWaveField contacts;
    if (!contacts.reset({side, side, {-4.8, -4.8}, spacing},
                        std::vector<double>(std::size_t{side} * side, .27))) {
      throw std::runtime_error("Invalid contact field");
    }
    for (unsigned tick = 0; tick < 150; ++tick) {
      draw(stream, clear, tick, hero);
      if (!contacts.step({})) {
        throw std::runtime_error("Contact clock failed");
      }
    }
    // Both eyes lie inside cells, away from extrapolated banks. Reuse the
    // identical reconstructed field for all shots, including both topologies.
    constexpr render::Camera upper{{-2.92F, .12F, -.02F}, {-1.92F, .12F, .19F}, 92};
    constexpr render::Camera lower{{2.12F, .12F, -3.11F}, {1.12F, .12F, -2.9F}, 92};
    still(stream, clear, 150, "dive-upper", upper);
    still(stream, clear, 150, "dive-upper-off", upper, false, {nullptr, false});
    still(stream, clear, 150, "dive-air", {{2.12F, .12F, -1.65F}, {3.32F, .12F, -3.F}, 72});
    still(stream, clear, 150, "dive-dry", {{5.06F, .12F, -1.05F}, {2.12F, .12F, -3.F}, 72});
    // Enable the contact-coupled mesh without introducing another SPH step.
    still(stream, clear, 150, "dive-lower", lower, false, {&contacts});
    still(stream, clear, 150, "dive-lower-off", lower, false, {&contacts, false});
  }
  void movie(bool taa, bool demo, bool daylight) {
    Reach stream(true, true);
    render::Readback image;
    std::ofstream video(root / "frames.rgba", std::ios::binary);
    std::ofstream mask(root / "mask.u8", std::ios::binary);
    std::vector<std::uint8_t> moving;
    render::Rapids effects{true, true, 1, 1.65F};
    for (unsigned t = 0; t < 540; ++t) {
      const int i = static_cast<int>(t) - 60;
      float pan = float(std::clamp(std::max(120 - i, i - 359), 0, 120)) / 120.F;
      auto camera = rocks;
      if (daylight) {
        const float u = float(std::max(i, 0)) / 479.F;
        pan = .5F - .5F * std::cos(6.2831853F * u);
        light.sun_elevation_deg = 31 + 28 * u;
        camera.eye.y += .45F * pan;
      }
      camera.target.x += .85F * pan;
      if (demo) {
        if (i >= 240) {
          camera = lip;
        }
        effects.sediment = std::clamp((float(i) - 60) / 90.F, 0.F, 1.F);
      }
      draw(stream, effects, t, camera, i >= 0 ? &image : nullptr, taa, false);
      if (i < 0) {
        continue;
      }
      bytes(video, image.rgba);
      if (demo && i >= 240) {
        moving.resize(image.ids.size());
        for (std::size_t k = 0; k < moving.size(); ++k) {
          moving[k] = static_cast<std::uint8_t>(image.ids[k]);
        }
        bytes(mask, moving);
      } else if (!demo && i >= 120 && i < 360) {
        moving.resize(image.ids.size());
        for (std::size_t k = 0; k < moving.size(); ++k) {
          moving[k] = image.ids[k] == 2 && image.terrain[k].reactive
                          ? 2
                          : static_cast<std::uint8_t>(image.ids[k] == 6 ? 6 : 0);
        }
        bytes(mask, moving);
      }
      if (daylight) {
        report["sun_degrees"].push_back(light.sun_elevation_deg);
        report["gi_pixels"].push_back(image.gi_pixels);
      }
      report["trajectory"].push_back(
          {i, pan, std::ranges::count(image.ids, 9U), std::ranges::count(image.ids, 10U)});
    }
  }
  void pairs(const Reach& stream) {
    // Reuse the same reconstructed particles and the same exposure. A
    // second simulation launch would also change the order of splat sums.
    const auto fixed = light;
    light.fog = light.clouds = light.bloom = light.spray_light = false;
    still(stream, falls, 150, "before", vista, true);
    light = fixed;
    still(stream, falls, 150, "after", vista, true);
    const auto isolate = [&](const char* name, bool render::Effects::* flag,
                             bool all_views = false) {
      light.*flag = false;
      still(stream, falls, 150, name, vista, all_views);
      light = fixed;
    };
    isolate("no-fog", &render::Effects::fog);
    isolate("no-clouds", &render::Effects::clouds, true);
    isolate("no-bloom", &render::Effects::bloom);
    isolate("no-spray-light", &render::Effects::spray_light);
    still(stream, falls, 150, "repeat", vista);
    // Keep material shading and transmission fixed. Only remove the CSM
    // shadow term inside the air column for the light-shaft comparison.
    isolate("no-volume-shadows", &render::Effects::volume_shadows, true);
    // Aim through the impact plume at both clear sky and solid receivers.
    constexpr render::Camera beneath{{2.83F, -.58F, -2.25F}, {1.67F, -.42F, -1.37F}, 87};
    still(stream, falls, 150, "beneath", beneath);
    light.spray_light = false;
    still(stream, falls, 150, "beneath-control", beneath);
    light = fixed;
    light.spray_layer = false;
    still(stream, falls, 150, "receiver", beneath);
    light = fixed;
  }
  void sequence(const Reach& stream, const std::string& name, bool film = false) {
    const bool live = name == "live", control = name == "control";
    const auto output = control ? "no-bloom.rgba" : live ? "live.rgba" : "frames.rgba";
    std::ofstream video(root / output, std::ios::binary);
    std::ofstream masks, depth, decisions;
    if (!film && !control) {
      decisions.open(root / (live ? "live-taa.u8" : "taa.u8"), std::ios::binary);
      masks.open(root / (live ? "live-mask.u8" : "mask.u8"), std::ios::binary);
      depth.open(root / (live ? "live-depth.f32" : "depth.f32"), std::ios::binary);
    }
    render::Readback image;
    std::vector<std::uint8_t> ids;
    const auto base = film ? travel(0) : vista;
    // Reset and prime both TAA paths identically before recording the first
    // Halton period. The held and panning halves share continuous history.
    draw(stream, falls, 150, base, nullptr, false, false);
    // Settle the meter under the arch before starting the dolly.
    const auto warmup = film ? 240U : 16U;
    for (unsigned i = 0; i < warmup; ++i) {
      draw(stream, falls, 150, base, nullptr, true, false);
    }
    report["warmup"][name] = warmup;
    const auto accumulated = m.taa_frames;
    for (unsigned i = 0; i < (film ? 480U : 64U); ++i) {
      auto camera = film ? travel(float(i) / 479) : vista;
      if (!film && i >= 32) {
        const float delta = float(i - 31) * .001F;
        camera.eye.y += delta;
        camera.target.y += delta;
      }
      const auto tick = film || live ? 151 + i : 150U;
      draw(stream, falls, tick, camera, &image, true, false);
      bytes(video, image.rgba);
      Json row{
          {"motion_tick", tick},
          {"camera_pose", pose(camera, image.far_clip)},
          {"active_spray", std::ranges::count(image.ids, 10U)},
          {"active_bands", std::ranges::count(image.ids, 9U)},
          {"far_pixels", std::ranges::count_if(image.depth_m, [](float z) { return z >= 1024; })}};
      add_optics(row, image);
      if (!film) {
        ids.resize(image.ids.size());
        std::ranges::transform(image.ids, ids.begin(),
                               [](auto id) { return static_cast<std::uint8_t>(id); });
        Fingerprint geometry;
        geometry.update(std::as_bytes(std::span(ids)));
        geometry.update(std::as_bytes(std::span(image.depth_m)));
        row["geometry"] = geometry.result();
        if (control) {
          if (report.at("trajectory").at(i).at("geometry") != row.at("geometry")) {
            throw std::runtime_error("Mismatched geometry in bloom control");
          }
        } else {
          bytes(masks, ids);
          bytes(decisions, image.taa_decisions);
          bytes(depth, image.depth_m);
        }
      }
      report[name].push_back(std::move(row));
    }
    const auto reused = m.taa_frames - accumulated;
    report["taa_reuse"][name] = reused;
    if (reused != report.at(name).size()) {
      throw std::runtime_error("TAA history lost during continuous sequence");
    }
  }
  void atmosphere(std::string_view mode) {
    Reach stream(true, true, false, 0, false, false, true);
    stream.scene.playing = true;
    if (mode == "atmosphere-pair") {
      light.auto_exposure = false;
    }
    report = setup(stream);
    for (unsigned tick = 0; tick < 150; ++tick) {
      draw(stream, falls, tick, mode == "atmosphere" ? travel(0) : vista, nullptr, true, false);
    }
    if (mode == "atmosphere-pair") {
      pairs(stream);
    } else if (mode == "atmosphere") {
      sequence(stream, "trajectory", true);
    } else {
      const auto configured = light;
      light.auto_exposure = false;
      sequence(stream, "trajectory");
      light.bloom = false;
      sequence(stream, "control");
      light = configured;
      sequence(stream, "live");
      // Meter the dark underside of the capstone, then sky, then stone.
      // No jitter or simulation step may perturb the histogram within a hold.
      constexpr render::Camera dark{{6.93F, 0, 1.38F}, {6.67F, .17F, 2.85F}, 41};
      constexpr render::Camera bright{{4.42F, 1.1F, .82F}, {1.22F, -1.3F, 3.47F}, 41};
      render::Readback image;
      for (auto camera : {dark, bright, dark}) {
        for (unsigned i = 0; i < 60; ++i) {
          draw(stream, falls, 214, camera, &image, false, false);
          Json row{{"motion_tick", 214}, {"camera_pose", pose(camera, image.far_clip)}};
          add_optics(row, image);
          report["adaptation"].push_back(std::move(row));
        }
      }
    }
  }
  void activity(const Reach& stream, unsigned tick, const render::Readback* previous = nullptr) {
    render::Readback image;
    draw(stream, falls, tick, hero, &image, true);
    add_optics(report, image);
    report["active_bands"] = std::ranges::count(image.ids, 9U);
    report["active_spray"] = std::ranges::count(image.ids, 10U);
    report["active_foam"] =
        std::ranges::count_if(image.whitewater, [](auto c) { return c[0] > .25F; });
    if (previous) {
      std::size_t changed = 0;
      for (std::size_t i = 0; i < image.ids.size(); ++i) {
        if ((image.ids[i] == 10U) != (previous->ids.at(i) == 10U) &&
            image.rgba[i] != previous->rgba.at(i)) {
          ++changed;
        }
      }
      report["changed_spray_pixels"] = changed;
    }
  }
  void benchmark(std::size_t (*heap)(), bool sync) {
    Reach stream(true, true);
    if (sync) {
      for (unsigned t = 0; t < 119; ++t) {
        draw(stream, falls, t, hero, nullptr, true);
      }
      render::Readback previous;
      draw(stream, falls, 119, hero, &previous, true);
      activity(stream, 120, &previous);
      return;
    }
    std::vector<std::array<double, 8>> rows(1800);
    std::vector<double> ao(rows.size()), compose(rows.size()), display(rows.size()),
        bounce(rows.size()), contacts(rows.size()), fog(rows.size()), cull(rows.size()),
        resolve(rows.size());
    for (unsigned t = 0; t < 300; ++t) {
      draw(stream, falls, t, hero, nullptr, true);
    }
    check(renderer.collect());
    check(renderer.collect());
    std::size_t done = 0;
    std::uint64_t headroom = ~std::uint64_t{};
    auto collect = [&] {
      bounce.at(done) = m.gi_ms;
      contacts.at(done) = m.contact_ms;
      fog.at(done) = m.fog_ms;
      cull.at(done) = m.pass_ms[0] - m.field_upload_ms;
      resolve.at(done) = m.resolve_ms;
      ao.at(done) = m.pass_ms[5];
      compose.at(done) = m.pass_ms[6] - m.resolve_display_ms;
      display.at(done) = m.resolve_display_ms;
      auto& row = rows.at(done++);
      row[1] = m.gpu_ms;
      row[2] = m.field_upload_ms + m.snapshot_ms + m.surface_ms + m.pass_ms[2];
      row[3] = m.pass_ms[5] + m.pass_ms[6];
      row[4] = m.prepare_ms;
      row[5] = m.field_upload_ms;
      row[6] = m.opaque_ms;
      row[7] = m.pass_ms[1];
      headroom = std::min(headroom, m.vram_budget_bytes - m.vram_used_bytes);
    };
    auto before = heap();
    auto start = Clock::now();
    for (unsigned i = 0; i < 1800; ++i) {
      auto begin = Clock::now();
      draw(stream, falls, i + 300, hero, nullptr, true);
      rows[i][0] = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
      if (i >= 2) {
        collect();
      }
    }
    for (unsigned i = 0; i < 2; ++i) {
      check(renderer.collect());
      collect();
    }
    auto elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    auto allocations = heap() - before;
    report["setup_calls"] = before;
    report["heap"] = allocations;
    report["fps"] = 1800 / elapsed;
    report["headroom"] = headroom;
    report["timings_ms"] = rows;
    report["gi_ms"] = bounce;
    report["contact_ms"] = contacts;
    report["fog_ms"] = fog;
    report["cull_ms"] = cull;
    report["resolve_ms"] = resolve;
    report["post_breakdown_ms"] = {{"gtao", ao}, {"compose", compose}, {"taa_display", display}};
    activity(stream, 2100);
    if (allocations || done != 1800) {
      throw std::runtime_error("Invalid measured frame loop");
    }
  }
  void gravel() {
    // Expose the 4K river bed at low water. The three closed scans cross
    // the same horizontal receiver at -270 mm, with no proxy in the draw.
    Reach bed(false, false, false, 0, false, true);
    bed.scans = {{4, 0, {-.13F, .04F, -.255F}, .36F, .31F},
                 {4, 0, {.01F, -.06F, -.259F}, .26F, -.83F},
                 {4, 0, {.12F, .03F, -.25F}, .42F, .04F}};
    constexpr render::Camera close{{.36F, -.48F, .12F}, {0, 0, -.26F}, 32};
    light.sun_elevation_deg = 58;
    still(bed, {}, 0, "gravel", close);
    light.contacts = false;
    still(bed, {}, 0, "gravel-off", close);
    light.contacts = true;
  }
  void proof(bool quick, bool pair) {
    const render::Rapids all{true, true, 1, 1.65F};
    Reach stream(true, true);
    for (unsigned t = 0; t <= 150; ++t) {
      if (t == 149) {
        still(stream, all, t, "prior", hero, true);
      } else if (t == 150) {
        still(stream, all, t, "main", hero, true);
        if (pair) {
          // Reuse the solver at exactly the same tick. Independent SPH
          // launches need not agree at every wet, moving silhouette.
          light.gi = false;
          still(stream, all, t, "no-gi", hero, true);
          light.gi = true;
          light.contacts = false;
          still(stream, all, t, "no-contacts", hero, true);
          light.contacts = true;
          // Contact hits belong to the surface behind translucent spray.
          // Record its exact post-water depth and material at this tick.
          light.spray_layer = false;
          still(stream, all, t, "receiver", hero);
          light.spray_layer = true;
        }
      } else {
        draw(stream, all, t, hero);
      }
    }
    if (quick) {
      return;
    }
    for (auto name : {"clear", "no-foam", "no-falls", "off", "blocked", "unblocked", "moved"}) {
      std::string_view label = name;
      bool occlusion = label == "blocked" || label == "unblocked";
      edit_start = Clock::now();
      Reach scene(true, true, label == "blocked", label == "moved" ? .83F : 0.F);
      auto r = all;
      if (label == "clear" || label == "off") {
        r.sediment = 0;
      }
      if (label == "no-foam" || label == "off") {
        r.foam = false;
      }
      if (label == "no-falls" || label == "off") {
        r.falls = false;
      }
      auto camera = occlusion ? lip : hero;
      for (unsigned t = 0; t < 150; ++t) {
        draw(scene, r, t, camera);
      }
      still(scene, r, 150, name, camera);
    }
    for (bool stones : {false, true}) {
      Reach channel(false, stones);
      render::Rapids r{true, false, 0, 1.65F};
      for (unsigned t = 0; t < 150; ++t) {
        draw(channel, r, t, rocks);
      }
      still(channel, r, 150, stones ? "rocks" : "open", rocks);
    }
    Reach slab(false, false, false, 0, true);
    const render::Camera gauge{{0, 0, 5}, {.001F, 0, 0}, 47};
    still(slab, {true, false, 1, 0, false, true}, 0, "silt", gauge);
    still(slab, {true, false, 0, 0, false, true}, 0, "clean", gauge);
    Reach ledge(true, false);
    for (unsigned t = 0; t < 150; ++t) {
      draw(ledge, all, t, lip);
    }
    still(ledge, all, 150, "ledge", lip, true);
    Reach channel(false, false);
    render::Rapids tracer{true, false, 0, 1, true};
    for (unsigned t = 0; t <= 42; ++t) {
      if (t == 0 || t == 30 || t == 42) {
        still(channel, tracer, t, "tracer-" + std::to_string(t));
      } else {
        draw(channel, tracer, t, hero);
      }
    }
  }
};
} // namespace
int rapids(std::span<char*> args, std::size_t (*heap)()) try {
  if (args.size() < 4 || std::string_view(args[1]) != "--headless") {
    return 2;
  }
  const std::string_view mode = args[2];
  const bool atmosphere =
      mode == "atmosphere" || mode == "atmosphere-pair" || mode == "atmosphere-test";
  render::Effects light;
  light.auto_exposure = mode != "dive";
  light.sun_elevation_deg = atmosphere ? 55.F : 51.F;
  light.horizon = atmosphere || mode == "benchmark" || mode == "benchmark-sync";
  for (std::string_view key : args.subspan(4)) {
    if (key == "--no-gi" && mode != "gi-pair") {
      light.gi = false;
    } else if (key == "--no-fog") {
      light.fog = false;
    } else if (key == "--no-clouds") {
      light.clouds = false;
    } else if (key == "--no-bloom") {
      light.bloom = false;
    } else if (key == "--no-auto-exposure") {
      light.auto_exposure = false;
    } else {
      return 2;
    }
  }
  const bool validate = mode == "gravel" || mode == "pilot" || mode == "gi-pair" ||
                        mode == "proof" || mode == "views" || mode == "demo-sync" ||
                        mode == "atmosphere-pair" || mode == "atmosphere-test" ||
                        mode == "benchmark-sync" || mode == "dive";
  const bool demo = mode == "preview" || mode == "demo" || mode == "demo-sync";
  const bool film = mode == "movie" || mode == "--no-taa" || demo || mode == "daylight";
  if (!validate && !film && !atmosphere && !(mode == "benchmark" && heap)) {
    return 2;
  }
  Trial run(args[3], validate,
            film && mode != "preview" && mode != "daylight" ? 720U
            : (mode == "views" || mode == "gi-pair")        ? 540U
                                                            : 1080U);
  run.light = light;
  run.report = run.switches();
  if (atmosphere) {
    run.atmosphere(mode);
  } else if (mode == "benchmark" || mode == "benchmark-sync") {
    run.benchmark(heap, validate);
  } else if (film) {
    run.movie(mode != "--no-taa", demo, mode == "daylight");
  } else if (mode == "gravel") {
    run.gravel();
  } else if (mode == "dive") {
    run.dive();
  } else {
    run.proof(mode == "views" || mode == "pilot" || mode == "gi-pair", mode == "gi-pair");
  }
  check(run.renderer.shutdown());
  const auto& m = run.m;
  run.report.update(Json{{"mode", mode},
                         {"binary", binary_hash()},
                         {"device", m.device},
                         {"samples", m.samples},
                         {"taa_frames", m.taa_frames},
                         {"validation", m.validate_sync},
                         {"errors", m.validation_errors},
                         {"warnings", m.validation_warnings},
                         {"sync", m.sync_errors},
                         {"peak_bytes", m.peak_bytes},
                         {"budget_checks", m.budget_checks},
                         {"frames", m.completed_frames},
                         {"width", m.render_width},
                         {"height", m.render_height}});
  write_report(run.root, run.report);
  if ((validate && !m.validate_sync) || m.validation_errors || m.validation_warnings ||
      m.sync_errors) {
    std::cerr << m.validation_message << '\n';
    return 3;
  }
  std::cout << mode << " frames " << m.completed_frames << '\n';
  return 0;
} catch (const Failure& failure) {
  std::cerr << failure.status.code << " " << failure.what() << '\n';
  return failure.status.exit_code;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 3;
}
} // namespace wind::capture
