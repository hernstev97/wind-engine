#include "failure.hpp"
#include "window_target.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <nlohmann/json.hpp>
#include <source_location>
#include <vector>
#include <wind/render/renderer.hpp>

namespace {
using wind::world::Status;

// A resizable host canvas exercises the real Vulkan presenter, including
// zero extents that a window manager may never expose through X11.
struct Canvas final : wind::render::WindowTarget {
  VkExtent2D size{960, 540};
  std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(std::size_t{960} * 540);
  std::span<std::uint32_t> offscreen_pixels() noexcept override {
    return pixels;
  }
  [[nodiscard]] std::span<const char* const> extensions() const noexcept override {
    static constexpr std::array names{VK_KHR_SURFACE_EXTENSION_NAME};
    return names;
  }
  VkSurfaceKHR surface(VkInstance) noexcept override {
    return {};
  }
  [[nodiscard]] VkExtent2D extent() const noexcept override {
    return size;
  }
  Status attach(VkInstance, VkPhysicalDevice, VkDevice, std::uint32_t, VkQueue, VkFormat,
                std::uint32_t) noexcept override {
    return {};
  }
  Status overlay(VkCommandBuffer) noexcept override {
    return {};
  }
  void detach() noexcept override {}
};

void require(const Status& status) {
  if (!status) {
    throw wind::Failure{status};
  }
}
void check(bool valid, std::source_location where = std::source_location::current()) {
  if (!valid) {
    throw wind::Failure{{3, "RESIZE_MISMATCH", std::to_string(where.line()), {}, {}}};
  }
}
} // namespace

int main() try {
  using namespace wind::render;
  wind::platform::GpuLock lock;
  wind::world::World world;
  require(world.load_file("examples/terrain/hill_and_lake.json"));
  const auto scene = world.snapshot();
  Frame frame{*scene, {{0, -18, 8}, {0, 0, 0}, 55}};
  Canvas canvas;
  Metrics metrics;
  Renderer renderer;
  Options options;
  options.validation = true;
  require(renderer.start(lock, options, metrics, &canvas));
  nlohmann::json result;
  for (const auto size :
       {VkExtent2D{960, 540}, {0, 0}, {0, 720}, {1111, 0}, {1111, 777}, {4096, 2304}, {960, 540}}) {
    const auto count = metrics.presented_frames;
    canvas.size = size;
    if (!size.width || !size.height) {
      require(renderer.draw(frame));
      check(metrics.presented_frames == count && metrics.completed_frames == count);
    } else {
      canvas.pixels.resize(std::size_t{size.width} * size.height);
      Readback image;
      const auto resets = metrics.taa_resets;
      require(renderer.draw(frame, &image));
      check(metrics.taa_resets == resets + 1);
      check(image.cols == std::min(size.width, 3840U) &&
            image.rows == std::min(size.height, 2160U));
      check(metrics.presented_frames == count + 1 && image.ids.size() == image.rgba.size() &&
            std::ranges::count(image.ids, water_id) > 100 &&
            image.depth_m.size() == image.ids.size());
      if (size.width == image.cols) {
        check(image.rgba == canvas.pixels);
      }
    }
    result["steps"].push_back({{"size", {size.width, size.height}},
                               {"render", {metrics.render_width, metrics.render_height}},
                               {"presented", metrics.presented_frames}});
  }
  // Verify a live reprojected frame followed by a cut, rollback and
  // toggle. A reset must match a fresh render of the very same pose.
  const auto step = [&](float x, std::uint64_t tick, bool reuse) {
    frame.camera.eye.x = x;
    frame.motion_tick = tick;
    const auto before = metrics.taa_frames;
    const auto resets = metrics.taa_resets;
    Readback shot;
    require(renderer.draw(frame, &shot));
    check(metrics.taa_frames == before + (reuse ? 1U : 0U));
    check(metrics.taa_resets == resets + (frame.effects.taa && !reuse ? 1U : 0U));
    return shot.rgba;
  };
  step(.01F, 1, true);
  const auto cut = step(3.F, 2, false);
  step(3.01F, 3, true);
  check(step(3.F, 2, false) == cut);
  frame.effects.taa = false;
  step(3.01F, 3, false);
  frame.effects.taa = true;
  check(step(3.F, 2, false) == cut);
  auto stopped = *scene;
  stopped.playing = false;
  Frame still{stopped, frame.camera, 2};
  Readback stopped_image;
  require(renderer.draw(still, &stopped_image));
  check(stopped_image.rgba == cut);
  still.camera.eye.x += .01F;
  require(renderer.draw(still));
  check(step(3.F, 2, false) == cut);
  result["taa_frames"] = metrics.taa_frames;
  result["taa_resets"] = metrics.taa_resets;
  require(renderer.shutdown());
  result["peak_bytes"] = metrics.peak_bytes;
  check(metrics.validate_sync && !metrics.validation_errors && !metrics.validation_warnings &&
        !metrics.sync_errors && metrics.peak_bytes <= max_local_bytes);
  result["sync_errors"] = metrics.sync_errors;
  result["validation_errors"] = metrics.validation_errors;
  result["validation_warnings"] = metrics.validation_warnings;
  result["validate_sync"] = metrics.validate_sync;
  // At 3/4 scale the source sample center is (x + .5) * .75 - .5.
  // Compare the actual blit against both linear and nearest reconstruction.
  options.quality = Quality::fast;
  require(renderer.start(lock, options, metrics, &canvas));
  Readback fast;
  require(renderer.draw(frame, &fast));
  check(fast.cols == 720 && fast.rows == 405 && metrics.samples == 1);
  unsigned distinct = 0;
  for (unsigned y = 1; y + 1 < canvas.size.height; ++y) {
    for (unsigned x = 1; x + 1 < canvas.size.width; ++x) {
      const auto u = (x + .5) * .75 - .5, v = (y + .5) * .75 - .5;
      const auto a = static_cast<unsigned>(u), b = static_cast<unsigned>(v);
      const auto red = [&](unsigned i, unsigned j) {
        return static_cast<double>(fast.rgba.at(j * fast.cols + i) & 255U);
      };
      const auto top = std::lerp(red(a, b), red(a + 1, b), u - a);
      const auto bottom = std::lerp(red(a, b + 1), red(a + 1, b + 1), u - a);
      const auto actual = static_cast<double>(canvas.pixels.at(y * canvas.size.width + x) & 255U);
      check(std::abs(actual - std::lerp(top, bottom, v - b)) <= 2);
      const auto nearest =
          red(static_cast<unsigned>(std::lround(u)), static_cast<unsigned>(std::lround(v)));
      distinct += std::abs(actual - nearest) > 2 ? 1U : 0U;
    }
  }
  require(renderer.shutdown());
  check(distinct > 1000 && metrics.validate_sync);
  result["linear_differs_from_nearest"] = distinct;
  std::cout << result.dump() << '\n';
  return 0;
} catch (const wind::Failure& failure) {
  const auto& error = failure.status;
  std::cerr << error.code << ' ' << error.message << '\n';
  return error.exit_code;
} catch (...) {
  return 3;
}
