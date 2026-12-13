#pragma once

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace switch_nce {

// Maxwell 3D (class 0xB197) graphics state decoded from Tegra X1 GPFIFO pushbuffers
// and lowered directly to Vulkan 1.3 Dynamic Rendering on KosmicKrisp-iOS.
struct MaxwellGraphicsState {
    std::array<float, 4> clear_color{0.0f, 0.0f, 0.0f, 1.0f};
    u32 viewport_x = 0;
    u32 viewport_y = 0;
    u32 viewport_w = 1280;
    u32 viewport_h = 720;
    u32 vertex_shader_offset   = 0;
    u32 fragment_shader_offset = 0;
    u32 primitive_topology     = 4; // Triangles
    u32 vertex_first           = 0;
    u32 vertex_count           = 0;
};

struct Vk13RendererConfig {
    std::string icd_dylib_path;     // e.g. "<AppBundle>/Frameworks/libvulkan_kosmickrisp.dylib"
    void* ca_metal_layer = nullptr; // CAMetalLayer* for VK_EXT_metal_surface
    u32 width  = 1280;
    u32 height = 720;
    bool enable_dynamic_rendering = true; // Vulkan 1.3 core vkCmdBeginRendering
};

// Pure Vulkan 1.3 renderer tailored for KosmicKrisp-iOS (dlopen + vk_icdGetInstanceProcAddr).
// Follows Eden / Yuzu Android Vulkan architecture:
//   - Dynamic Rendering (VK_API_VERSION_1_3) avoids VkRenderPass/VkFramebuffer explosion
//   - Synchronization2 (vkCmdPipelineBarrier2) for swapchain image layout transitions
//   - Compact shader & pipeline cache keyed by (vs_hash, fs_hash, topology)
class Vk13KosmicRenderer {
public:
    Vk13KosmicRenderer() = default;
    ~Vk13KosmicRenderer();

    Vk13KosmicRenderer(const Vk13KosmicRenderer&) = delete;
    Vk13KosmicRenderer& operator=(const Vk13KosmicRenderer&) = delete;

    bool Initialize(const Vk13RendererConfig& cfg, std::string* err = nullptr);
    void Shutdown();

    // Register a translated SPIR-V shader binary for a Maxwell shader offset.
    void RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words);

    // Map guest GPU VA -> host memory so Maxwell GPFIFO pushbuffers can be read.
    void MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size);

    // Main entry invoked from Rust `nvdrv` FFI callback on SUBMIT_GPFIFO.
    bool SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count);

    // Diagnostics & stats
    bool IsInitialized() const { return initialized_; }
    std::size_t DrawCalls() const { return draw_calls_; }
    std::size_t ClearCalls() const { return clear_calls_; }
    std::size_t CachedPipelines() const { return pipeline_cache_.size(); }
    const std::vector<std::string>& FrameTrace() const { return frame_trace_; }

private:
    struct GpuMapping {
        u64 gpu_va = 0;
        const u8* host_ptr = nullptr;
        std::size_t size = 0;
    };

    struct PipelineKey {
        u32 vs_offset;
        u32 fs_offset;
        u32 topology;
        bool operator==(const PipelineKey& o) const {
            return vs_offset == o.vs_offset && fs_offset == o.fs_offset && topology == o.topology;
        }
    };

    struct PipelineKeyHash {
        std::size_t operator()(const PipelineKey& k) const {
            return (static_cast<std::size_t>(k.vs_offset) << 21) ^
                   (static_cast<std::size_t>(k.fs_offset) << 7) ^ k.topology;
        }
    };

    const u8* ResolveGpuVa(u64 gpu_va, std::size_t bytes) const;
    void ExecuteMaxwellMethod(u32 method, u32 arg);
    void RecordClear();
    void RecordDraw();

    Vk13RendererConfig config_{};
    bool initialized_ = false;
    void* icd_handle_ = nullptr; // dlopen handle for libvulkan_kosmickrisp.dylib

    MaxwellGraphicsState state_{};
    std::vector<GpuMapping> mappings_;
    std::unordered_map<u32, std::vector<u32>> spirv_shaders_;
    std::unordered_map<PipelineKey, u64, PipelineKeyHash> pipeline_cache_;

    std::size_t draw_calls_ = 0;
    std::size_t clear_calls_ = 0;
    std::vector<std::string> frame_trace_;
};

} // namespace switch_nce
