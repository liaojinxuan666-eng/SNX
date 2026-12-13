#pragma once

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk/vk_device_caps.hpp"
#include "switch_nce/vk/vk_master_semaphore.hpp"
#include "switch_nce/vk/vk_scheduler.hpp"
#include "switch_nce/vk/vk_staging_buffer_pool.hpp"
#include "switch_nce/vk/vk_state_tracker.hpp"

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

// Pure Vulkan 1.3 renderer with Eden-style iOS compatibility fallbacks:
//   - Decoupled from any specific ICD (loads whichever Vulkan ICD is bundled in Frameworks/)
//   - Automatically falls back from EDS1/DynamicRendering to classic pipeline-baked state if ICD lacks it
//   - Uses MasterSemaphore + StagingBufferPool + TBDR-friendly CommandScheduler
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
    vk::StagingSlice UploadStaging(const void* data, std::size_t bytes, std::size_t alignment = 256);

    bool IsInitialized() const { return initialized_; }
    const vk::VulkanDeviceCaps& Caps() const { return caps_; }
    std::size_t DrawCalls() const { return draw_calls_; }
    std::size_t ClearCalls() const { return clear_calls_; }
    std::size_t CachedPipelines() const { return pipeline_cache_.size(); }
    std::size_t DynamicStateEmissions() const { return dynamic_state_emissions_; }
    std::size_t RenderPassBegins() const { return scheduler_.RenderPassTransitions(); }
    vk::MasterSemaphore& Semaphore() { return semaphore_; }
    vk::StagingBufferPool& StagingPool() { return *staging_pool_; }
    const std::vector<std::string>& FrameTrace() const { return scheduler_.Trace(); }

private:
    struct GpuMapping {
        u64 gpu_va = 0;
        const u8* host_ptr = nullptr;
        std::size_t size = 0;
    };

    // When EDS1 is unavailable on an ICD, cull/depth state is folded into the PipelineKey
    // (exact Eden/Yuzu compatibility fallback pattern).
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
    void* icd_handle_ = nullptr;

    vk::MasterSemaphore semaphore_{};
    vk::CommandScheduler scheduler_;
    vk::StateTracker state_tracker_{};
    std::unique_ptr<vk::StagingBufferPool> staging_pool_;

    std::array<float, 4> clear_color_{0.0f, 0.0f, 0.0f, 1.0f};
    u32 vertex_first_ = 0;
    u32 vertex_count_ = 0;

    std::vector<GpuMapping> mappings_;
    std::unordered_map<u32, std::vector<u32>> spirv_shaders_;
    std::unordered_map<PipelineKey, u64, PipelineKeyHash> pipeline_cache_;

    std::size_t draw_calls_ = 0;
    std::size_t clear_calls_ = 0;
    std::size_t dynamic_state_emissions_ = 0;
};

} // namespace switch_nce
