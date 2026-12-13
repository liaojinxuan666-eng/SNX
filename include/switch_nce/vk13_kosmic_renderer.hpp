#pragma once

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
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

struct Vk13RendererConfig {
    std::string icd_dylib_path;           // e.g. "<AppBundle>/Frameworks/libvulkan_kosmickrisp.dylib"
    void* ca_metal_layer = nullptr;       // CAMetalLayer* for VK_EXT_metal_surface
    u32 width  = 1280;
    u32 height = 720;
    std::size_t staging_ring_bytes = 16 * 1024 * 1024; // 16 MiB Jetsam-safe ring on iPhone
    bool enable_dynamic_rendering = true; // Vulkan 1.3 core vkCmdBeginRendering
};

// Pure Vulkan 1.3 renderer tailored for KosmicKrisp-iOS, adopting Eden's renderer_vulkan architecture:
//   - MasterSemaphore (Timeline Semaphore ticks)
//   - CommandScheduler (Dynamic Rendering pass batching for Apple TBDR GPUs)
//   - StateTracker (64-bit dirty flags for Extended Dynamic State 1/2/3)
//   - StagingBufferPool (tick-reclaimed ring allocator)
//   - Compact Pipeline Cache keyed by (vs_offset, fs_offset, vk_topology)
class Vk13KosmicRenderer {
public:
    Vk13KosmicRenderer();
    ~Vk13KosmicRenderer();

    Vk13KosmicRenderer(const Vk13KosmicRenderer&) = delete;
    Vk13KosmicRenderer& operator=(const Vk13KosmicRenderer&) = delete;

    bool Initialize(const Vk13RendererConfig& cfg, std::string* err = nullptr);
    void Shutdown();

    void RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words);
    void MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size);

    // Invoked from Rust `nvdrv` FFI callback on SUBMIT_GPFIFO.
    bool SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count);

    // Upload uniform/vertex data through Eden-style tick-reclaimed StagingBufferPool.
    vk::StagingSlice UploadStaging(const void* data, std::size_t bytes, std::size_t alignment = 256);

    bool IsInitialized() const { return initialized_; }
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

    struct PipelineKey {
        u32 vs_offset;
        u32 fs_offset;
        u32 vk_topology;
        bool operator==(const PipelineKey& o) const {
            return vs_offset == o.vs_offset && fs_offset == o.fs_offset && vk_topology == o.vk_topology;
        }
    };

    struct PipelineKeyHash {
        std::size_t operator()(const PipelineKey& k) const {
            return (static_cast<std::size_t>(k.vs_offset) << 21) ^
                   (static_cast<std::size_t>(k.fs_offset) << 7) ^ k.vk_topology;
        }
    };

    const u8* ResolveGpuVa(u64 gpu_va, std::size_t bytes) const;
    void ExecuteMaxwellMethod(u32 method, u32 arg);
    void FlushDirtyDynamicState();
    void RecordClear();
    void RecordDraw();

    Vk13RendererConfig config_{};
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
