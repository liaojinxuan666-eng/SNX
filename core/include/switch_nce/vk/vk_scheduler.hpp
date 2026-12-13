#pragma once

#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk/vk_master_semaphore.hpp"

#include <functional>
#include <string>
#include <vector>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's Scheduler (renderer_vulkan/vk_scheduler.h).
// Batches Vulkan 1.3 Dynamic Rendering passes (vkCmdBeginRendering / vkCmdEndRendering)
// so Apple Silicon TBDR GPUs don't suffer redundant tile store/load flushes between draws.
class CommandScheduler {
public:
    explicit CommandScheduler(MasterSemaphore& semaphore);

    // Ensure the active command buffer is inside a Vulkan 1.3 dynamic rendering pass.
    void RequestRenderpass(u32 width, u32 height, bool clear_color, const float rgba[4]);

    // Ensure the active command buffer is outside any render pass (for barriers/copies/blits).
    void RequestOutsideRenderPass();

    // Queue a Vulkan command recording operation into the current chunk.
    void Record(std::function<void()> op);

    // Flush queued commands, end any active render pass, and advance the MasterSemaphore tick.
    u64 Flush(bool wait_idle = false);

    bool InRenderPass() const noexcept { return in_render_pass_; }
    std::size_t RenderPassTransitions() const noexcept { return renderpass_begins_; }
    const std::vector<std::string>& Trace() const noexcept { return trace_; }
    void AppendTrace(std::string entry) { trace_.push_back(std::move(entry)); }

private:
    MasterSemaphore& semaphore_;
    bool in_render_pass_ = false;
    u32 active_w_ = 0;
    u32 active_h_ = 0;
    std::size_t renderpass_begins_ = 0;
    std::vector<std::function<void()>> pending_ops_;
    std::vector<std::string> trace_;
};

} // namespace switch_nce::vk
