#include "budget.hpp"

#include "error.hpp"

#include <algorithm>
#include <cstdint>

namespace wind::render::detail {
namespace {
thread_local Budget* dispatch{};
}

Budget::Scope::Scope(Budget& budget) noexcept : previous_(dispatch) {
  dispatch = &budget;
}

Budget::Scope::~Scope() {
  dispatch = previous_;
}

void Budget::init(VkPhysicalDevice physical, VkDevice device, Metrics& metrics, std::uint64_t cap) {
  physical_ = physical;
  device_ = device;
  metrics_ = &metrics;
  cap_ = std::min(cap, max_local_bytes);
  vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);
  std::uint64_t largest = 0;
  for (std::uint32_t i = 0; i < memory_.memoryHeapCount; ++i) {
    const auto& heap = memory_.memoryHeaps[i];
    if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 && heap.size > largest) {
      largest = heap.size;
      primary_ = i;
    }
  }
  if (largest == 0) {
    fail(5, "NO_LOCAL_HEAP", "Device has no local heap");
  }
  blocks_.reserve(64);
  guard();
}

bool Budget::fits(std::uint64_t size, std::uint32_t heap) noexcept {
  if (failed()) {
    return false;
  }
  ++metrics_->budget_checks;
  auto budget = info<VkPhysicalDeviceMemoryBudgetPropertiesEXT>(
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT);
  if (metrics_->memory_budget_ext) {
    auto properties = info<VkPhysicalDeviceMemoryProperties2>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2);
    properties.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(physical_, &properties);
  }
  std::uint64_t usage = 0;
  std::uint64_t capacity = 0;
  std::uint64_t tracked = 0;
  bool exceeds_heap = false;
  for (std::uint32_t i = 0; i < memory_.memoryHeapCount; ++i) {
    const auto& props = memory_.memoryHeaps[i];
    if ((props.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) {
      continue;
    }
    const auto owned = allocated_[i] + (i == primary_ ? swapchain_ : 0);
    const auto used = std::max<std::uint64_t>(owned, budget.heapUsage[i]);
    // Without EXT there is no measurement of contention. Hold back an extra quarter.
    const auto available = metrics_->memory_budget_ext ? budget.heapBudget[i] : props.size / 4 * 3;
    // A second local heap cannot supply missing headroom on the primary heap.
    const auto reserve = i == primary_ ? reserve_bytes : 0;
    const auto requested = i == heap ? size : 0;
    if (available < reserve || used > available - reserve ||
        requested > available - reserve - used) {
      exceeds_heap = true;
    }
    tracked += owned;
    usage += used;
    capacity += available;
  }
  metrics_->vram_used_bytes = usage;
  metrics_->vram_budget_bytes = capacity;
  metrics_->allocation_bytes = tracked;
  metrics_->peak_bytes = std::max(metrics_->peak_bytes, usage);
  if (exceeds_heap || usage > cap_ || size > cap_ - usage) {
    metrics_->rejected_bytes = size;
    failure_ = Failure::cap;
    return false;
  }
  return true;
}

void Budget::guard(std::uint64_t extra_swapchain) {
  if (!fits(extra_swapchain, primary_)) {
    check_result(VK_ERROR_OUT_OF_DEVICE_MEMORY, "Local GPU memory budget");
  }
}

void Budget::set_swapchain(std::uint64_t bytes) {
  swapchain_ = bytes;
  guard();
}

void Budget::check_result(VkResult result, const char* operation) const {
  if (failure_ == Failure::cap) {
    fail(4, "VRAM_CAP", "Local memory cap or 1 GiB headroom would be violated");
  }
  if (failure_ == Failure::oom) {
    fail(4, "OUT_OF_MEMORY", operation);
  }
  check(result, operation);
}

VKAPI_ATTR VkResult VKAPI_CALL Budget::allocate(VkDevice device,
                                                const VkMemoryAllocateInfo* request,
                                                const VkAllocationCallbacks* callbacks,
                                                VkDeviceMemory* memory) noexcept {
  auto* budget = dispatch;
  if (!budget || budget->device_ != device || budget->failed()) {
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  }
  if (!request || request->memoryTypeIndex >= budget->memory_.memoryTypeCount) {
    return VK_ERROR_UNKNOWN;
  }
  const auto heap = budget->memory_.memoryTypes[request->memoryTypeIndex].heapIndex;
  const auto bytes = request->allocationSize;
  const bool local =
      (budget->memory_.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
  if (local && !budget->fits(bytes, heap)) {
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  }
  const auto result = vkAllocateMemory(device, request, callbacks, memory);
  if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) {
    budget->failure_ = Failure::oom;
  }
  if (result == VK_SUCCESS && local) {
    try {
      budget->blocks_.push_back({*memory, bytes, heap});
      budget->allocated_[heap] += bytes;
    } catch (...) {
      vkFreeMemory(device, *memory, callbacks);
      *memory = VK_NULL_HANDLE;
      budget->failure_ = Failure::oom;
      return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL Budget::release(VkDevice device, VkDeviceMemory memory,
                                           const VkAllocationCallbacks* callbacks) noexcept {
  if (dispatch && dispatch->device_ == device) {
    auto& blocks = dispatch->blocks_;
    const auto it = std::find_if(blocks.begin(), blocks.end(),
                                 [memory](const Block& block) { return block.handle == memory; });
    if (it != blocks.end()) {
      dispatch->allocated_[it->heap] -= it->bytes;
      blocks.erase(it);
    }
  }
  vkFreeMemory(device, memory, callbacks);
}

} // namespace wind::render::detail
