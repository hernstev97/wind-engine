#include <cstdio>
#include <vulkan/vulkan.h>

int main() {
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pApplicationInfo = &app;
  VkInstance instance{};
  if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS) {
    return 5;
  }
  uint32_t count{};
  VkResult result = vkEnumeratePhysicalDevices(instance, &count, nullptr);
#ifdef PROBE_DEVICE
  VkPhysicalDevice gpu[16]{};
  if (!count || count > 16 || vkEnumeratePhysicalDevices(instance, &count, gpu) != VK_SUCCESS) {
    return 5;
  }
  float priority = 1.0F;
  VkDeviceQueueCreateInfo q{};
  q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  q.queueCount = 1;
  q.pQueuePriorities = &priority;
  VkDeviceCreateInfo dev{};
  dev.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dev.queueCreateInfoCount = 1;
  dev.pQueueCreateInfos = &q;
  VkDevice handle{};
  std::fputs("vkCreateDevice\n", stderr);
  if (vkCreateDevice(gpu[0], &dev, nullptr, &handle) != VK_SUCCESS) {
    return 5;
  }
  vkDeviceWaitIdle(handle);
  vkDestroyDevice(handle, nullptr);
#endif
  std::fputs("vkDestroyInstance\n", stderr);
  vkDestroyInstance(instance, nullptr);
  return count && result == VK_SUCCESS ? 0 : 5;
}
