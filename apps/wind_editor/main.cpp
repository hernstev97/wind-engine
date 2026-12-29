#ifdef WIND_EDITOR_HEAP_PROBE
#include "heap_counter.hpp"
#endif
#include "application.hpp"
#include "budget.hpp"
#include "controls.hpp"
#include "window_target.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using wind::render::detail::Budget;
using wind::world::Status;

PFN_vkVoidFunction load_function(const char* name, void* context) {
  const std::string_view function(name);
  if (function == "vkAllocateMemory") {
    return reinterpret_cast<PFN_vkVoidFunction>(Budget::allocate);
  }
  if (function == "vkFreeMemory") {
    return reinterpret_cast<PFN_vkVoidFunction>(Budget::release);
  }
  return vkGetInstanceProcAddr(static_cast<VkInstance>(context), name);
}

struct OverlayError final : std::exception {
  explicit OverlayError(VkResult value) : result(value) {}
  VkResult result;
};

void check_result(VkResult result) {
  if (result < 0) {
    throw OverlayError{result};
  }
}

Status overlay_error(VkResult result) {
  if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) {
    return {4, "OUT_OF_MEMORY", "ImGui allocation failed", {}, {}};
  }
  return {5, "EDITOR_BACKEND", "Failed to render editor controls", {}, {}};
}

class Desktop final : public wind::capture::Editor, public wind::render::WindowTarget {
public:
  [[nodiscard]] Status open(std::uint32_t rows, const wind::capture::PanelSize* headless) override {
    rows_ = rows;
    if (headless) {
      // No SDL initialization, video driver, display connection or Vulkan surface.
      pixels_.resize(static_cast<std::size_t>(rows) * (rows * 16 / 9));
    } else {
      SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
      if (SDL_getenv("DISPLAY")) {
        SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "x11", SDL_HINT_DEFAULT);
      }
      if (!SDL_Init(SDL_INIT_VIDEO)) {
        return {5, "SDL_VIDEO", SDL_GetError(), {}, {}};
      }
      sdl_initialized_ = true;
      window_.reset(SDL_CreateWindow("Wind Engine", static_cast<int>(rows * 16 / 9),
                                     static_cast<int>(rows),
                                     SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE));
      if (!window_) {
        return {5, "SDL_WINDOW", SDL_GetError(), {}, {}};
      }
      SDL_SetWindowMinimumSize(window_.get(), 960, 540);
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    controls_.bind_mouse(window_.get());
    controls_.theme(rows);
    if (headless) {
      const auto dimensions = extent();
      io.DisplaySize = {static_cast<float>(dimensions.width),
                        static_cast<float>(dimensions.height)};
      io.DeltaTime = 1.0F / 30;
#ifndef WIND_EDITOR_HEAP_PROBE
      controls_.trace(*headless);
#else
      io.DeltaTime = 1.F / 60;
#endif
      return {};
    }
    sdl_backend_ = ImGui_ImplSDL3_InitForVulkan(window_.get());
    if (!sdl_backend_) {
      return {5, "SDL_BACKEND", SDL_GetError(), {}, {}};
    }
    return {};
  }

  [[nodiscard]] std::span<std::uint32_t> offscreen_pixels() noexcept override {
    return window_ ? std::span<std::uint32_t>{} : std::span(pixels_);
  }

  [[nodiscard]] const wind::capture::Layout& layout() const noexcept override {
    return controls_.layout();
  }

  [[nodiscard]] wind::render::WindowTarget& target() noexcept override {
    return *this;
  }

  [[nodiscard]] std::span<const char* const> extensions() const noexcept override {
    if (!window_) {
      // The pinned ImGui loader also resolves its unused presentation helpers.
      // No platform extension, VkSurfaceKHR or swapchain is created here.
      static constexpr std::array extensions{VK_KHR_SURFACE_EXTENSION_NAME};
      return extensions;
    }
    std::uint32_t count = 0;
    const auto* values = SDL_Vulkan_GetInstanceExtensions(&count);
    return {values, count};
  }

  [[nodiscard]] VkSurfaceKHR surface(VkInstance instance) noexcept override {
    VkSurfaceKHR result{};
    if (!SDL_Vulkan_CreateSurface(window_.get(), instance, nullptr, &result)) {
      return VK_NULL_HANDLE;
    }
    return result;
  }

  [[nodiscard]] VkExtent2D extent() const noexcept override {
    if (!window_) {
      return {rows_ * 16 / 9, rows_};
    }
    int w = 0;
    int h = 0;
    if (!SDL_GetWindowSizeInPixels(window_.get(), &w, &h) || w < 1 || h < 1) {
      return {};
    }
    return {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
  }

  [[nodiscard]] Status attach(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                              std::uint32_t family, VkQueue queue, VkFormat format,
                              std::uint32_t images) noexcept override {
    try {
      if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3, load_function, instance)) {
        return {5, "EDITOR_LOADER", "Missing Vulkan dispatch entry", {}, {}};
      }
      format_ = format;
      ImGui_ImplVulkan_InitInfo init{};
      init.ApiVersion = VK_API_VERSION_1_3;
      init.Instance = instance;
      init.PhysicalDevice = physical;
      init.Device = device;
      init.QueueFamily = family;
      init.Queue = queue;
      init.DescriptorPoolSize = 32;
      init.MinImageCount = 2;
      init.ImageCount = images;
      init.UseDynamicRendering = true;
      init.CheckVkResultFn = check_result;
      init.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
      auto& rendering = init.PipelineInfoMain.PipelineRenderingCreateInfo;
      rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
      rendering.colorAttachmentCount = 1;
      rendering.pColorAttachmentFormats = &format_;
      if (!ImGui_ImplVulkan_Init(&init)) {
        return {5, "EDITOR_BACKEND", "Could not initialize ImGui", {}, {}};
      }
      return {};
    } catch (const OverlayError& error) {
      return overlay_error(error.result);
    } catch (...) {
      return {3, "EDITOR_INIT", {}, {}, {}};
    }
  }

  [[nodiscard]] wind::capture::Cursor cursor() const noexcept override {
    return controls_.cursor();
  }

  void set_state(const wind::capture::State& state) noexcept override {
    controls_.set_state(state);
  }

  [[nodiscard]] wind::capture::Input poll(const wind::capture::Event* sample) override {
    return controls_.poll(sample);
  }

  [[nodiscard]] wind::render::Footprint footprint() const noexcept override {
    return controls_.footprint();
  }

  [[nodiscard]] Status paused_frame(std::span<const std::uint32_t> pixels) noexcept override {
    try {
      set_software_backend(true);
      frame();
      return wind::editor::software_frame(window_.get(), rows_, pixels, pixels_);
    } catch (const std::bad_alloc&) {
      return {4, "OUT_OF_MEMORY", {}, {}, {}};
    } catch (...) {
      return {3, "PAUSE_DRAW", {}, {}, {}};
    }
  }

  void resume() noexcept override {
    if (window_) {
      SDL_DestroyWindowSurface(window_.get());
    }
    set_software_backend(false);
  }

  [[nodiscard]] Status overlay(VkCommandBuffer cmd) noexcept override {
    try {
      ImGui_ImplVulkan_NewFrame();
      frame();
      ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
      return {};
    } catch (const OverlayError& error) {
      return overlay_error(error.result);
    } catch (...) {
      return {3, "EDITOR_DRAW", {}, {}, {}};
    }
  }

  void detach() noexcept override {
    if (ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData) {
      ImGui_ImplVulkan_Shutdown();
    }
  }

  void close() noexcept override {
    controls_.release_mouse();
    if (sdl_backend_) {
      ImGui_ImplSDL3_Shutdown();
      sdl_backend_ = false;
    }
    if (ImGui::GetCurrentContext()) {
      ImGui::DestroyContext();
    }
    if (sdl_initialized_) {
      window_.reset();
      SDL_Quit();
      sdl_initialized_ = false;
    }
  }

private:
  static void set_software_backend(bool active) {
    constexpr auto capabilities = static_cast<unsigned>(ImGuiBackendFlags_RendererHasTextures) |
                                  static_cast<unsigned>(ImGuiBackendFlags_RendererHasVtxOffset);
    auto& flags = ImGui::GetIO().BackendFlags;
    const auto current = static_cast<unsigned>(flags);
    flags =
        static_cast<ImGuiBackendFlags>(active ? current | capabilities : current & ~capabilities);
  }

  void frame() {
    if (sdl_backend_) {
      ImGui_ImplSDL3_NewFrame();
    }
    ImGui::NewFrame();
    controls_.draw();
    ImGui::Render();
  }

  std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_{nullptr, SDL_DestroyWindow};
  wind::editor::Controls controls_;
  std::vector<std::uint32_t> pixels_;
  std::uint32_t rows_{};
  VkFormat format_{};
  bool sdl_initialized_{}, sdl_backend_{};
};
} // namespace

int main(int argc, char** argv) {
  Desktop editor;
  wind::capture::AllocationCounter counter = nullptr;
#ifdef WIND_EDITOR_HEAP_PROBE
  counter = []() noexcept { return calls.load(); };
#endif
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), &editor,
                            counter);
}
