#include "switch_nce/vk_renderer.hpp"
#include "switch_nce/vk/maxwell_to_vk.hpp"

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

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{1280, 720};
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    uint32_t image_count = 0;
    VkImage images[8]{};
    VkImageView views[8]{};
    VkRenderPass fallback_rp = VK_NULL_HANDLE;
    VkFramebuffer fallback_fbs[8]{};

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

    // Create 3-image swapchain matching KosmicKrisp-iOS WSI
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

        // Classic VkRenderPass fallback when ICD lacks dynamicRendering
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

void VulkanRenderer::Shutdown() {
#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    if (vk_) {
        if (vk_->device && vk_->vkDeviceWaitIdle) vk_->vkDeviceWaitIdle(vk_->device);
        if (vk_->device && vk_->vkDestroyDevice) vk_->vkDestroyDevice(vk_->device, nullptr);
        if (vk_->surface && vk_->vkDestroySurfaceKHR) vk_->vkDestroySurfaceKHR(vk_->instance, vk_->surface, nullptr);
        if (vk_->instance && vk_->vkDestroyInstance) vk_->vkDestroyInstance(vk_->instance, nullptr);
        if (vk_->icd_lib) dlclose(vk_->icd_lib);
        *vk_ = VulkanDeviceHandles{};
    }
#endif
    initialized_ = false;
}

void VulkanRenderer::RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words) {
    spirv_shaders_[maxwell_offset] = std::move(spirv_words);
}

void VulkanRenderer::MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size) {
    mappings_.push_back({gpu_va, host_ptr, size});
}

vk::StagingSlice VulkanRenderer::UploadStaging(const void* data, std::size_t bytes, std::size_t alignment) {
    auto slice = staging_pool_->Request(bytes, alignment);
    if (slice.mapped && data && bytes > 0) {
        std::memcpy(slice.mapped, data, bytes);
    }
    return slice;
}

const u8* VulkanRenderer::ResolveGpuVa(u64 gpu_va, std::size_t bytes) const {
    for (const auto& m : mappings_) {
        if (gpu_va >= m.gpu_va && (gpu_va + bytes) <= (m.gpu_va + m.size)) {
            return m.host_ptr + (gpu_va - m.gpu_va);
        }
    }
    return nullptr;
}

void VulkanRenderer::FlushDirtyDynamicState() {
    const auto& st = state_tracker_.State();
    if (state_tracker_.ExchangeDirty(vk::dirty::kViewport)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("[vkCmdSetViewport]");
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kScissor)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("[vkCmdSetScissor]");
    }
    if (!caps_.has_extended_dynamic_state) {
        state_tracker_.ExchangeDirty(vk::dirty::kPrimitiveTopology);
        state_tracker_.ExchangeDirty(vk::dirty::kCullMode);
        state_tracker_.ExchangeDirty(vk::dirty::kDepthTest);
        return;
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kPrimitiveTopology)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace(std::string("[vkCmdSetPrimitiveTopology] ") + vk::TopologyName(st.vk_topology));
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kCullMode)) {
        ++dynamic_state_emissions_;
        const u32 vk_cull = vk::TranslateCullMode(st.cull_enable, st.maxwell_cull_face);
        scheduler_.AppendTrace("[vkCmdSetCullMode] mode=" + std::to_string(vk_cull));
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kDepthTest)) {
        ++dynamic_state_emissions_;
        const u32 vk_op = vk::TranslateCompareOp(st.maxwell_depth_func);
        scheduler_.AppendTrace("[vkCmdSetDepthTestEnable+CompareOp] enable=" +
                               std::to_string(st.depth_test_enable ? 1 : 0) +
                               " op=" + std::to_string(vk_op));
    }
}

void VulkanRenderer::RecordClear() {
    ++clear_calls_;
    scheduler_.RequestRenderpass(config_.width, config_.height, true, clear_color_.data());
}

void VulkanRenderer::RecordDraw() {
    ++draw_calls_;
    scheduler_.RequestRenderpass(config_.width, config_.height, false, nullptr);
    FlushDirtyDynamicState();

    const auto& st = state_tracker_.State();
    PipelineKey key{};
    key.vs_offset   = st.vs_offset;
    key.fs_offset   = st.fs_offset;
    key.vk_topology = st.vk_topology;
    if (!caps_.has_extended_dynamic_state) {
        key.baked_cull_mode = vk::TranslateCullMode(st.cull_enable, st.maxwell_cull_face);
        key.baked_depth_key = (st.depth_test_enable ? 0x100u : 0u) | vk::TranslateCompareOp(st.maxwell_depth_func);
    }

    auto it = pipeline_cache_.find(key);
    const bool hit = (it != pipeline_cache_.end());
    if (!hit) {
        pipeline_cache_.emplace(key, static_cast<u64>(pipeline_cache_.size() + 1));
    }

    std::ostringstream oss;
    oss << "[vkCmdDraw] pipe=" << (hit ? "HIT" : "MISS(build)")
        << " vs=0x" << std::hex << key.vs_offset
        << " fs=0x" << key.fs_offset << std::dec
        << " first=" << vertex_first_
        << " count=" << vertex_count_;
    scheduler_.AppendTrace(oss.str());
}

void VulkanRenderer::ExecuteMaxwellMethod(u32 method, u32 arg) {
    auto& st = state_tracker_.State();
    switch (method) {
        case kMethodClearColorR: clear_color_[0] = BitsToFloat(arg); break;
        case kMethodClearColorG: clear_color_[1] = BitsToFloat(arg); break;
        case kMethodClearColorB: clear_color_[2] = BitsToFloat(arg); break;
        case kMethodClearColorA: clear_color_[3] = BitsToFloat(arg); break;
        case kMethodClearBuffers: RecordClear(); break;

        case kMethodShaderProgram0:
            if (st.vs_offset != arg) {
                st.vs_offset = arg;
                state_tracker_.MarkDirty(vk::dirty::kShaders);
            }
            break;
        case kMethodShaderProgram4:
            if (st.fs_offset != arg) {
                st.fs_offset = arg;
                state_tracker_.MarkDirty(vk::dirty::kShaders);
            }
            break;

        case kMethodCullEnable:
            st.cull_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodCullFace:
            st.maxwell_cull_face = arg;
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodDepthTestEnable:
            st.depth_test_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;
        case kMethodDepthFunc:
            st.maxwell_depth_func = arg;
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;

        case kMethodVertexBeginGl: {
            const auto topo = vk::TranslateTopology(arg & 0xFFFFu);
            if (st.vk_topology != topo.vk_primitive_topology) {
                st.vk_topology = topo.vk_primitive_topology;
                state_tracker_.MarkDirty(vk::dirty::kPrimitiveTopology);
            }
            break;
        }
        case kMethodDrawVertexFirst: vertex_first_ = arg; break;
        case kMethodDrawVertexCount: vertex_count_ = arg; break;
        case kMethodVertexEndGl:     RecordDraw(); break;
        default: break;
    }
}

bool VulkanRenderer::SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count) {
    if (!initialized_ || !entries) return false;

    scheduler_.RequestOutsideRenderPass();
    scheduler_.AppendTrace(caps_.has_synchronization2
        ? "[vkCmdPipelineBarrier2:UNDEFINED->COLOR_ATTACHMENT_OPTIMAL]"
        : "[vkCmdPipelineBarrier:UNDEFINED->COLOR_ATTACHMENT_OPTIMAL]");

    for (std::size_t e = 0; e < count; ++e) {
        const std::size_t bytes = static_cast<std::size_t>(entries[e].word_count) * sizeof(u32);
        const u8* raw = ResolveGpuVa(entries[e].gpu_va, bytes);
        if (!raw) return false;

        std::size_t i = 0;
        while (i < entries[e].word_count) {
            u32 hdr = 0;
            std::memcpy(&hdr, raw + i * sizeof(u32), sizeof(u32));
            ++i;

            const u32 mode   = (hdr >> 29) & 0x7u;
            const u32 cnt    = (hdr >> 16) & 0x1FFFu;
            const u32 method = hdr & 0x1FFFu;

            if (mode == 4) {
                ExecuteMaxwellMethod(method, cnt);
                continue;
            }
            if (i + cnt > entries[e].word_count) return false;

            u32 cur = method;
            for (u32 k = 0; k < cnt; ++k) {
                u32 arg = 0;
                std::memcpy(&arg, raw + (i + k) * sizeof(u32), sizeof(u32));
                ExecuteMaxwellMethod(cur, arg);
                if (mode == 1) ++cur;
                else if (mode == 5 && k == 0) ++cur;
            }
            i += cnt;
        }
    }

    scheduler_.Flush(false);
    scheduler_.AppendTrace("[vkQueuePresentKHR]");
    return true;
}

} // namespace switch_nce
