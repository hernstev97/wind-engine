#include "device.hpp"

#include "error.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <string_view>
#include <vector>

namespace wind::render::detail {
namespace {
constexpr const char* layer = "VK_LAYER_KHRONOS_validation";

VKAPI_ATTR VkBool32 VKAPI_CALL on_diagnostic(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void* user) noexcept {
  auto& gpu = *static_cast<Device*>(user);
  const std::scoped_lock lock(gpu.diagnostic_mutex);
  const std::string_view id = data->pMessageIdName ? data->pMessageIdName : "unclassified";
  const bool error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
  const bool hazard = error && id.starts_with("SYNC-HAZARD");
  if (error) {
    ++gpu.metrics.validation_errors;
  } else {
    ++gpu.metrics.validation_warnings;
  }
  if (hazard) {
    ++gpu.metrics.sync_errors;
  }
  if (hazard || gpu.metrics.validation_message.empty()) {
    // The string is reserved before layer creation. Do not retain private driver logs.
    gpu.metrics.validation_message.assign(id.substr(0, 192));
  }
  std::fprintf(stderr, "%s\n", data->pMessage ? data->pMessage : "Validation diagnostic");
  return VK_FALSE;
}

bool has_extension(const std::vector<VkExtensionProperties>& list, std::string_view name) {
  return std::any_of(list.begin(), list.end(),
                     [name](const auto& entry) { return name == entry.extensionName; });
}
} // namespace

Device::~Device() {
  const Budget::Scope scope(budget);
  if (handle) {
    for (const auto& flight : flights) {
      if (flight.available) {
        vkDestroySemaphore(handle, flight.available, nullptr);
      }
      if (flight.times) {
        vkDestroyQueryPool(handle, flight.times, nullptr);
      }
      if (flight.fence) {
        vkDestroyFence(handle, flight.fence, nullptr);
      }
      if (flight.pool) {
        vkDestroyCommandPool(handle, flight.pool, nullptr);
      }
    }
    if (allocator) {
      vmaDestroyAllocator(allocator);
    }
    vkDestroyDevice(handle, nullptr);
  }
  if (surface) {
    vkDestroySurfaceKHR(instance, surface, nullptr);
  }
  if (messenger) {
    vkDestroyDebugUtilsMessengerEXT(instance, messenger, nullptr);
  }
  if (instance) {
    vkDestroyInstance(instance, nullptr);
  }
  if (loader_ready) {
    volkFinalize();
  }
}

void Device::create_instance(bool validation, WindowTarget* window) {
  check(volkInitialize(), "Vulkan loader");
  loader_ready = true;
  if (volkGetInstanceVersion() < VK_API_VERSION_1_3) {
    fail(5, "VULKAN_1_3_REQUIRED", "Loader must support Vulkan 1.3");
  }
  std::vector<const char*> extensions;
  if (window) {
    const auto surface_extensions = window->extensions();
    if (surface_extensions.empty()) {
      fail(5, "NO_SURFACE", "Missing window system extensions");
    }
    extensions.assign(surface_extensions.begin(), surface_extensions.end());
  }
  auto app = info<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
  app.pApplicationName = "Wind Engine";
  app.apiVersion = VK_API_VERSION_1_3;
  auto create = info<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
  create.pApplicationInfo = &app;

  auto debug = info<VkDebugUtilsMessengerCreateInfoEXT>(
      VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT);
  debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
  debug.messageType = VkDebugUtilsMessageTypeFlagsEXT{VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT} |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  debug.pfnUserCallback = on_diagnostic;
  debug.pUserData = this;
  const VkBool32 enabled = VK_TRUE;
  const VkLayerSettingEXT sync{layer, "validate_sync", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1,
                               &enabled};
  auto settings =
      info<VkLayerSettingsCreateInfoEXT>(VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT);
  if (validation) {
    metrics.validation_message.reserve(192);
    std::uint32_t count = 0;
    check(vkEnumerateInstanceLayerProperties(&count, nullptr), "Enumerate instance layers");
    std::vector<VkLayerProperties> layers(count);
    check(vkEnumerateInstanceLayerProperties(&count, layers.data()), "Read instance layers");
    if (std::none_of(layers.begin(), layers.end(), [](const auto& props) {
          return std::string_view(props.layerName) == layer;
        })) {
      fail(5, "VALIDATION_MISSING", "Set VK_LAYER_PATH to the pinned explicit_layer.d directory");
    }
    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    extensions.push_back(VK_EXT_LAYER_SETTINGS_EXTENSION_NAME);
    settings.settingCount = 1;
    settings.pSettings = &sync;
    settings.pNext = &debug;
    create.pNext = &settings;
    create.enabledLayerCount = 1;
    create.ppEnabledLayerNames = &layer;
  }
  create.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
  create.ppEnabledExtensionNames = extensions.data();
  check(vkCreateInstance(&create, nullptr, &instance), "Create Vulkan 1.3 instance");
  volkLoadInstance(instance);
  if (validation) {
    check(vkCreateDebugUtilsMessengerEXT(instance, &debug, nullptr, &messenger), "Debug messenger");
    metrics.validate_sync = true;
  }
  if (window && window->offscreen_pixels().empty()) {
    surface = window->surface(instance);
    if (!surface) {
      fail(5, "NO_SURFACE", "SDL Vulkan presentation surface unavailable");
    }
  }
}

void Device::pick_device() {
  std::uint32_t count = 0;
  check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "Enumerate physical devices");
  std::vector<VkPhysicalDevice> devices(count);
  check(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "Read physical devices");
  for (const auto candidate : devices) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(candidate, &props);
    auto vk13 = info<VkPhysicalDeviceVulkan13Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    auto features = info<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    auto vk12 = info<VkPhysicalDeviceVulkan12Features>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    vk13.pNext = &vk12;
    features.pNext = &vk13;
    vkGetPhysicalDeviceFeatures2(candidate, &features);
    if (props.apiVersion < VK_API_VERSION_1_3 || !vk13.dynamicRendering || !vk13.synchronization2 ||
        !vk13.maintenance4 || !vk13.shaderDemoteToHelperInvocation ||
        !features.features.multiDrawIndirect || !features.features.drawIndirectFirstInstance ||
        !vk12.drawIndirectCount || !vk12.descriptorIndexing ||
        !vk12.shaderSampledImageArrayNonUniformIndexing ||
        props.limits.maxPerStageDescriptorSampledImages < 80 ||
        props.limits.maxColorAttachments < 6 || props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
      continue;
    }
    std::uint32_t size = 0;
    check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &size, nullptr),
          "Device extensions");
    std::vector<VkExtensionProperties> extensions(size);
    check(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &size, extensions.data()),
          "Read device extensions");
    if (surface && !has_extension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
      continue;
    }
    vkGetPhysicalDeviceQueueFamilyProperties(candidate, &size, nullptr);
    std::vector<VkQueueFamilyProperties> families(size);
    vkGetPhysicalDeviceQueueFamilyProperties(candidate, &size, families.data());
    for (std::uint32_t i = 0; i < size; ++i) {
      constexpr VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
      VkBool32 present = VK_TRUE;
      if (surface) {
        check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present),
              "Check queue presentation support");
      }
      if (!present || (families[i].queueFlags & required) != required ||
          families[i].timestampValidBits == 0) {
        continue;
      }
      independent_blend = features.features.independentBlend == VK_TRUE;
      extended_storage = features.features.shaderStorageImageExtendedFormats == VK_TRUE;
      anisotropy = features.features.samplerAnisotropy == VK_TRUE;
      physical = candidate;
      properties = props;
      family = i;
      timestamp_bits = families[i].timestampValidBits;
      metrics.memory_budget_ext = has_extension(extensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
      metrics.device = props.deviceName;
      if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        return;
      }
      break;
    }
  }
  if (!physical) {
    fail(
        5, "NO_VULKAN_GPU",
        "Need Vulkan 1.3, dynamic rendering, sync2, indirect counts and nonuniform sampled images");
  }
}

void Device::create_device() {
  auto queue_info = info<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
  constexpr float priority = 1.0F;
  queue_info.queueFamilyIndex = family;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;
  auto vk13 =
      info<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
  vk13.synchronization2 = VK_TRUE;
  vk13.dynamicRendering = VK_TRUE;
  vk13.maintenance4 = VK_TRUE;
  vk13.shaderDemoteToHelperInvocation = VK_TRUE;
  VkPhysicalDeviceFeatures features{};
  auto vk12 =
      info<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
  vk13.pNext = &vk12;
  vk12.drawIndirectCount = VK_TRUE;
  vk12.descriptorIndexing = VK_TRUE;
  vk12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
  features.drawIndirectFirstInstance = VK_TRUE;
  features.multiDrawIndirect = VK_TRUE;
  features.independentBlend = independent_blend ? VK_TRUE : VK_FALSE;
  features.shaderStorageImageExtendedFormats = extended_storage ? VK_TRUE : VK_FALSE;
  features.samplerAnisotropy = anisotropy ? VK_TRUE : VK_FALSE;
  std::vector<const char*> extensions;
  if (surface) {
    extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  }
  if (metrics.memory_budget_ext) {
    extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
  }
  auto create = info<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
  create.pNext = &vk13;
  create.pEnabledFeatures = &features;
  create.queueCreateInfoCount = 1;
  create.pQueueCreateInfos = &queue_info;
  create.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
  create.ppEnabledExtensionNames = extensions.data();
  check(vkCreateDevice(physical, &create, nullptr, &handle), "Create logical device");
  volkLoadDevice(handle);
  vkGetDeviceQueue(handle, family, 0, &queue);
}

void Device::init(const Options& options, WindowTarget* window) {
  create_instance(options.validation || options.test_sync_hazard, window);
  pick_device();
  create_device();
  budget.init(physical, handle, metrics, options.cap_bytes);
  VmaVulkanFunctions functions{};
  functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
  functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
  functions.vkAllocateMemory = Budget::allocate;
  functions.vkFreeMemory = Budget::release;
  VmaAllocatorCreateInfo config{};
  config.preferredLargeHeapBlockSize = 16 * mib;
  config.device = handle;
  config.instance = instance;
  config.physicalDevice = physical;
  config.vulkanApiVersion = VK_API_VERSION_1_3;
  config.pVulkanFunctions = &functions;
  if (metrics.memory_budget_ext) {
    config.flags = VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
  }
  budget.check_result(vmaCreateAllocator(&config, &allocator), "Initialize VMA");
  for (auto& flight : flights) {
    if (surface) {
      const auto spec = info<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
      check(vkCreateSemaphore(handle, &spec, nullptr, &flight.available), "Acquire semaphore");
    }
    auto commands = info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    commands.queueFamilyIndex = family;
    check(vkCreateCommandPool(handle, &commands, nullptr, &flight.pool), "Create command pool");
    auto buffers =
        info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    buffers.commandPool = flight.pool;
    buffers.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    buffers.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(handle, &buffers, &flight.cmd), "Allocate command buffer");
    const auto fence_info = info<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    check(vkCreateFence(handle, &fence_info, nullptr, &flight.fence), "Create fence");
    auto queries = info<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
    queries.queryCount = query_count;
    queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
    check(vkCreateQueryPool(handle, &queries, nullptr, &flight.times), "Create timestamp queries");
  }
  validate();
  if (options.test_sync_hazard) {
    sync_probe();
  }
}

void Device::validate() const {
  const std::scoped_lock lock(diagnostic_mutex);
  if (metrics.validation_errors || metrics.validation_warnings) {
    fail(3, "VALIDATION_FAILED", metrics.validation_message);
  }
}

void Device::sync_probe() {
  Buffer target(*this);
  target.create(4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::local);
  begin();
  vkCmdFillBuffer(current().cmd, target.handle, 0, 4096, 0);
  // Deliberately omit the transfer-write -> transfer-write dependency on these overlapping bytes.
  vkCmdFillBuffer(current().cmd, target.handle, 0, 4096, 1);
  check(vkEndCommandBuffer(current().cmd), "End negative probe");
  // Recording is sufficient to trigger synchronization validation. Never submit the bad workload.
  check(vkResetCommandPool(handle, current().pool, 0), "Reset negative probe");
  const std::scoped_lock lock(diagnostic_mutex);
  if (metrics.sync_errors != 0 &&
      metrics.validation_message.find("WRITE-AFTER-WRITE") != std::string::npos) {
    fail(3, "SYNC_HAZARD", metrics.validation_message);
  }
  fail(3, "SYNC_TEST_MISSED", "Expected an overlapping transfer-write hazard");
}

void Device::begin() const {
  check(vkResetCommandPool(handle, current().pool, 0), "Reset commands");
  auto begin_info = info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  check(vkBeginCommandBuffer(current().cmd, &begin_info), "Begin frame");
}

void Device::submit(VkSemaphore acquired, VkSemaphore finished) const {
  check(vkEndCommandBuffer(current().cmd), "End frame");
  auto commands = info<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
  commands.commandBuffer = current().cmd;
  auto submission = info<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
  submission.commandBufferInfoCount = 1;
  submission.pCommandBufferInfos = &commands;
  auto acquire = info<VkSemaphoreSubmitInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO);
  auto signal = acquire;
  if (acquired) {
    acquire.semaphore = acquired;
    acquire.stageMask = VK_PIPELINE_STAGE_2_BLIT_BIT;
    signal.semaphore = finished;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    submission.waitSemaphoreInfoCount = 1;
    submission.pWaitSemaphoreInfos = &acquire;
    submission.signalSemaphoreInfoCount = 1;
    submission.pSignalSemaphoreInfos = &signal;
  }
  check(vkResetFences(handle, 1, &current().fence), "Reset frame fence");
  check(vkQueueSubmit2(queue, 1, &submission, current().fence), "Submit frame");
}

void Device::retire() const {
  const auto status = vkGetFenceStatus(handle, current().fence);
  if (status == VK_NOT_READY) {
    check(vkWaitForFences(handle, 1, &current().fence, VK_TRUE,
                          std::numeric_limits<std::uint64_t>::max()),
          "Wait for frame");
  } else {
    check(status, "Poll frame fence");
  }
  if (!current().profile) {
    metrics.gpu_ms = metrics.field_upload_ms = metrics.snapshot_ms = metrics.surface_ms = 0;
    metrics.opaque_ms = metrics.resolve_ms = metrics.resolve_display_ms = metrics.gi_ms =
        metrics.contact_ms = metrics.fog_ms = 0;
    metrics.sph_ms = {};
    metrics.pass_ms = {};
    return;
  }
  std::array<std::uint64_t, query_count> stamps{};
  const auto queries = current().time_grass ? 14U : Metrics::pass_count + 4;
  check(vkGetQueryPoolResults(handle, current().times, 0, queries, sizeof(stamps), stamps.data(),
                              sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT),
        "Read timestamps");
  const auto mask = std::numeric_limits<std::uint64_t>::max() >> (64U - timestamp_bits);
  const double period_ms = static_cast<double>(properties.limits.timestampPeriod) * 1.0e-6;
  const auto ms = [&](std::size_t begin, std::size_t end) {
    return static_cast<double>((stamps[end] - stamps[begin]) & mask) * period_ms;
  };
  metrics.gpu_ms = ms(0, 7);
  metrics.field_upload_ms = 0;
  if (current().time_field) {
    check(vkGetQueryPoolResults(handle, current().times, 14, 1, sizeof(stamps[14]), &stamps[14],
                                sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT),
          "Read field timestamp");
    metrics.field_upload_ms = ms(0, 14);
  }
  metrics.sph_ms = {};
  if (current().sph_queries) {
    check(vkGetQueryPoolResults(handle, current().times, 15, current().sph_queries,
                                sizeof(stamps) - 15 * sizeof(stamps[0]), &stamps[15],
                                sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT),
          "Read particle timestamps");
    for (std::uint32_t i = 0; i < current().sph_queries; ++i) {
      metrics.sph_ms[current().sph_stages[i]] += ms(i ? 14 + i : 0, 15 + i);
    }
    metrics.sph_ms.back() += ms(14 + current().sph_queries, 14);
  }
  constexpr auto count = query_count - gi_end;
  check(vkGetQueryPoolResults(handle, current().times, gi_end, count,
                              count * sizeof(stamps[gi_end]), &stamps[gi_end],
                              sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT),
        "Read GI, contact and fog timestamps");
  // Back-to-back timestamps can still differ by one clock tick. Start the
  // next active interval at the last active boundary when a pass is off.
  const auto after_gi = current().time_gi ? gi_end : 6U;
  const auto after_contacts = current().time_contacts ? contact_end : after_gi;
  const auto after_fog = current().time_fog ? fog_end : after_contacts;
  metrics.fog_ms = current().time_fog ? ms(after_contacts, fog_end) : 0;
  metrics.contact_ms = current().time_contacts ? ms(after_gi, contact_end) : 0;
  metrics.gi_ms = current().time_gi ? ms(6, gi_end) : 0;
  metrics.resolve_display_ms = ms(10, 7);
  for (std::size_t i = 0; i < metrics.pass_ms.size(); ++i) {
    metrics.pass_ms[i] = ms(i, i + 1);
  }
  metrics.grass_cull_ms = metrics.grass_draw_ms = 0;
  // Keep the baseline charge for the full-frame resolve in scene, including
  // on dry frames. The lake pays for its extra MIN/color resolve and draw.
  metrics.snapshot_ms = ms(4, 8);
  metrics.surface_ms = ms(8, 9);
  metrics.resolve_ms = ms(9, 5);
  metrics.pass_ms[6] = ms(after_fog, 7);
  metrics.pass_ms[3] = ms(4, 9);
  metrics.opaque_ms = ms(3, 4);
  if (current().time_grass) {
    metrics.grass_cull_ms = ms(1, 11);
    metrics.grass_draw_ms = ms(12, 13);
    metrics.pass_ms[1] = ms(11, 2);
    metrics.opaque_ms = ms(3, 12) + ms(13, 4);
  }
  metrics.pass_ms[4] = metrics.opaque_ms + metrics.resolve_ms;
}
} // namespace wind::render::detail
