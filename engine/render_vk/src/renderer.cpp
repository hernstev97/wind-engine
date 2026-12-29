#include "error.hpp"
#include "presenter.hpp"
#include "scene_pass.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>
#include <thread>
#include <utility>
#include <wind/render/renderer.hpp>

namespace wind::render {
namespace {
template <class Operation> world::Status run_checked(Operation operation) noexcept {
  try {
    operation();
    return {};
  } catch (Failure& result) {
    return std::move(result.status);
  } catch (const std::bad_alloc&) {
    return {4, "OUT_OF_MEMORY", {}, {}, {}};
  } catch (...) {
    return {3, "RENDER_FAILED", {}, {}, {}};
  }
}
VkExtent2D render_size(VkExtent2D drawable, Quality quality) {
  constexpr VkExtent2D uhd{3840, 2160};
  if (quality == Quality::ultra_hd) {
    return uhd;
  }
  const bool fast = quality == Quality::fast;
  const auto scale = std::min({fast ? .75 : 1., (fast ? 1280. : 3840.) / drawable.width,
                               (fast ? 720. : 2160.) / drawable.height});
  const auto scaled = [scale](std::uint32_t n) {
    return std::max(1U, static_cast<std::uint32_t>(std::round(n * scale)));
  };
  return {scaled(drawable.width), scaled(drawable.height)};
}
} // namespace

struct Renderer::Impl {
  explicit Impl(Metrics& state, const Options& options)
      : gpu(state), pass(gpu), quality(options.quality),
        preset{options.image_height * 16U / 9U, options.image_height} {}

  detail::Device gpu;
  detail::ScenePass pass;
  std::unique_ptr<detail::Presenter> presenter;
  Quality quality;
  VkExtent2D preset;
  std::uint32_t next{}, pending{};
  bool temporal{};

  // No borrowed Frame, span or snapshot survives draw. Only synchronous
  // captures need the meadow again to verify the GPU's exact instance IDs.
  void collect(const placement::MeadowInstancePacker* meadow = nullptr,
               Readback* capture = nullptr) {
    if (!pending) {
      return;
    }
    gpu.index = (next + detail::Device::flight_count - pending) % detail::Device::flight_count;
    gpu.retire();
    --pending;
    pass.finish(meadow, capture);
    ++gpu.metrics.completed_frames;
    gpu.validate();
  }

  void drain() {
    while (pending) {
      collect();
    }
  }

  void draw(const Frame& frame, Readback* capture, bool verify_presentation) {
    auto* target = frame.warmup ? nullptr : presenter.get();
    auto* presented = verify_presentation ? capture : nullptr;
    const detail::Budget::Scope scope(gpu.budget);
    const auto start = std::chrono::steady_clock::now();
    gpu.budget.guard();
    const bool host_copy = target && !gpu.surface;
    if (capture || host_copy) {
      drain();
    } else if (pending == detail::Device::flight_count) {
      collect();
    }
    gpu.index = next;
    const auto drawable = target ? target->acquire(presented != nullptr) : preset;
    if (!drawable.width || !drawable.height) {
      if (capture) {
        detail::fail(5, "NO_DRAWABLE", "Cannot capture a minimized window");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
      return;
    }
    // Priming the solver does not acquire a swapchain image. Keep the last
    // actual render extent, including quality scaling, across scene resets.
    auto size = frame.freeze_at_preset ? preset : render_size(drawable, quality);
    if (frame.warmup && gpu.metrics.render_width && gpu.metrics.render_height) {
      size = {gpu.metrics.render_width, gpu.metrics.render_height};
    }
    if (size.width != gpu.metrics.render_width || size.height != gpu.metrics.render_height ||
        temporal != frame.effects.taa) {
      drain();
      gpu.index = next;
      pass.resize(size, frame.effects.taa);
      temporal = frame.effects.taa;
    }
    const auto prepare = std::chrono::steady_clock::now();
    pass.prepare(frame, capture != nullptr);
    gpu.begin();
    pass.record(frame, capture != nullptr);
    gpu.metrics.prepare_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prepare)
            .count();
    if (target) {
      target->compose(pass.final_color, presented != nullptr);
    }
    gpu.submit(target ? target->available() : VK_NULL_HANDLE,
               target ? target->finished() : VK_NULL_HANDLE);
    next = (next + 1) % detail::Device::flight_count;
    gpu.metrics.peak_in_flight = std::max(gpu.metrics.peak_in_flight, ++pending);
    if (target) {
      target->present();
    }
    if (capture || host_copy) {
      collect(frame.meadow, capture);
      if (target) {
        target->read(presented);
      }
    }
    ++gpu.metrics.submitted_frames;
    gpu.metrics.frame_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    gpu.budget.guard();
    gpu.validate();
  }
};

Renderer::Renderer() noexcept = default;
Renderer::~Renderer() {
  (void)shutdown();
}

world::Status Renderer::start(const platform::GpuLock& lock, const Options& options,
                              Metrics& metrics, WindowTarget* window) noexcept {
  if (!lock.held()) {
    return {5, lock.busy() ? "GPU_BUSY" : "LOCK_ERROR", {}, {}, {}};
  }
  if (impl_) {
    return {3, "ALREADY_STARTED", {}, {}, {}};
  }
  auto result = run_checked([&] {
    metrics = {};
    if (!options.image_height || options.image_height > 2160) {
      detail::fail(2, "IMAGE_SIZE", "Expected 1 to 2160 rows");
    }
    impl_ = std::make_unique<Impl>(metrics, options);
    const detail::Budget::Scope scope(impl_->gpu.budget);
    impl_->gpu.init(options, window);
    impl_->pass.init(options);
    if (window) {
      impl_->presenter = std::make_unique<detail::Presenter>(impl_->gpu, *window);
    }
    impl_->gpu.validate();
  });
  if (!result) {
    (void)shutdown();
  }
  return result;
}

world::Status Renderer::draw(const Frame& frame, Readback* capture,
                             bool verify_presentation) noexcept {
  if (!impl_) {
    return {3, "NO_RENDERER", {}, {}, {}};
  }
  return run_checked([&] { impl_->draw(frame, capture, verify_presentation); });
}

world::Status Renderer::reset_scene() noexcept {
  if (!impl_) {
    return {3, "NO_RENDERER", {}, {}, {}};
  }
  return run_checked([&] {
    const detail::Budget::Scope scope(impl_->gpu.budget);
    impl_->drain();
    impl_->pass.reset_scene();
    impl_->gpu.budget.guard();
    impl_->gpu.validate();
  });
}

world::Status Renderer::collect() noexcept {
  if (!impl_) {
    return {3, "NO_RENDERER", {}, {}, {}};
  }
  return run_checked([&] { impl_->collect(); });
}

world::Status Renderer::reload_shaders(std::span<const ShaderModule> modules) noexcept {
  if (!impl_) {
    return {3, "NO_RENDERER", {}, {}, {}};
  }
  return run_checked([&] {
    const detail::Budget::Scope scope(impl_->gpu.budget);
    impl_->drain();
    impl_->pass.reload_shaders(modules);
  });
}

world::Status Renderer::shutdown() noexcept {
  if (!impl_) {
    return {};
  }
  auto& state = impl_->gpu.metrics;
  auto completion = run_checked([&] { impl_->drain(); });
  const VkResult idle = impl_->gpu.handle ? vkDeviceWaitIdle(impl_->gpu.handle) : VK_SUCCESS;
  // Resource destructors bind their own dispatch while the device is still alive.
  impl_.reset();
  if (!completion) {
    return completion;
  }
  return run_checked([&] {
    detail::check(idle, "Shutdown");
    if (state.validation_errors || state.validation_warnings) {
      detail::fail(3, "VALIDATION_FAILED", state.validation_message);
    }
  });
}

} // namespace wind::render
