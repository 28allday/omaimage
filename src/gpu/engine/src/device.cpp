#include <oma/gpu/device.h>
#if OMA_GPU_WITH_VULKAN
#include <libplacebo/vulkan.h>
#endif
#include <mutex>

namespace oma::gpu {
namespace {
std::mutex mutex;
bool attempted = false;
SharedDevice shared;
}
const SharedDevice &sharedDevice(const std::string &deviceName, const std::vector<std::string> &instanceExtensions) {
    std::lock_guard lock(mutex);
    if (attempted) return shared;
    attempted = true;
#if OMA_GPU_WITH_VULKAN
    pl_log_params lp{}; lp.log_level = PL_LOG_ERR;
    pl_log log = pl_log_create(PL_API_VER, &lp);
    std::vector<const char *> inst;
    for (const auto &e : instanceExtensions) inst.push_back(e.c_str());
    pl_vk_inst_params ip = pl_vk_inst_default_params;
    ip.opt_extensions = inst.data(); ip.num_opt_extensions = int(inst.size());
    pl_vk_inst instance = pl_vk_inst_create(log, &ip);
    if (!instance) { pl_log_destroy(&log); shared.reason = "Cannot create the shared Vulkan instance"; return shared; }
    static const char *const deviceExtensions[] = {"VK_KHR_swapchain"};
    pl_vulkan_params vp = pl_vulkan_default_params;
    vp.instance = instance->instance; vp.get_proc_addr = instance->get_proc_addr; vp.allow_software = false;
    vp.extensions = deviceExtensions; vp.num_extensions = 1;
    auto extraFeatures = pl_vulkan_recommended_features;
    extraFeatures.features.shaderFloat64 = VK_TRUE;
    vp.features = &extraFeatures;
    if (!deviceName.empty()) vp.device_name = deviceName.c_str();
    pl_vulkan vk = pl_vulkan_create(log, &vp);
    if (!vk) { pl_vk_inst_destroy(&instance); pl_log_destroy(&log); shared.reason = "No Vulkan device can present and compute"; return shared; }
    auto gipa = instance->get_proc_addr;
    auto props = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(instance->instance, "vkGetPhysicalDeviceProperties"));
    auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(gipa(instance->instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    VkPhysicalDeviceProperties pp; props(vk->phys_device, &pp);
    uint32_t n = 0; families(vk->phys_device, &n, nullptr);
    std::vector<VkQueueFamilyProperties> qf(n); families(vk->phys_device, &n, qf.data());
    const uint32_t family = vk->queue_graphics.index;
    shared.name = pp.deviceName;
    // libplacebo uses queue 0 (queue_count 1). One graphics queue would have
    // to be shared under libplacebo's lock for every interface frame; not
    // done yet, so such a device keeps separate devices.
    if (family >= n || qf[family].queueCount < 2) {
        pl_vulkan_destroy(&vk); pl_vk_inst_destroy(&instance); pl_log_destroy(&log);
        shared.reason = "The graphics queue family has one queue; the interface keeps its own device";
        return shared;
    }
    shared.instance = instance->instance; shared.physicalDevice = vk->phys_device; shared.device = vk->device;
    shared.getInstanceProcAddr = reinterpret_cast<void *>(instance->get_proc_addr);
    shared.vulkan = vk; shared.queueFamily = family; shared.queueIndex = 1;
#else
    (void) deviceName; (void) instanceExtensions;
    shared.reason = "Built without Vulkan";
#endif
    return shared;
}
const SharedDevice *currentSharedDevice() {
    std::lock_guard lock(mutex);
    return shared.valid() ? &shared : nullptr;
}
}
