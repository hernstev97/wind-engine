#include "error.hpp"
#include "presenter.hpp"
#include "scene_pass.hpp"

#include <chrono>
#include <memory>
#include <new>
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
} // namespace

struct Renderer::Impl {
  explicit Impl(Metrics& state) : gpu(state), pass(gpu) {}

  detail::Device gpu;
  detail::ScenePass pass;
  std::unique_ptr<detail::Presenter> presenter;

  void draw(const Frame& frame, Readback* capture, bool verify_presentation) {
    auto* presented = verify_presentation ? capture : nullptr;
    const detail::Budget::Scope scope(gpu.budget);
    const auto start = std::chrono::steady_clock::now();
    gpu.budget.guard();
    pass.prepare(frame, capture != nullptr);
    if (presenter) {
      presenter->acquire(presented != nullptr);
    }
    gpu.begin();
    pass.record(frame, capture != nullptr);
    gpu.metrics.prepare_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (presenter) {
      presenter->compose(pass.final_color, presented != nullptr);
      gpu.submit(presenter->available(), presenter->finished());
      presenter->present();
    } else {
      gpu.submit(VK_NULL_HANDLE, VK_NULL_HANDLE);
    }
    gpu.wait();
    const std::chrono::duration<double, std::milli> elapsed =
        std::chrono::steady_clock::now() - start;
    gpu.metrics.frame_ms = elapsed.count();
    gpu.budget.guard();
    gpu.validate();
    pass.finish(frame, capture);
    if (presenter) {
      presenter->read(presented);
    }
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
    impl_ = std::make_unique<Impl>(metrics);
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

world::Status Renderer::reload_shaders(std::span<const ShaderModule> modules) noexcept {
  if (!impl_) {
    return {3, "NO_RENDERER", {}, {}, {}};
  }
  return run_checked([&] {
    const detail::Budget::Scope scope(impl_->gpu.budget);
    impl_->pass.reload_shaders(modules);
  });
}

world::Status Renderer::shutdown() noexcept {
  if (!impl_) {
    return {};
  }
  auto& state = impl_->gpu.metrics;
  const VkResult idle = impl_->gpu.handle ? vkDeviceWaitIdle(impl_->gpu.handle) : VK_SUCCESS;
  // Resource destructors bind their own dispatch while the device is still alive.
  impl_.reset();
  return run_checked([&] {
    detail::check(idle, "Shutdown");
    if (state.validation_errors || state.validation_warnings) {
      detail::fail(3, "VALIDATION_FAILED", state.validation_message);
    }
  });
}

} // namespace wind::render
