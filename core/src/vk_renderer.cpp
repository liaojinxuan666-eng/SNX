#include "switch_nce/vk_renderer.hpp"
#include "switch_nce/vk/maxwell_to_vk.hpp"

#include <algorithm>
#include <cstring>
#include <sstream>

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
#define VK_USE_PLATFORM_METAL_EXT
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#endif

namespace switch_nce {

struct VulkanDeviceHandles {
#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    void* icd_lib = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;
    VkPhysicalDeviceMemoryProperties mem_props{};

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{1280, 720};
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    uint32_t image_count = 0;
    VkImage images[8]{};
    VkImageView views[8]{};
    VkRenderPass fallback_rp = VK_NULL_HANDLE;
    VkFramebuffer fallback_fbs[8]{};

    // Guest framebuffer staging upload + GPU image for vkCmdBlitImage presentation
    VkBuffer fb_staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory fb_staging_mem = VK_NULL_HANDLE;
    void* fb_staging_mapped = nullptr;
    VkImage fb_image = VK_NULL_HANDLE;
    VkDeviceMemory fb_image_mem = VK_NULL_HANDLE;
    uint32_t fb_width = 0;
    uint32_t fb_height = 0;

    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore img_avail = VK_NULL_HANDLE;
    VkSemaphore render_done = VK_NULL_HANDLE;
    VkFence in_flight = VK_NULL_HANDLE;

    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr = nullptr;
    PFN_vkDestroyInstance vkDestroyInstance = nullptr;
    PFN_vkDestroySurfaceKHR vkDestroySurfaceKHR = nullptr;
    PFN_vkDestroyDevice vkDestroyDevice = nullptr;
    PFN_vkDeviceWaitIdle vkDeviceWaitIdle = nullptr;
    PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR = nullptr;
    PFN_vkQueueSubmit vkQueueSubmit = nullptr;
    PFN_vkQueuePresentKHR vkQueuePresentKHR = nullptr;
    PFN_vkWaitForFences vkWaitForFences = nullptr;
    PFN_vkResetFences vkResetFences = nullptr;
    PFN_vkResetCommandBuffer vkResetCommandBuffer = nullptr;
    PFN_vkBeginCommandBuffer vkBeginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer vkEndCommandBuffer = nullptr;
    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier = nullptr;
    PFN_vkCmdBeginRendering vkCmdBeginRendering = nullptr;
    PFN_vkCmdEndRendering vkCmdEndRendering = nullptr;
    PFN_vkCmdBeginRenderPass vkCmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass vkCmdEndRenderPass = nullptr;
    PFN_vkCmdClearColorImage vkCmdClearColorImage = nullptr;
    PFN_vkCmdCopyBufferToImage vkCmdCopyBufferToImage = nullptr;
    PFN_vkCmdBlitImage vkCmdBlitImage = nullptr;

    PFN_vkCreateBuffer vkCreateBuffer = nullptr;
    PFN_vkDestroyBuffer vkDestroyBuffer = nullptr;
    PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements = nullptr;
    PFN_vkCreateImage vkCreateImage = nullptr;
    PFN_vkDestroyImage vkDestroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements = nullptr;
    PFN_vkAllocateMemory vkAllocateMemory = nullptr;
    PFN_vkFreeMemory vkFreeMemory = nullptr;
    PFN_vkBindBufferMemory vkBindBufferMemory = nullptr;
    PFN_vkBindImageMemory vkBindImageMemory = nullptr;
    PFN_vkMapMemory vkMapMemory = nullptr;
    PFN_vkUnmapMemory vkUnmapMemory = nullptr;

    uint32_t FindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags required) const {
        for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
            if ((type_bits & (1u << i)) && ((mem_props.memoryTypes[i].propertyFlags & required) == required)) {
                return i;
            }
        }
        return UINT32_MAX;
    }

    void DestroyFramebufferResources() {
        if (device == VK_NULL_HANDLE) return;
        if (fb_staging_mapped && vkUnmapMemory && fb_staging_mem != VK_NULL_HANDLE) {
            vkUnmapMemory(device, fb_staging_mem);
            fb_staging_mapped = nullptr;
        }
        if (fb_staging_buf != VK_NULL_HANDLE && vkDestroyBuffer) {
            vkDestroyBuffer(device, fb_staging_buf, nullptr);
            fb_staging_buf = VK_NULL_HANDLE;
        }
        if (fb_staging_mem != VK_NULL_HANDLE && vkFreeMemory) {
            vkFreeMemory(device, fb_staging_mem, nullptr);
            fb_staging_mem = VK_NULL_HANDLE;
        }
        if (fb_image != VK_NULL_HANDLE && vkDestroyImage) {
            vkDestroyImage(device, fb_image, nullptr);
            fb_image = VK_NULL_HANDLE;
        }
        if (fb_image_mem != VK_NULL_HANDLE && vkFreeMemory) {
            vkFreeMemory(device, fb_image_mem, nullptr);
            fb_image_mem = VK_NULL_HANDLE;
        }
        fb_width = 0;
        fb_height = 0;
    }

    bool EnsureFramebufferResources(uint32_t w, uint32_t h) {
        if (fb_width == w && fb_height == h && fb_staging_mapped && fb_image != VK_NULL_HANDLE) {
            return true;
        }
        if (device == VK_NULL_HANDLE || !vkCreateBuffer || !vkCreateImage || !vkAllocateMemory) {
            return false;
        }
        if (vkDeviceWaitIdle) vkDeviceWaitIdle(device);
        DestroyFramebufferResources();

        const VkDeviceSize byte_size = static_cast<VkDeviceSize>(w) * static_cast<VkDeviceSize>(h) * 4ULL;

        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = byte_size;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &bci, nullptr, &fb_staging_buf) != VK_SUCCESS) {
            DestroyFramebufferResources();
            return false;
        }

        VkMemoryRequirements breq{};
        vkGetBufferMemoryRequirements(device, fb_staging_buf, &breq);
        uint32_t btype = FindMemoryType(breq.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (btype == UINT32_MAX) {
            btype = FindMemoryType(breq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        }
        if (btype == UINT32_MAX) {
            DestroyFramebufferResources();
            return false;
        }

        VkMemoryAllocateInfo bai{};
        bai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        bai.allocationSize = breq.size;
        bai.memoryTypeIndex = btype;
        if (vkAllocateMemory(device, &bai, nullptr, &fb_staging_mem) != VK_SUCCESS ||
            vkBindBufferMemory(device, fb_staging_buf, fb_staging_mem, 0) != VK_SUCCESS ||
            vkMapMemory(device, fb_staging_mem, 0, byte_size, 0, &fb_staging_mapped) != VK_SUCCESS) {
            DestroyFramebufferResources();
            return false;
        }

        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {w, h, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &ici, nullptr, &fb_image) != VK_SUCCESS) {
            DestroyFramebufferResources();
            return false;
        }

        VkMemoryRequirements ireq{};
        vkGetImageMemoryRequirements(device, fb_image, &ireq);
        uint32_t itype = FindMemoryType(ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (itype == UINT32_MAX) itype = FindMemoryType(ireq.memoryTypeBits, 0);
        if (itype == UINT32_MAX) {
            DestroyFramebufferResources();
            return false;
        }

        VkMemoryAllocateInfo iai{};
        iai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        iai.allocationSize = ireq.size;
        iai.memoryTypeIndex = itype;
        if (vkAllocateMemory(device, &iai, nullptr, &fb_image_mem) != VK_SUCCESS ||
            vkBindImageMemory(device, fb_image, fb_image_mem, 0) != VK_SUCCESS) {
            DestroyFramebufferResources();
            return false;
        }

        fb_width = w;
        fb_height = h;
        return true;
    }
#else
    int unused = 0;
#endif
};

namespace {

constexpr u32 kMethodClearColorR     = 0x0360;
constexpr u32 kMethodClearColorG     = 0x0361;
constexpr u32 kMethodClearColorB     = 0x0362;
constexpr u32 kMethodClearColorA     = 0x0363;
constexpr u32 kMethodClearBuffers    = 0x0674;
constexpr u32 kMethodDrawVertexFirst = 0x035D;
constexpr u32 kMethodDrawVertexCount = 0x035E;
constexpr u32 kMethodDepthTestEnable = 0x04B3;
constexpr u32 kMethodDepthFunc       = 0x04C3;
constexpr u32 kMethodCullEnable      = 0x0646;
constexpr u32 kMethodCullFace        = 0x0648;
constexpr u32 kMethodVertexEndGl     = 0x0585;
constexpr u32 kMethodVertexBeginGl   = 0x0586;
constexpr u32 kMethodShaderProgram0  = 0x0800;
constexpr u32 kMethodShaderProgram4  = 0x0840;

float BitsToFloat(u32 bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(float));
    return v;
}

} // namespace

VulkanRenderer::VulkanRenderer()
    : vk_(std::make_unique<VulkanDeviceHandles>()),
      scheduler_(semaphore_),
      staging_pool_(std::make_unique<vk::StagingBufferPool>(semaphore_, 16 * 1024 * 1024)) {}

VulkanRenderer::~VulkanRenderer() {
    Shutdown();
}

bool VulkanRenderer::Initialize(const VulkanRendererConfig& cfg, std::string* err) {
    Shutdown();
    config_ = cfg;

    std::string detected_gpu = "Apple GPU";
    u32 detected_api = (1u << 22) | (3u << 12);
    bool dyn_render_ok = cfg.prefer_dynamic_rendering;
    bool eds1_ok = cfg.prefer_extended_dynamic_state;
    bool robust2_ok = false;

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    vk_->icd_lib = dlopen(cfg.icd_dylib_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!vk_->icd_lib) {
        if (err) *err = std::string("dlopen Vulkan ICD failed: ") + dlerror();
        return false;
    }
    auto get_iproc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk_->icd_lib, "vk_icdGetInstanceProcAddr"));
    if (!get_iproc) get_iproc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk_->icd_lib, "vkGetInstanceProcAddr"));
    if (!get_iproc) {
        if (err) *err = "Vulkan ICD missing vk_icdGetInstanceProcAddr";
        Shutdown();
        return false;
    }

    auto vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(get_iproc(VK_NULL_HANDLE, "vkCreateInstance"));
    const char* inst_exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "SwitchNCE";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = inst_exts;
    if (!vkCreateInstance || vkCreateInstance(&ici, nullptr, &vk_->instance) != VK_SUCCESS) {
        if (err) *err = "vkCreateInstance(Vulkan 1.3) failed";
        Shutdown();
        return false;
    }

    vk_->vkDestroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(get_iproc(vk_->instance, "vkDestroyInstance"));
    vk_->vkDestroySurfaceKHR = reinterpret_cast<PFN_vkDestroySurfaceKHR>(get_iproc(vk_->instance, "vkDestroySurfaceKHR"));
    vk_->vkGetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(get_iproc(vk_->instance, "vkGetDeviceProcAddr"));

    auto vkEnumPhys = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get_iproc(vk_->instance, "vkEnumeratePhysicalDevices"));
    auto vkGetProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get_iproc(vk_->instance, "vkGetPhysicalDeviceProperties"));
    auto vkGetMemProps = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(get_iproc(vk_->instance, "vkGetPhysicalDeviceMemoryProperties"));
    auto vkGetFeat2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(get_iproc(vk_->instance, "vkGetPhysicalDeviceFeatures2"));
    auto vkGetQFam  = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(get_iproc(vk_->instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    auto vkCreateMetalSurf = reinterpret_cast<PFN_vkCreateMetalSurfaceEXT>(get_iproc(vk_->instance, "vkCreateMetalSurfaceEXT"));
    auto vkCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(get_iproc(vk_->instance, "vkCreateDevice"));

    uint32_t gpu_count = 1;
    if (!vkEnumPhys || vkEnumPhys(vk_->instance, &gpu_count, &vk_->phys) != VK_SUCCESS || vk_->phys == VK_NULL_HANDLE) {
        if (err) *err = "No Vulkan physical device found";
        Shutdown();
        return false;
    }
    if (vkGetProps) {
        VkPhysicalDeviceProperties props{};
        vkGetProps(vk_->phys, &props);
        detected_gpu = props.deviceName;
        detected_api = props.apiVersion;
    }
    if (vkGetMemProps) {
        vkGetMemProps(vk_->phys, &vk_->mem_props);
    }
    if (vkGetFeat2) {
        VkPhysicalDeviceVulkan13Features f13{};
        f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        VkPhysicalDeviceFeatures2 f2{};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &f13;
        vkGetFeat2(vk_->phys, &f2);
        dyn_render_ok = cfg.prefer_dynamic_rendering && (f13.dynamicRendering == VK_TRUE);
    }

    uint32_t qcount = 8;
    VkQueueFamilyProperties qprops[8]{};
    if (vkGetQFam) {
        vkGetQFam(vk_->phys, &qcount, qprops);
        for (uint32_t i = 0; i < qcount; ++i) {
            if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                vk_->queue_family = i;
                break;
            }
        }
    }

    if (cfg.native_metal_layer && vkCreateMetalSurf) {
        VkMetalSurfaceCreateInfoEXT mci{};
        mci.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
        mci.pLayer = cfg.native_metal_layer;
        if (vkCreateMetalSurf(vk_->instance, &mci, nullptr, &vk_->surface) != VK_SUCCESS) {
            if (err) *err = "vkCreateMetalSurfaceEXT failed";
            Shutdown();
            return false;
        }
    }

    float qprio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = vk_->queue_family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &qprio;

    VkPhysicalDeviceVulkan13Features enable13{};
    enable13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    enable13.dynamicRendering = dyn_render_ok ? VK_TRUE : VK_FALSE;
    enable13.synchronization2 = VK_TRUE;

    const char* dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = dyn_render_ok ? &enable13 : nullptr;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dev_exts;
    if (!vkCreateDevice || vkCreateDevice(vk_->phys, &dci, nullptr, &vk_->device) != VK_SUCCESS) {
        if (err) *err = "vkCreateDevice failed";
        Shutdown();
        return false;
    }

    auto load_dev = [&](const char* name) { return vk_->vkGetDeviceProcAddr(vk_->device, name); };
    vk_->vkDestroyDevice        = reinterpret_cast<PFN_vkDestroyDevice>(load_dev("vkDestroyDevice"));
    vk_->vkDeviceWaitIdle       = reinterpret_cast<PFN_vkDeviceWaitIdle>(load_dev("vkDeviceWaitIdle"));
    vk_->vkAcquireNextImageKHR  = reinterpret_cast<PFN_vkAcquireNextImageKHR>(load_dev("vkAcquireNextImageKHR"));
    vk_->vkQueueSubmit          = reinterpret_cast<PFN_vkQueueSubmit>(load_dev("vkQueueSubmit"));
    vk_->vkQueuePresentKHR      = reinterpret_cast<PFN_vkQueuePresentKHR>(load_dev("vkQueuePresentKHR"));
    vk_->vkWaitForFences        = reinterpret_cast<PFN_vkWaitForFences>(load_dev("vkWaitForFences"));
    vk_->vkResetFences          = reinterpret_cast<PFN_vkResetFences>(load_dev("vkResetFences"));
    vk_->vkResetCommandBuffer   = reinterpret_cast<PFN_vkResetCommandBuffer>(load_dev("vkResetCommandBuffer"));
    vk_->vkBeginCommandBuffer   = reinterpret_cast<PFN_vkBeginCommandBuffer>(load_dev("vkBeginCommandBuffer"));
    vk_->vkEndCommandBuffer     = reinterpret_cast<PFN_vkEndCommandBuffer>(load_dev("vkEndCommandBuffer"));
    vk_->vkCmdPipelineBarrier   = reinterpret_cast<PFN_vkCmdPipelineBarrier>(load_dev("vkCmdPipelineBarrier"));
    vk_->vkCmdBeginRendering    = reinterpret_cast<PFN_vkCmdBeginRendering>(load_dev("vkCmdBeginRendering"));
    vk_->vkCmdEndRendering      = reinterpret_cast<PFN_vkCmdEndRendering>(load_dev("vkCmdEndRendering"));
    vk_->vkCmdBeginRenderPass   = reinterpret_cast<PFN_vkCmdBeginRenderPass>(load_dev("vkCmdBeginRenderPass"));
    vk_->vkCmdEndRenderPass     = reinterpret_cast<PFN_vkCmdEndRenderPass>(load_dev("vkCmdEndRenderPass"));
    vk_->vkCmdClearColorImage   = reinterpret_cast<PFN_vkCmdClearColorImage>(load_dev("vkCmdClearColorImage"));
    vk_->vkCmdCopyBufferToImage = reinterpret_cast<PFN_vkCmdCopyBufferToImage>(load_dev("vkCmdCopyBufferToImage"));
    vk_->vkCmdBlitImage         = reinterpret_cast<PFN_vkCmdBlitImage>(load_dev("vkCmdBlitImage"));

    vk_->vkCreateBuffer         = reinterpret_cast<PFN_vkCreateBuffer>(load_dev("vkCreateBuffer"));
    vk_->vkDestroyBuffer        = reinterpret_cast<PFN_vkDestroyBuffer>(load_dev("vkDestroyBuffer"));
    vk_->vkGetBufferMemoryRequirements = reinterpret_cast<PFN_vkGetBufferMemoryRequirements>(load_dev("vkGetBufferMemoryRequirements"));
    vk_->vkCreateImage          = reinterpret_cast<PFN_vkCreateImage>(load_dev("vkCreateImage"));
    vk_->vkDestroyImage         = reinterpret_cast<PFN_vkDestroyImage>(load_dev("vkDestroyImage"));
    vk_->vkGetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(load_dev("vkGetImageMemoryRequirements"));
    vk_->vkAllocateMemory       = reinterpret_cast<PFN_vkAllocateMemory>(load_dev("vkAllocateMemory"));
    vk_->vkFreeMemory           = reinterpret_cast<PFN_vkFreeMemory>(load_dev("vkFreeMemory"));
    vk_->vkBindBufferMemory     = reinterpret_cast<PFN_vkBindBufferMemory>(load_dev("vkBindBufferMemory"));
    vk_->vkBindImageMemory      = reinterpret_cast<PFN_vkBindImageMemory>(load_dev("vkBindImageMemory"));
    vk_->vkMapMemory            = reinterpret_cast<PFN_vkMapMemory>(load_dev("vkMapMemory"));
    vk_->vkUnmapMemory          = reinterpret_cast<PFN_vkUnmapMemory>(load_dev("vkUnmapMemory"));

    auto vkGetDeviceQueue        = reinterpret_cast<PFN_vkGetDeviceQueue>(load_dev("vkGetDeviceQueue"));
    auto vkCreateSwapchainKHR    = reinterpret_cast<PFN_vkCreateSwapchainKHR>(load_dev("vkCreateSwapchainKHR"));
    auto vkGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(load_dev("vkGetSwapchainImagesKHR"));
    auto vkCreateImageView       = reinterpret_cast<PFN_vkCreateImageView>(load_dev("vkCreateImageView"));
    auto vkCreateCommandPool     = reinterpret_cast<PFN_vkCreateCommandPool>(load_dev("vkCreateCommandPool"));
    auto vkAllocateCommandBuffers= reinterpret_cast<PFN_vkAllocateCommandBuffers>(load_dev("vkAllocateCommandBuffers"));
    auto vkCreateSemaphore       = reinterpret_cast<PFN_vkCreateSemaphore>(load_dev("vkCreateSemaphore"));
    auto vkCreateFence           = reinterpret_cast<PFN_vkCreateFence>(load_dev("vkCreateFence"));
    auto vkCreateRenderPass      = reinterpret_cast<PFN_vkCreateRenderPass>(load_dev("vkCreateRenderPass"));
    auto vkCreateFramebuffer     = reinterpret_cast<PFN_vkCreateFramebuffer>(load_dev("vkCreateFramebuffer"));

    vkGetDeviceQueue(vk_->device, vk_->queue_family, 0, &vk_->queue);

    vk_->extent = {cfg.width, cfg.height};
    if (vk_->surface != VK_NULL_HANDLE && vkCreateSwapchainKHR) {
        VkSwapchainCreateInfoKHR sci{};
        sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sci.surface = vk_->surface;
        sci.minImageCount = 3;
        sci.imageFormat = vk_->format;
        sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        sci.imageExtent = vk_->extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        sci.clipped = VK_TRUE;
        if (vkCreateSwapchainKHR(vk_->device, &sci, nullptr, &vk_->swapchain) != VK_SUCCESS) {
            if (err) *err = "vkCreateSwapchainKHR failed";
            Shutdown();
            return false;
        }
        vk_->image_count = 8;
        vkGetSwapchainImagesKHR(vk_->device, vk_->swapchain, &vk_->image_count, vk_->images);
        for (uint32_t i = 0; i < vk_->image_count; ++i) {
            VkImageViewCreateInfo ivci{};
            ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivci.image = vk_->images[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = vk_->format;
            ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCreateImageView(vk_->device, &ivci, nullptr, &vk_->views[i]);
        }

        if (!dyn_render_ok && vkCreateRenderPass && vkCreateFramebuffer) {
            VkAttachmentDescription att{};
            att.format = vk_->format;
            att.samples = VK_SAMPLE_COUNT_1_BIT;
            att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = 1;
            sub.pColorAttachments = &ref;
            VkRenderPassCreateInfo rpci{};
            rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpci.attachmentCount = 1;
            rpci.pAttachments = &att;
            rpci.subpassCount = 1;
            rpci.pSubpasses = &sub;
            if (vkCreateRenderPass(vk_->device, &rpci, nullptr, &vk_->fallback_rp) == VK_SUCCESS) {
                for (uint32_t i = 0; i < vk_->image_count; ++i) {
                    VkFramebufferCreateInfo fbci{};
                    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
                    fbci.renderPass = vk_->fallback_rp;
                    fbci.attachmentCount = 1;
                    fbci.pAttachments = &vk_->views[i];
                    fbci.width = vk_->extent.width;
                    fbci.height = vk_->extent.height;
                    fbci.layers = 1;
                    vkCreateFramebuffer(vk_->device, &fbci, nullptr, &vk_->fallback_fbs[i]);
                }
            }
        }
    }

    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = vk_->queue_family;
    vkCreateCommandPool(vk_->device, &cpci, nullptr, &vk_->cmd_pool);

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = vk_->cmd_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    vkAllocateCommandBuffers(vk_->device, &cbai, &vk_->cmd);

    VkSemaphoreCreateInfo semci{};
    semci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    vkCreateSemaphore(vk_->device, &semci, nullptr, &vk_->img_avail);
    vkCreateSemaphore(vk_->device, &semci, nullptr, &vk_->render_done);

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(vk_->device, &fci, nullptr, &vk_->in_flight);
#else
    (void)err;
#endif

    caps_ = vk::DeviceCapsProbe::DetectProfile(
        cfg.icd_dylib_path, detected_gpu, detected_api, dyn_render_ok, eds1_ok, robust2_ok);

    const std::size_t ring_size = cfg.staging_ring_bytes > 0
        ? cfg.staging_ring_bytes
        : caps_.recommended_staging_bytes;
    staging_pool_ = std::make_unique<vk::StagingBufferPool>(semaphore_, ring_size);

    auto& st = state_tracker_.State();
    st.viewport_w = static_cast<float>(cfg.width);
    st.viewport_h = static_cast<float>(cfg.height);
    st.scissor_w  = cfg.width;
    st.scissor_h  = cfg.height;
    state_tracker_.InvalidateAll();

    initialized_ = true;
    std::ostringstream oss;
    oss << "[VulkanRenderer] icd=" << vk::DeviceCapsProbe::VendorName(caps_.icd_vendor)
        << " gpu=\"" << caps_.device_name << "\""
        << " dynRender=" << (caps_.has_dynamic_rendering ? "ON" : "FALLBACK_RP")
        << " eds1=" << (caps_.has_extended_dynamic_state ? "ON" : "BAKED_PIPE");
    scheduler_.AppendTrace(oss.str());
    return true;
}

bool VulkanRenderer::PresentFrame(float clear_r, float clear_g, float clear_b, float clear_a) {
    if (!initialized_) return false;
    clear_color_ = {clear_r, clear_g, clear_b, clear_a};

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    if (vk_->device != VK_NULL_HANDLE && vk_->swapchain != VK_NULL_HANDLE) {
        vk_->vkWaitForFences(vk_->device, 1, &vk_->in_flight, VK_TRUE, UINT64_MAX);
        vk_->vkResetFences(vk_->device, 1, &vk_->in_flight);

        uint32_t img_idx = 0;
        if (vk_->vkAcquireNextImageKHR(vk_->device, vk_->swapchain, UINT64_MAX,
                                       vk_->img_avail, VK_NULL_HANDLE, &img_idx) != VK_SUCCESS) {
            return false;
        }

        vk_->vkResetCommandBuffer(vk_->cmd, 0);
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vk_->vkBeginCommandBuffer(vk_->cmd, &bi);

        VkClearValue cv{};
        cv.color.float32[0] = clear_r;
        cv.color.float32[1] = clear_g;
        cv.color.float32[2] = clear_b;
        cv.color.float32[3] = clear_a;

        if (caps_.has_dynamic_rendering && vk_->vkCmdBeginRendering && vk_->vkCmdEndRendering) {
            VkImageMemoryBarrier to_color{};
            to_color.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            to_color.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            to_color.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            to_color.image = vk_->images[img_idx];
            to_color.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            to_color.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            vk_->vkCmdPipelineBarrier(vk_->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                      0, 0, nullptr, 0, nullptr, 1, &to_color);

            VkRenderingAttachmentInfo color_att{};
            color_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color_att.imageView = vk_->views[img_idx];
            color_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            color_att.clearValue = cv;

            VkRenderingInfo ri{};
            ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea = {{0, 0}, vk_->extent};
            ri.layerCount = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments = &color_att;
            vk_->vkCmdBeginRendering(vk_->cmd, &ri);
            vk_->vkCmdEndRendering(vk_->cmd);

            VkImageMemoryBarrier to_present{};
            to_present.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            to_present.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            to_present.image = vk_->images[img_idx];
            to_present.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            to_present.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            vk_->vkCmdPipelineBarrier(vk_->cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                      VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                      0, 0, nullptr, 0, nullptr, 1, &to_present);
        } else if (vk_->fallback_rp != VK_NULL_HANDLE) {
            VkRenderPassBeginInfo rpbi{};
            rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpbi.renderPass = vk_->fallback_rp;
            rpbi.framebuffer = vk_->fallback_fbs[img_idx];
            rpbi.renderArea = {{0, 0}, vk_->extent};
            rpbi.clearValueCount = 1;
            rpbi.pClearValues = &cv;
            vk_->vkCmdBeginRenderPass(vk_->cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vk_->vkCmdEndRenderPass(vk_->cmd);
        }

        vk_->vkEndCommandBuffer(vk_->cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &vk_->img_avail;
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &vk_->cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &vk_->render_done;
        vk_->vkQueueSubmit(vk_->queue, 1, &si, vk_->in_flight);

        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &vk_->render_done;
        pi.swapchainCount = 1;
        pi.pSwapchains = &vk_->swapchain;
        pi.pImageIndices = &img_idx;
        vk_->vkQueuePresentKHR(vk_->queue, &pi);
    }
#endif

    ++presented_frames_;
    staging_pool_->ReclaimCompleted();
    return true;
}

bool VulkanRenderer::PresentFramebuffer(const u8* rgba_pixels, u32 src_w, u32 src_h) {
    if (!initialized_ || !rgba_pixels || src_w == 0 || src_h == 0) return false;

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    if (vk_->device != VK_NULL_HANDLE && vk_->swapchain != VK_NULL_HANDLE &&
        vk_->vkCmdCopyBufferToImage && vk_->vkCmdBlitImage && vk_->vkCmdClearColorImage) {
        if (!vk_->EnsureFramebufferResources(src_w, src_h)) {
            return PresentFrame(0.08f, 0.04f, 0.12f, 1.0f);
        }

        vk_->vkWaitForFences(vk_->device, 1, &vk_->in_flight, VK_TRUE, UINT64_MAX);
        vk_->vkResetFences(vk_->device, 1, &vk_->in_flight);

        const std::size_t bytes = static_cast<std::size_t>(src_w) * static_cast<std::size_t>(src_h) * 4u;
        std::memcpy(vk_->fb_staging_mapped, rgba_pixels, bytes);

        uint32_t img_idx = 0;
        if (vk_->vkAcquireNextImageKHR(vk_->device, vk_->swapchain, UINT64_MAX,
                                       vk_->img_avail, VK_NULL_HANDLE, &img_idx) != VK_SUCCESS) {
            return false;
        }

        vk_->vkResetCommandBuffer(vk_->cmd, 0);
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vk_->vkBeginCommandBuffer(vk_->cmd, &bi);

        VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        // 1. Transition fb_image -> TRANSFER_DST, copy staging buffer -> fb_image
        VkImageMemoryBarrier fb_to_dst{};
        fb_to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        fb_to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        fb_to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        fb_to_dst.image = vk_->fb_image;
        fb_to_dst.subresourceRange = color_range;
        fb_to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

        VkImageMemoryBarrier sc_to_dst{};
        sc_to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        sc_to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        sc_to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        sc_to_dst.image = vk_->images[img_idx];
        sc_to_dst.subresourceRange = color_range;
        sc_to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

        VkImageMemoryBarrier init_barriers[2] = {fb_to_dst, sc_to_dst};
        vk_->vkCmdPipelineBarrier(vk_->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, init_barriers);

        VkBufferImageCopy copy{};
        copy.bufferOffset = 0;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {src_w, src_h, 1};
        vk_->vkCmdCopyBufferToImage(vk_->cmd, vk_->fb_staging_buf, vk_->fb_image,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        // 2. Clear letterbox background on swapchain image
        VkClearColorValue bg{{0.03f, 0.04f, 0.06f, 1.0f}};
        vk_->vkCmdClearColorImage(vk_->cmd, vk_->images[img_idx],
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &bg, 1, &color_range);

        // 3. Transition fb_image -> TRANSFER_SRC and blit with aspect-ratio preservation
        VkImageMemoryBarrier fb_to_src{};
        fb_to_src.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        fb_to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        fb_to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        fb_to_src.image = vk_->fb_image;
        fb_to_src.subresourceRange = color_range;
        fb_to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fb_to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vk_->vkCmdPipelineBarrier(vk_->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &fb_to_src);

        const float src_aspect = static_cast<float>(src_w) / static_cast<float>(src_h);
        const float dst_w_f = static_cast<float>(vk_->extent.width);
        const float dst_h_f = static_cast<float>(vk_->extent.height);
        int32_t out_x = 0, out_y = 0;
        int32_t out_w = static_cast<int32_t>(vk_->extent.width);
        int32_t out_h = static_cast<int32_t>(vk_->extent.height);
        if (dst_w_f / dst_h_f > src_aspect) {
            out_w = static_cast<int32_t>(dst_h_f * src_aspect);
            out_x = (static_cast<int32_t>(vk_->extent.width) - out_w) / 2;
        } else {
            out_h = static_cast<int32_t>(dst_w_f / src_aspect);
            out_y = (static_cast<int32_t>(vk_->extent.height) - out_h) / 2;
        }

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[0] = {0, 0, 0};
        blit.srcOffsets[1] = {static_cast<int32_t>(src_w), static_cast<int32_t>(src_h), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {out_x, out_y, 0};
        blit.dstOffsets[1] = {out_x + out_w, out_y + out_h, 1};
        vk_->vkCmdBlitImage(vk_->cmd,
                            vk_->fb_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            vk_->images[img_idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            1, &blit, VK_FILTER_LINEAR);

        // 4. Transition swapchain -> PRESENT_SRC_KHR
        VkImageMemoryBarrier sc_to_present{};
        sc_to_present.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        sc_to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        sc_to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        sc_to_present.image = vk_->images[img_idx];
        sc_to_present.subresourceRange = color_range;
        sc_to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vk_->vkCmdPipelineBarrier(vk_->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &sc_to_present);

        vk_->vkEndCommandBuffer(vk_->cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &vk_->img_avail;
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &vk_->cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &vk_->render_done;
        vk_->vkQueueSubmit(vk_->queue, 1, &si, vk_->in_flight);

        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &vk_->render_done;
        pi.swapchainCount = 1;
        pi.pSwapchains = &vk_->swapchain;
        pi.pImageIndices = &img_idx;
        vk_->vkQueuePresentKHR(vk_->queue, &pi);
    }
#endif

    ++presented_frames_;
    staging_pool_->ReclaimCompleted();
    return true;
}

void VulkanRenderer::TrimMemory() {
    const u64 tick = static_cast<u64>(presented_frames_);
    buffer_cache_.RunGarbageCollector(tick + 128);
    texture_cache_.RunGarbageCollector(tick + 128);
    staging_pool_->ReclaimCompleted();
}

void VulkanRenderer::Shutdown() {
    if (initialized_) {
        scheduler_.Flush();
        staging_pool_->ReclaimCompleted();
    }
#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    if (vk_) {
        if (vk_->device != VK_NULL_HANDLE) {
            if (vk_->vkDeviceWaitIdle) vk_->vkDeviceWaitIdle(vk_->device);
            vk_->DestroyFramebufferResources();
            auto load_dev = [&](const char* name) { return vk_->vkGetDeviceProcAddr(vk_->device, name); };
            auto vkDestroyFence       = reinterpret_cast<PFN_vkDestroyFence>(load_dev("vkDestroyFence"));
            auto vkDestroySemaphore   = reinterpret_cast<PFN_vkDestroySemaphore>(load_dev("vkDestroySemaphore"));
            auto vkDestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(load_dev("vkDestroyCommandPool"));
            auto vkDestroyFramebuffer = reinterpret_cast<PFN_vkDestroyFramebuffer>(load_dev("vkDestroyFramebuffer"));
            auto vkDestroyRenderPass  = reinterpret_cast<PFN_vkDestroyRenderPass>(load_dev("vkDestroyRenderPass"));
            auto vkDestroyImageView   = reinterpret_cast<PFN_vkDestroyImageView>(load_dev("vkDestroyImageView"));
            auto vkDestroySwapchainKHR= reinterpret_cast<PFN_vkDestroySwapchainKHR>(load_dev("vkDestroySwapchainKHR"));

            if (vk_->in_flight && vkDestroyFence) vkDestroyFence(vk_->device, vk_->in_flight, nullptr);
            if (vk_->img_avail && vkDestroySemaphore) vkDestroySemaphore(vk_->device, vk_->img_avail, nullptr);
            if (vk_->render_done && vkDestroySemaphore) vkDestroySemaphore(vk_->device, vk_->render_done, nullptr);
            if (vk_->cmd_pool && vkDestroyCommandPool) vkDestroyCommandPool(vk_->device, vk_->cmd_pool, nullptr);
            for (uint32_t i = 0; i < vk_->image_count; ++i) {
                if (vk_->fallback_fbs[i] && vkDestroyFramebuffer) vkDestroyFramebuffer(vk_->device, vk_->fallback_fbs[i], nullptr);
                if (vk_->views[i] && vkDestroyImageView) vkDestroyImageView(vk_->device, vk_->views[i], nullptr);
            }
            if (vk_->fallback_rp && vkDestroyRenderPass) vkDestroyRenderPass(vk_->device, vk_->fallback_rp, nullptr);
            if (vk_->swapchain && vkDestroySwapchainKHR) vkDestroySwapchainKHR(vk_->device, vk_->swapchain, nullptr);
            if (vk_->vkDestroyDevice) vk_->vkDestroyDevice(vk_->device, nullptr);
        }
        if (vk_->surface != VK_NULL_HANDLE && vk_->vkDestroySurfaceKHR) {
            vk_->vkDestroySurfaceKHR(vk_->instance, vk_->surface, nullptr);
        }
        if (vk_->instance != VK_NULL_HANDLE && vk_->vkDestroyInstance) {
            vk_->vkDestroyInstance(vk_->instance, nullptr);
        }
        if (vk_->icd_lib) {
            dlclose(vk_->icd_lib);
        }
        *vk_ = VulkanDeviceHandles{};
    }
#endif
    initialized_ = false;
    mappings_.clear();
    spirv_shaders_.clear();
    pipeline_cache_.clear();
    draw_calls_ = 0;
    clear_calls_ = 0;
    presented_frames_ = 0;
    dynamic_state_emissions_ = 0;
}

void VulkanRenderer::RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words) {
    spirv_shaders_[maxwell_offset] = std::move(spirv_words);
}

void VulkanRenderer::MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size) {
    mappings_.push_back(GpuMapping{gpu_va, host_ptr, size});
}

const u8* VulkanRenderer::ResolveGpuVa(u64 gpu_va, std::size_t bytes) const {
    for (const auto& m : mappings_) {
        if (gpu_va >= m.gpu_va && (gpu_va - m.gpu_va) + bytes <= m.size) {
            return m.host_ptr + (gpu_va - m.gpu_va);
        }
    }
    return nullptr;
}

vk::StagingSlice VulkanRenderer::UploadStaging(const void* data, std::size_t bytes, std::size_t alignment) {
    auto slice = staging_pool_->Request(bytes, alignment);
    if (slice.mapped && data && bytes > 0) {
        std::memcpy(slice.mapped, data, bytes);
    }
    return slice;
}

bool VulkanRenderer::SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count) {
    if (!initialized_ || !entries) return false;
    for (std::size_t e = 0; e < count; ++e) {
        const u32 word_count = entries[e].word_count;
        const u8* raw = ResolveGpuVa(entries[e].gpu_va, static_cast<std::size_t>(word_count) * 4u);
        if (!raw) return false;

        std::size_t idx = 0;
        while (idx < word_count) {
            u32 hdr = 0;
            std::memcpy(&hdr, raw + idx * 4u, 4);
            ++idx;

            const u32 mode   = (hdr >> 29) & 0x7u;
            const u32 mcount = (hdr >> 16) & 0x1FFFu;
            const u32 method = hdr & 0x1FFFu;

            if (mode == 4u) {
                ExecuteMaxwellMethod(method, mcount);
            } else if (mode == 1u) {
                for (u32 i = 0; i < mcount && idx < word_count; ++i, ++idx) {
                    u32 arg = 0;
                    std::memcpy(&arg, raw + idx * 4u, 4);
                    ExecuteMaxwellMethod(method + i, arg);
                }
            } else if (mode == 3u) {
                for (u32 i = 0; i < mcount && idx < word_count; ++i, ++idx) {
                    u32 arg = 0;
                    std::memcpy(&arg, raw + idx * 4u, 4);
                    ExecuteMaxwellMethod(method, arg);
                }
            } else if (mode == 5u) {
                for (u32 i = 0; i < mcount && idx < word_count; ++i, ++idx) {
                    u32 arg = 0;
                    std::memcpy(&arg, raw + idx * 4u, 4);
                    ExecuteMaxwellMethod(method + (i == 0 ? 0u : 1u), arg);
                }
            } else {
                break;
            }
        }
    }

    scheduler_.Flush();
    staging_pool_->ReclaimCompleted();
    return true;
}

void VulkanRenderer::ExecuteMaxwellMethod(u32 method, u32 arg) {
    auto& st = state_tracker_.State();
    switch (method) {
        case kMethodClearColorR: clear_color_[0] = BitsToFloat(arg); break;
        case kMethodClearColorG: clear_color_[1] = BitsToFloat(arg); break;
        case kMethodClearColorB: clear_color_[2] = BitsToFloat(arg); break;
        case kMethodClearColorA: clear_color_[3] = BitsToFloat(arg); break;
        case kMethodClearBuffers: RecordClear(); break;
        case kMethodDrawVertexFirst: vertex_first_ = arg; break;
        case kMethodDrawVertexCount: vertex_count_ = arg; break;
        case kMethodDepthTestEnable:
            st.depth_test_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;
        case kMethodDepthFunc:
            st.maxwell_depth_func = arg;
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;
        case kMethodCullEnable:
            st.cull_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodCullFace:
            st.maxwell_cull_face = arg;
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodShaderProgram0:
            st.vs_offset = arg;
            state_tracker_.MarkDirty(vk::dirty::kShaders);
            break;
        case kMethodShaderProgram4:
            st.fs_offset = arg;
            state_tracker_.MarkDirty(vk::dirty::kShaders);
            break;
        case kMethodVertexBeginGl: {
            const auto topo = vk::TranslateTopology(arg & 0xFFFFu);
            st.vk_topology = topo.vk_primitive_topology;
            state_tracker_.MarkDirty(vk::dirty::kPrimitiveTopology);
            break;
        }
        case kMethodVertexEndGl: RecordDraw(); break;
        default: break;
    }
}

void VulkanRenderer::FlushDirtyDynamicState() {
    const auto& st = state_tracker_.State();
    if (state_tracker_.ExchangeDirty(vk::dirty::kViewport)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("vkCmdSetViewport(" + std::to_string(static_cast<int>(st.viewport_w)) + "x" +
                               std::to_string(static_cast<int>(st.viewport_h)) + ")");
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kScissor)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("vkCmdSetScissor(" + std::to_string(st.scissor_w) + "x" +
                               std::to_string(st.scissor_h) + ")");
    }
    if (caps_.has_extended_dynamic_state) {
        if (state_tracker_.ExchangeDirty(vk::dirty::kCullMode)) {
            ++dynamic_state_emissions_;
            const u32 cm = vk::TranslateCullMode(st.cull_enable, st.maxwell_cull_face);
            scheduler_.AppendTrace("vkCmdSetCullMode(" + std::to_string(cm) + ")");
        }
        if (state_tracker_.ExchangeDirty(vk::dirty::kDepthTest)) {
            ++dynamic_state_emissions_;
            const u32 op = vk::TranslateCompareOp(st.maxwell_depth_func);
            scheduler_.AppendTrace("vkCmdSetDepthTestEnable(" + std::to_string(st.depth_test_enable ? 1 : 0) +
                                   ",op=" + std::to_string(op) + ")");
        }
        if (state_tracker_.ExchangeDirty(vk::dirty::kPrimitiveTopology)) {
            ++dynamic_state_emissions_;
            scheduler_.AppendTrace("vkCmdSetPrimitiveTopology(" + std::to_string(st.vk_topology) + ")");
        }
    } else {
        state_tracker_.ExchangeDirty(vk::dirty::kCullMode);
        state_tracker_.ExchangeDirty(vk::dirty::kDepthTest);
        state_tracker_.ExchangeDirty(vk::dirty::kPrimitiveTopology);
    }
}

void VulkanRenderer::RecordClear() {
    scheduler_.RequestRenderpass(config_.width, config_.height, true, clear_color_.data());
    ++clear_calls_;
    std::ostringstream oss;
    oss << "Clear(" << clear_color_[0] << "," << clear_color_[1] << ","
        << clear_color_[2] << "," << clear_color_[3] << ")";
    scheduler_.AppendTrace(oss.str());
}

void VulkanRenderer::RecordDraw() {
    scheduler_.RequestRenderpass(config_.width, config_.height, false, clear_color_.data());
    const auto& st = state_tracker_.State();

    const u32 cull_mode = vk::TranslateCullMode(st.cull_enable, st.maxwell_cull_face);
    const u32 depth_op  = vk::TranslateCompareOp(st.maxwell_depth_func);

    PipelineKey key{};
    key.vs_offset = st.vs_offset;
    key.fs_offset = st.fs_offset;
    key.vk_topology = caps_.has_extended_dynamic_state ? 0u : st.vk_topology;
    key.baked_cull_mode = caps_.has_extended_dynamic_state ? 0u : cull_mode;
    key.baked_depth_key = caps_.has_extended_dynamic_state
        ? 0u
        : ((st.depth_test_enable ? 1u : 0u) | (depth_op << 1));

    auto it = pipeline_cache_.find(key);
    if (it == pipeline_cache_.end()) {
        const u64 pipe_id = static_cast<u64>(pipeline_cache_.size() + 1);
        pipeline_cache_.emplace(key, pipe_id);
        scheduler_.AppendTrace("vkCreateGraphicsPipelines(id=" + std::to_string(pipe_id) + ")");
    }
    state_tracker_.ExchangeDirty(vk::dirty::kShaders);

    FlushDirtyDynamicState();
    ++draw_calls_;
    scheduler_.AppendTrace("vkCmdDraw(first=" + std::to_string(vertex_first_) +
                           ", count=" + std::to_string(vertex_count_) + ")");
}

} // namespace switch_nce
