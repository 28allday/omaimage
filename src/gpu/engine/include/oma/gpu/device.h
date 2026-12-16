#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace oma::gpu {
// One Vulkan device for the whole process: the compositor, the colour
// pipeline and the interface all work on it, so a composite can reach the
// screen without leaving the card. libplacebo creates the instance and the
// device (with every queue of the graphics family); it submits on queue 0
// and the interface gets a queue of its own, so neither locks the other.
struct SharedDevice {
    void *instance = nullptr;              // VkInstance
    void *physicalDevice = nullptr;        // VkPhysicalDevice
    void *device = nullptr;                // VkDevice
    void *getInstanceProcAddr = nullptr;   // PFN_vkGetInstanceProcAddr
    const void *vulkan = nullptr;          // pl_vulkan, for Options::vulkan
    uint32_t queueFamily = 0, queueIndex = 0;   // the interface's queue
    std::string name, reason;
    bool valid() const { return device != nullptr; }
};
// Creates the device on the first call (instanceExtensions: what the
// interface needs to present, e.g. the surface extensions; each is optional)
// and returns the same one afterwards. Never destroyed: the interface's
// windows may outlive every other owner. A failure is kept too; `reason` says
// why and callers fall back to their own devices.
const SharedDevice &sharedDevice(const std::string &deviceName, const std::vector<std::string> &instanceExtensions);
// The device if one was created, else nullptr.
const SharedDevice *currentSharedDevice();
}
