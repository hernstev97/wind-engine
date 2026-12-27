#include "asset.hpp"
#include "reload.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
void check(bool valid, std::string_view reason) {
  if (!valid) {
    std::cerr << reason << '\n';
    std::exit(1);
  }
}

// A long decode followed by two rapid file saves must never publish an
// obsolete generation. Hold the second, completed result while paused.
void superseded() {
  wind::capture::Job<int> job;
  std::promise<void> release;
  auto finish = release.get_future();
  std::promise<void> next_ready;
  int accepted = 0;
  auto accept = [&](int result) {
    check(!accepted && result == 3, "Obsolete or duplicate job");
    accepted = result;
  };
  job.invalidate();
  job.pump(
      [&] {
        finish.wait();
        return 1;
      },
      accept);
  job.invalidate();
  job.invalidate();
  release.set_value();
  auto signalled = next_ready.get_future();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (signalled.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
    check(std::chrono::steady_clock::now() < deadline, "Second job not scheduled");
    job.pump(
        [&] {
          next_ready.set_value();
          return 3;
        },
        accept);
  }
  job.pump([] { return 4; }, accept, true);
  check(!accepted, "Paused device received a new asset");
  while (!accepted) {
    check(std::chrono::steady_clock::now() < deadline, "Lost ready result");
    job.pump([] { return 5; }, accept);
    std::this_thread::yield();
  }
}
} // namespace

int main(int argc, char** argv) {
  check(argc == 2, "Fixture folder required");
  const std::filesystem::path directory(argv[1]);
  superseded();
  for (const auto* name : {"short", "tall", "blue"}) {
    const auto loaded = wind::capture::load_asset(directory / name);
    check(loaded.status && loaded.model, "Cannot load generated marker");
    const auto& model = *loaded.model;
    const bool tall = std::string_view(name) != "short";
    check(model.vertices.size() == 180 && model.width == 256 && model.height == 128 &&
              model.rgba.size() == std::size_t{4} * 256 * 128 && model.metallic == .1F &&
              model.roughness == .5F && std::abs(model.high.z - (tall ? 4.59F : 2.14F)) < .001F &&
              std::abs(model.low.z + .5F) < .001F && model.high.y == .24F &&
              model.low.x == -1.69F && model.manifest_hash.size() == 64,
          "Wrong scale, axes, texture or material");
    const auto center = static_cast<std::size_t>((64 * 256 + 128) * 4);
    check((model.rgba[center + 2] > model.rgba[center]) == (std::string_view(name) == "blue"),
          "Wrong material texel");
  }
  constexpr std::array names{"hash", "license", "uri",     "index", "truncated",
                             "glTF", "png",     "symlink", "range", "material"};
  constexpr std::array codes{"ASSET_HASH",   "LICENSE_REQUIRED", "INVALID_GLTF",    "INVALID_GLTF",
                             "INVALID_GLTF", "INVALID_ASSET",    "INVALID_TEXTURE", "ASSET_FILE",
                             "INVALID_GLTF", "INVALID_GLTF"};
  for (std::size_t i = 0; i < names.size(); ++i) {
    const auto bad = wind::capture::load_asset(directory / names[i]);
    std::cout << names[i] << ' ' << bad.status.code << '\n';
    check(!bad.model && bad.status.exit_code == 2 && bad.status.code == codes[i],
          "Unexpected asset result");
  }
}
