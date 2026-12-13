#pragma once

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk/shader_recompiler_bridge.hpp"
#include "switch_nce/vk/vk_buffer_cache.hpp"
#include "switch_nce/vk/vk_device_caps.hpp"
#include "switch_nce/vk/vk_master_semaphore.hpp"
#include "switch_nce/vk/vk_scheduler.hpp"
#include "switch_nce/vk/vk_staging_buffer_pool.hpp"
#include "switch_nce/vk/vk_state_tracker.hpp"
#include "switch_nce/vk/vk_texture_cache.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace switch_nce {

struct VulkanRendererConfig {
    std::string icd_dylib_path;           // Pluggable Vulkan ICD dylib (e.g. libvulkan_kosmickrisp.dylib)
    void* native_metal_layer = nullptr;   // CAMetalLayer* for VK_EXT_metal_surface
    u32 width  = 1280;
    u32 height = 720;
    std::size_t staging_ring_bytes = 16 * 1024 * 1024;
    bool prefer_dynamic_rendering = true;
    bool prefer_extended_dynamic_state = true;
};

struct VulkanDeviceHandles; // Opaque PIMPL holding real VkDevice/VkSwapchainKHR/VkQueue on iOS

class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();

    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    bool Initialize(const VulkanRendererConfig& cfg, std::string* err = nullptr);
    void Shutdown();

    void RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words);
    void MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size);
    bool SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count);

    // Real swapchain frame acquisition + DynamicRendering/RenderPass clear present (called on VSync).
    bool PresentFrame(float clear_r = 0.06f, float clear_g = 0.08f, float clear_b = 0.14f, float clear_a = 1.0f);

    // Uploads a guest RGBA8 framebuffer (e.g. 1280x720 from vi:u / NRO) via VkBuffer -> VkImage -> vkCmdBlitImage
    // with aspect-ratio-preserving bilinear scaling onto the Vulkan 1.3 swapchain.
    bool PresentFramebuffer(const u8* rgba_pixels, u32 src_w, u32 src_h);

    // Jetsam-safe memory trim hooked to iOS didReceiveMemoryWarning.
    void TrimMemory();

    vk::StagingSlice UploadStaging(const void* data, std::size_t bytes, std::size_t alignment = 256);

    bool IsInitialized() const { return initialized_; }
    const vk::VulkanDeviceCaps& Caps() const { return caps_; }
    std::size_t DrawCalls() const { return draw_calls_; }
    std::size_t ClearCalls() const { return clear_calls_; }
    std::size_t PresentedFrames() const { return presented_frames_; }
    std::size_t CachedPipelines() const { return pipeline_cache_.size(); }
    std::size_t DynamicStateEmissions() const { return dynamic_state_emissions_; }
    std::size_t RenderPassBegins() const { return scheduler_.RenderPassTransitions(); }
    vk::MasterSemaphore& Semaphore() { return semaphore_; }
    vk::StagingBufferPool& StagingPool() { return *staging_pool_; }
    vk::BufferCache& Buffers() { return buffer_cache_; }
    vk::TextureCache& Textures() { return texture_cache_; }
    vk::MaxwellShaderCache& Shaders() { return shader_cache_; }
    const std::vector<std::string>& FrameTrace() const { return scheduler_.Trace(); }

private:
    struct GpuMapping {
        u64 gpu_va = 0;
        const u8* host_ptr = nullptr;
        std::size_t size = 0;
    };

    struct PipelineKey {
        u32 vs_offset = 0;
        u32 fs_offset = 0;
        u32 vk_topology = 3;
        u32 baked_cull_mode = 0;
        u32 baked_depth_key = 0;
        bool operator==(const PipelineKey& o) const {
            return vs_offset == o.vs_offset && fs_offset == o.fs_offset &&
                   vk_topology == o.vk_topology && baked_cull_mode == o.baked_cull_mode &&
                   baked_depth_key == o.baked_depth_key;
        }
    };

    struct PipelineKeyHash {
        std::size_t operator()(const PipelineKey& k) const {
            std::size_t h = static_cast<std::size_t>(k.vs_offset) * 1315423911ULL;
            h ^= (static_cast<std::size_t>(k.fs_offset) << 7) ^ (static_cast<std::size_t>(k.vk_topology) << 19);
            h ^= (static_cast<std::size_t>(k.baked_cull_mode) << 3) ^ (static_cast<std::size_t>(k.baked_depth_key) << 11);
            return h;
        }
    };

    const u8* ResolveGpuVa(u64 gpu_va, std::size_t bytes) const;
    void ExecuteMaxwellMethod(u32 method, u32 arg);
    void FlushDirtyDynamicState();
    void RecordClear();
    void RecordDraw();

    VulkanRendererConfig config_{};
    vk::VulkanDeviceCaps caps_{};
    bool initialized_ = false;
    std::unique_ptr<VulkanDeviceHandles> vk_;

    vk::MasterSemaphore semaphore_{};
    vk::CommandScheduler scheduler_;
    vk::StateTracker state_tracker_{};
    std::unique_ptr<vk::StagingBufferPool> staging_pool_;
    vk::BufferCache buffer_cache_{128 * 1024 * 1024};
    vk::TextureCache texture_cache_{192 * 1024 * 1024};
    vk::MaxwellShaderCache shader_cache_{};

    std::array<float, 4> clear_color_{0.06f, 0.08f, 0.14f, 1.0f};
    u32 vertex_first_ = 0;
    u32 vertex_count_ = 0;

    std::vector<GpuMapping> mappings_;
    std::unordered_map<u32, std::vector<u32>> spirv_shaders_;
    std::unordered_map<PipelineKey, u64, PipelineKeyHash> pipeline_cache_;

    std::size_t draw_calls_ = 0;
    std::size_t clear_calls_ = 0;
    std::size_t presented_frames_ = 0;
    std::size_t dynamic_state_emissions_ = 0;
};

} // namespace switch_nce
