#include "switch_nce/vk/vk_scheduler.hpp"

#include <sstream>

namespace switch_nce::vk {

CommandScheduler::CommandScheduler(MasterSemaphore& semaphore)
    : semaphore_(semaphore) {}

void CommandScheduler::RequestRenderpass(u32 width, u32 height, bool clear_color, const float rgba[4]) {
    // Batch consecutive draws inside the same Vulkan 1.3 Dynamic Rendering pass on Apple TBDR GPUs
    // unless a clear or resolution change explicitly requires starting a new pass.
    if (in_render_pass_ && !clear_color && active_w_ == width && active_h_ == height) {
        return;
    }
    if (in_render_pass_) {
        RequestOutsideRenderPass();
    }

    in_render_pass_ = true;
    active_w_ = width;
    active_h_ = height;
    ++renderpass_begins_;

    std::ostringstream oss;
    oss << "[vkCmdBeginRendering] " << width << "x" << height
        << (clear_color ? " loadOp=CLEAR" : " loadOp=LOAD");
    if (clear_color && rgba) {
        oss << " rgba=(" << rgba[0] << "," << rgba[1] << "," << rgba[2] << "," << rgba[3] << ")";
    }
    trace_.push_back(oss.str());
}

void CommandScheduler::RequestOutsideRenderPass() {
    if (!in_render_pass_) return;
    in_render_pass_ = false;
    trace_.push_back("[vkCmdEndRendering]");
}

void CommandScheduler::Record(std::function<void()> op) {
    pending_ops_.push_back(std::move(op));
}

u64 CommandScheduler::Flush(bool wait_idle) {
    for (auto& op : pending_ops_) {
        op();
    }
    pending_ops_.clear();

    RequestOutsideRenderPass();

    const u64 submitted_tick = semaphore_.CurrentTick();
    semaphore_.NextTick();

    std::ostringstream oss;
    oss << "[vkQueueSubmit2] timeline_signal_tick=" << submitted_tick
        << (wait_idle ? " (wait_idle)" : " (async)");
    trace_.push_back(oss.str());

    if (wait_idle) {
        semaphore_.Wait(submitted_tick);
    }
    return submitted_tick;
}

} // namespace switch_nce::vk
