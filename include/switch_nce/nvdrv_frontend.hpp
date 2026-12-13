#pragma once

#include "switch_nce/gpu_backend.hpp"
#include "switch_nce/hle_kernel.hpp"
#include "switch_nce/types.hpp"

#include <memory>
#include <unordered_map>
#include <vector>

namespace switch_nce {

// Maxwell DMA Pushbuffer submission entry (Tegra X1 GPFIFO format)
struct GpfifoEntry {
    u64 gpu_va = 0;
    u32 word_count = 0;
};

// Subset of Nvidia Maxwell 3D (class 0xB197) method offsets (word indices)
namespace maxwell3d {
constexpr u32 kClearColorR     = 0x0360;
constexpr u32 kClearColorG     = 0x0361;
constexpr u32 kClearColorB     = 0x0362;
constexpr u32 kClearColorA     = 0x0363;
constexpr u32 kClearBuffers    = 0x0674;
constexpr u32 kVertexBeginGl   = 0x0586;
constexpr u32 kVertexEndGl     = 0x0585;
constexpr u32 kDrawVertexCount = 0x035E;
constexpr u32 kDrawVertexFirst = 0x035D;
constexpr u32 kShaderProgram0  = 0x0800; // Vertex shader offset
constexpr u32 kShaderProgram4  = 0x0840; // Fragment shader offset
} // namespace maxwell3d

// Decodes Maxwell GPFIFO command streams into IGpuBackend calls.
class MaxwellCommandProcessor {
public:
    explicit MaxwellCommandProcessor(std::shared_ptr<IGpuBackend> backend);

    // Map a guest GPU virtual address range to a host pointer for GPFIFO reads.
    void MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size);

    // Process one or more GPFIFO pushbuffer entries (standard Tegra X1 DMA header format).
    bool SubmitGpfifo(const std::vector<GpfifoEntry>& entries);

private:
    void ExecuteMethod(u32 method, u32 argument);
    const u8* ResolveGpuVa(u64 gpu_va, std::size_t bytes_needed) const;

    struct GpuMapping {
        u64 gpu_va = 0;
        const u8* host_ptr = nullptr;
        std::size_t size = 0;
    };

    std::shared_ptr<IGpuBackend> backend_;
    std::vector<GpuMapping> mappings_;

    // Latched Maxwell 3D register state
    ClearColorCommand pending_clear_{};
    DrawArraysCommand pending_draw_{};
};

// Horizon OS `nvdrv` HLE service session (/dev/nvmap, /dev/nvhost-as-gpu, /dev/nvhost-gpu)
class NvDrvServiceSession : public IServiceSession {
public:
    explicit NvDrvServiceSession(std::shared_ptr<MaxwellCommandProcessor> processor);

    std::string Name() const override { return "nvdrv"; }
    CmifResponse HandleCmif(const CmifRequest& req) override;

private:
    std::shared_ptr<MaxwellCommandProcessor> processor_;
    s32 next_fd_ = 1;
    std::unordered_map<s32, std::string> open_fds_;
};

} // namespace switch_nce
