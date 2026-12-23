#include "graphics.h"

#include <vulkan/vulkan_core.h>

#include <dlfcn.h>

#include <algorithm>

namespace pogue::graphics {

static std::vector<Card> Cards()
{
  std::vector<Card> cards;
  // Never closed: drivers don't like to be loaded twice
  void* library = dlopen("libvulkan.so.1", RTLD_NOW);
  if (!library) return cards;
  const auto find = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
  const auto create = find ? reinterpret_cast<PFN_vkCreateInstance>(find(nullptr, "vkCreateInstance")) : nullptr;
  VkApplicationInfo program{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  program.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &program;
  VkInstance instance;
  if (!create || create(&info, nullptr, &instance) != VK_SUCCESS) return cards;
  const auto list = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(find(instance, "vkEnumeratePhysicalDevices"));
  const auto describe = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(find(instance, "vkGetPhysicalDeviceProperties"));
  const auto destroy = reinterpret_cast<PFN_vkDestroyInstance>(find(instance, "vkDestroyInstance"));
  uint32_t count = 0;
  list(instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  if (count && list(instance, &count, devices.data()) < 0) count = 0;
  for (uint32_t i = 0; i < count; ++i)
  {
    VkPhysicalDeviceProperties properties;
    describe(devices[i], &properties);
    if (properties.apiVersion < VK_API_VERSION_1_1) continue;
    cards.push_back({properties.deviceName, properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU});
  }
  destroy(instance, nullptr);
  return cards;
}

Card Choose(bool saving)
{
  std::vector<Card> cards = Cards();
  for (const Card& card : cards) Log("graphics: %s%s", card.name.c_str(), card.strong ? ", a card of its own" : card.pretended ? ", the processor" : "");
  std::stable_sort(cards.begin(), cards.end(), [&](const Card& a, const Card& b) {
    if (a.pretended != b.pretended) return b.pretended;
    return a.strong != b.strong && a.strong != saving;
  });
  return cards.empty() ? Card{} : cards[0];
}

} // namespace pogue::graphics
