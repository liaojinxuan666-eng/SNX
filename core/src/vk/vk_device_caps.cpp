#include "switch_nce/vk/vk_device_caps.hpp"

#include <algorithm>
#include <cctype>

namespace switch_nce::vk {

namespace {

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

} // namespace

VulkanDeviceCaps DeviceCapsProbe::DetectProfile(
    const std::string& icd_path,
    const std::string& device_name,
    u32 api_version,
    bool dynamic_rendering_supported,
    bool eds1_supported,
    bool robustness2_supported) {
    VulkanDeviceCaps caps{};
    caps.device_name = device_name.empty() ? "Apple GPU" : device_name;
    caps.api_version = api_version;

    const std::string lower_icd = ToLower(icd_path);
    const std::string lower_dev = ToLower(caps.device_name);

    if (lower_icd.find("kosmickrisp") != std::string::npos) {
        caps.icd_vendor = IcdVendor::KosmicKrisp;
    } else if (lower_icd.find("moltenvk") != std::string::npos) {
        caps.icd_vendor = IcdVendor::MoltenVK;
    } else {
        caps.icd_vendor = IcdVendor::Generic;
    }

    const u32 major = (api_version >> 22) & 0x7Fu;
    const u32 minor = (api_version >> 12) & 0x3FFu;
    const bool is_vk13 = (major > 1) || (major == 1 && minor >= 3);

    caps.has_timeline_semaphore = (major > 1) || (major == 1 && minor >= 2);
    caps.has_dynamic_rendering  = is_vk13 && dynamic_rendering_supported;
    caps.has_synchronization2   = is_vk13;
    caps.has_extended_dynamic_state = eds1_supported;
    caps.has_robustness2_null_desc  = robustness2_supported;

    // Apple Silicon TBDR GPU quirks (iOS A12..A19)
    const bool is_apple_gpu = lower_dev.find("apple") != std::string::npos ||
                              caps.icd_vendor == IcdVendor::KosmicKrisp ||
                              caps.icd_vendor == IcdVendor::MoltenVK;
    if (is_apple_gpu) {
        caps.rewrite_quads_and_fans       = true;
        caps.prefer_tbdr_renderpass_batch = true;
        caps.recommended_staging_bytes    = 16 * 1024 * 1024; // Jetsam-friendly on 4GB-8GB iPhones
    }

    return caps;
}

const char* DeviceCapsProbe::VendorName(IcdVendor v) {
    switch (v) {
        case IcdVendor::KosmicKrisp: return "KosmicKrisp";
        case IcdVendor::MoltenVK:    return "MoltenVK";
        case IcdVendor::Generic:     return "GenericICD";
        default:                     return "Unknown";
    }
}

} // namespace switch_nce::vk
