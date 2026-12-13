#pragma once

#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk/vk_master_semaphore.hpp"

#include <cstddef>
#include <deque>
#include <vector>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's StagingBufferPool (vk_staging_buffer_pool.h).
// Uses a single persistent Jetsam-friendly ring buffer (default 16 MiB on iPhone)
// with MasterSemaphore tick reclamation to avoid per-frame vkAllocateMemory churn.
struct StagingSlice {
    u8* mapped = nullptr;
    std::size_t offset = 0;
    std::size_t size = 0;
    u64 tick = 0;
};

class StagingBufferPool {
public:
    explicit StagingBufferPool(MasterSemaphore& semaphore, std::size_t ring_bytes = 16 * 1024 * 1024);

    // Allocate an aligned slice from the ring buffer for uniform/vertex/texture upload.
    StagingSlice Request(std::size_t bytes, std::size_t alignment = 256);

    // Reclaim all ring slices whose timeline tick has been retired by the GPU.
    std::size_t ReclaimCompleted();

    std::size_t Capacity() const noexcept { return backing_.size(); }
    std::size_t UsedBytes() const noexcept { return used_bytes_; }

private:
    struct WatchEntry {
        std::size_t start = 0;
        std::size_t end   = 0;
        u64 tick          = 0;
    };

    MasterSemaphore& semaphore_;
    std::vector<u8> backing_; // Maps to persistent host-visible VkBuffer on device
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    std::size_t used_bytes_ = 0;
    std::deque<WatchEntry> watches_;
};

} // namespace switch_nce::vk
