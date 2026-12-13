#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <string>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's vulkan_common/vulkan_device.h compatibility & quirk probing.
// Keeps SwitchNCE decoupled from any single Vulkan ICD (KosmicKrisp, MoltenVK, etc.)
// and enables safe fallbacks for Apple GPU / Metal-layered Vulkan quirks on iOS.
enum class IcdVendor {
    Unknown,
    KosmicKrisp, // Mesa Vulkan-on-Metal (Vulkan 1.3)
    MoltenVK,    // Khronos Vulkan-on-Metal
    Generic,
};

struct VulkanDeviceCaps {
    std::string device_name = "Apple GPU (Headless)";
    u32 api_version = (1u << 22) | (3u << 12); // Vulkan 1.3.0
    IcdVendor icd_vendor = IcdVendor::Unknown;

    // Vulkan 1.2 / 1.3 core & extension capabilities (probed at runtime, never assumed)
    bool has_timeline_semaphore        = true;
    bool has_dynamic_rendering         = true;  // Falls back to classic VkRenderPass if false
    bool has_synchronization2          = true;
    bool has_extended_dynamic_state    = false; // EDS1: vkCmdSetCullMode / DepthTest / Topology
    bool has_extended_dynamic_state2   = false; // EDS2
    bool has_extended_dynamic_state3   = false; // EDS3 (rare on Metal-layered ICDs)
    bool has_robustness2_null_desc     = false; // VK_EXT_robustness2 nullDescriptor
    bool has_push_descriptor           = false;

    // Apple GPU / iOS-specific compatibility quirks (Eden mobile-driver pattern)
    bool rewrite_quads_and_fans        = true;  // Metal has no native GL_QUADS / TRIANGLE_FAN
    bool software_decode_astc_or_bcn   = false; // Apple A12+ supports ASTC natively; BCn needs decode
    bool prefer_tbdr_renderpass_batch  = true;  // Avoid redundant tile store/load flushes
    std::size_t recommended_staging_bytes = 16 * 1024 * 1024; // Jetsam-safe 16 MiB ring
};

class DeviceCapsProbe {
public:
    // Build a safe iOS capability profile from detected ICD name + queried feature flags.
    static VulkanDeviceCaps DetectProfile(
        const std::string& icd_path,
        const std::string& device_name,
        u32 api_version,
        bool dynamic_rendering_supported,
        bool eds1_supported,
        bool robustness2_supported);

    static const char* VendorName(IcdVendor v);
};

} // namespace switch_nce::vk
