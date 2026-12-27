#include "application.hpp"
#include "budget.hpp"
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

namespace {
using wind::capture::Action;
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
  [[nodiscard]] Status open() noexcept override {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
      return {5, "SDL_VIDEO", SDL_GetError(), {}, {}};
    }
    window_.reset(SDL_CreateWindow("Wind Engine | Kalibrierung", wind::render::width,
                                   wind::render::height, SDL_WINDOW_VULKAN));
    if (!window_) {
      return {5, "SDL_WINDOW", SDL_GetError(), {}, {}};
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags = ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowRounding = 10.0F;
    style.WindowPadding = {12, 9};
    style.FramePadding = {10, 5};
    style.FrameRounding = 5.0F;
    style.Colors[ImGuiCol_WindowBg] = {0.037F, 0.091F, 0.119F, 0.97F};
    style.Colors[ImGuiCol_Border] = {0.29F, 0.44F, 0.49F, 0.6F};
    style.Colors[ImGuiCol_Button] = {0.107F, 0.2F, 0.249F, 1};
    style.Colors[ImGuiCol_ButtonHovered] = {0.16F, 0.33F, 0.36F, 1};
    style.Colors[ImGuiCol_ButtonActive] = {0.19F, 0.43F, 0.42F, 1};
    sdl_backend_ = ImGui_ImplSDL3_InitForVulkan(window_.get());
    if (!sdl_backend_) {
      return {5, "SDL_BACKEND", SDL_GetError(), {}, {}};
    }
    return {};
  }

  [[nodiscard]] wind::render::WindowTarget& target() noexcept override {
    return *this;
  }

  [[nodiscard]] std::span<const char* const> extensions() const noexcept override {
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

  void set_state(const wind::capture::State& state) noexcept override {
    copy(revision_, state.revision);
    copy(error_, state.error);
    view_ = state.view;
    playing_ = state.playing;
    shadows_ = state.shadows;
    gtao_ = state.gtao;
  }

  [[nodiscard]] Action poll() noexcept override {
    SDL_Event event{};
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        return Action::close;
      }
      if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) {
        continue;
      }
      switch (event.key.key) {
      case SDLK_ESCAPE:
        return Action::close;
      case SDLK_SPACE:
        pending_ = Action::play_stop;
        break;
      case SDLK_G:
        pending_ = Action::toggle_gtao;
        break;
      case SDLK_C:
        pending_ = Action::next_view;
        break;
      case SDLK_Z:
        if ((event.key.mod & SDL_KMOD_CTRL) != 0) {
          pending_ = (event.key.mod & SDL_KMOD_SHIFT) != 0 ? Action::redo : Action::undo;
        }
        break;
      default:
        break;
      }
    }
    return std::exchange(pending_, Action::none);
  }

  [[nodiscard]] Status overlay(VkCommandBuffer cmd) noexcept override {
    try {
      ImGui_ImplVulkan_NewFrame();
      ImGui_ImplSDL3_NewFrame();
      ImGui::NewFrame();
      controls();
      ImGui::Render();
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
    if (sdl_backend_) {
      ImGui_ImplSDL3_Shutdown();
      sdl_backend_ = false;
    }
    if (ImGui::GetCurrentContext()) {
      ImGui::DestroyContext();
    }
    window_.reset();
    SDL_Quit();
  }

private:
  template <std::size_t N> static void copy(std::array<char, N>& field, std::string_view value) {
    const auto n = std::min(value.size(), N - 1);
    std::copy_n(value.begin(), n, field.begin());
    field[n] = '\0';
  }

  void controls() {
    constexpr auto flags =
        static_cast<ImGuiWindowFlags>(static_cast<unsigned>(ImGuiWindowFlags_NoDecoration) |
                                      static_cast<unsigned>(ImGuiWindowFlags_NoMove) |
                                      static_cast<unsigned>(ImGuiWindowFlags_NoSavedSettings));
    // Measure this frame's labels. Auto-fit initially hides new windows and uses
    // the previous height for one frame when the error message is dismissed.
    const auto& style = ImGui::GetStyle();
    const auto measure = [](const char* text) { return ImGui::CalcTextSize(text).x; };
    const auto* transport = playing_ ? "Stopp" : "Start";
    const float line = ImGui::GetFrameHeight();
    const auto width = measure("WIND") + measure(transport) + measure("Zurück") +
                       measure("Wiederholen") + measure("Kamera") + measure("1 / 3") +
                       measure("Schatten") + measure("GTAO") +
                       2 * (line + style.ItemInnerSpacing.x) + style.ItemSpacing.x +
                       8 * style.FramePadding.x + 4 * style.ItemSpacing.x + 36;
    ImGui::SetNextWindowPos({14, 14});
    ImGui::SetNextWindowSize({width + 2 * style.WindowPadding.x, line + 2 * style.WindowPadding.y});
    ImGui::Begin("Werkzeuge", nullptr, flags);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored({0.52F, 0.96F, 0.87F, 1}, "WIND");
    ImGui::SameLine(0, 18);
    if (ImGui::Button(transport)) {
      pending_ = Action::play_stop;
    }
    ImGui::SameLine();
    if (ImGui::Button("Zurück")) {
      pending_ = Action::undo;
    }
    ImGui::SameLine();
    if (ImGui::Button("Wiederholen")) {
      pending_ = Action::redo;
    }
    ImGui::SameLine();
    if (ImGui::Button("Kamera")) {
      pending_ = Action::next_view;
    }
    ImGui::SameLine();
    ImGui::Text("%zu / 3", view_ + 1);
    ImGui::SameLine(0, 18);
    if (ImGui::Checkbox("Schatten", &shadows_)) {
      pending_ = Action::toggle_shadows;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("GTAO", &gtao_)) {
      pending_ = Action::toggle_gtao;
    }
    ImGui::End();
    float status_width = measure("Szene  ") + measure(revision_.data());
    float status_height = ImGui::GetTextLineHeight();
    if (error_.front()) {
      status_width = std::max(status_width, measure("Abgelehnt  ") + measure(error_.data()));
      status_height += ImGui::GetTextLineHeightWithSpacing();
    }
    ImGui::SetNextWindowPos({14, ImGui::GetIO().DisplaySize.y - 14}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize(
        {status_width + 2 * style.WindowPadding.x, status_height + 2 * style.WindowPadding.y});
    ImGui::Begin("Revision", nullptr, flags);
    ImGui::Text("Szene  %s", revision_.data());
    if (error_.front()) {
      ImGui::TextColored({1, 0.58F, 0.24F, 1}, "Abgelehnt  %s", error_.data());
    }
    ImGui::End();
  }

  std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_{nullptr, SDL_DestroyWindow};
  std::array<char, 48> revision_{}, error_{};
  Action pending_{};
  std::size_t view_{};
  VkFormat format_{};
  bool sdl_backend_{}, playing_{}, shadows_{}, gtao_{};
};
} // namespace

int main(int argc, char** argv) {
  Desktop editor;
  return wind::capture::run(std::span(argv, static_cast<std::size_t>(argc)).subspan(1), &editor);
}
