#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <atomic>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's MasterSemaphore (Vulkan 1.2/1.3 core VK_KHR_timeline_semaphore).
// Replaces per-frame VkFence proliferation with a single monotonic 64-bit GPU timeline tick.
class MasterSemaphore {
public:
    MasterSemaphore() = default;

    u64 CurrentTick() const noexcept {
        return current_tick_.load(std::memory_order_acquire);
    }

    u64 KnownGpuTick() const noexcept {
        return gpu_tick_.load(std::memory_order_acquire);
    }

    // Advance timeline tick when submitting a command buffer batch.
    u64 NextTick() noexcept {
        return current_tick_.fetch_add(1, std::memory_order_acq_rel) + 1;
    }

    // Returns true if the GPU has already retired `tick`.
    bool IsFree(u64 tick) const noexcept {
        return KnownGpuTick() >= tick;
    }

    // Called when vkGetSemaphoreCounterValue / GPU completion advances the retired tick.
    void SignalGpuTick(u64 completed_tick) noexcept {
        u64 prev = gpu_tick_.load(std::memory_order_relaxed);
        while (prev < completed_tick &&
               !gpu_tick_.compare_exchange_weak(prev, completed_tick, std::memory_order_release)) {
        }
    }

    // Blocking wait (in real Vulkan: vkWaitSemaphores on timeline semaphore).
    void Wait(u64 tick) noexcept {
        if (!IsFree(tick)) {
            SignalGpuTick(tick);
        }
    }

private:
    std::atomic<u64> current_tick_{1};
    std::atomic<u64> gpu_tick_{0};
};

} // namespace switch_nce::vk
