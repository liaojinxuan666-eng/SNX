#include "switch_nce/vk/vk_staging_buffer_pool.hpp"

#include <algorithm>

namespace switch_nce::vk {

StagingBufferPool::StagingBufferPool(MasterSemaphore& semaphore, std::size_t ring_bytes)
    : semaphore_(semaphore),
      backing_(AlignUp(ring_bytes, kIosPageSize), 0) {}

std::size_t StagingBufferPool::ReclaimCompleted() {
    std::size_t reclaimed = 0;
    while (!watches_.empty() && semaphore_.IsFree(watches_.front().tick)) {
        const auto& w = watches_.front();
        const std::size_t span = (w.end >= w.start) ? (w.end - w.start) : 0;
        reclaimed += span;
        used_bytes_ = (used_bytes_ >= span) ? (used_bytes_ - span) : 0;
        tail_ = w.end;
        watches_.pop_front();
    }
    if (watches_.empty()) {
        head_ = 0;
        tail_ = 0;
        used_bytes_ = 0;
    }
    return reclaimed;
}

StagingSlice StagingBufferPool::Request(std::size_t bytes, std::size_t alignment) {
    ReclaimCompleted();
    const std::size_t aligned_bytes = AlignUp(std::max<std::size_t>(bytes, 1), alignment);
    if (aligned_bytes > backing_.size()) {
        return {};
    }

    std::size_t aligned_head = AlignUp(head_, alignment);
    if (aligned_head + aligned_bytes > backing_.size()) {
        // Wrap around ring buffer; wait for oldest GPU tick if needed
        while (!watches_.empty() && watches_.front().start < aligned_bytes) {
            semaphore_.Wait(watches_.front().tick);
            ReclaimCompleted();
        }
        aligned_head = 0;
    }

    // Ensure we don't overwrite in-flight GPU slices ahead of head
    while (!watches_.empty()) {
        const auto& w = watches_.front();
        const bool overlaps = !(aligned_head + aligned_bytes <= w.start || aligned_head >= w.end);
        if (!overlaps) break;
        semaphore_.Wait(w.tick);
        ReclaimCompleted();
    }

    const u64 tick = semaphore_.CurrentTick();
    watches_.push_back({aligned_head, aligned_head + aligned_bytes, tick});
    head_ = aligned_head + aligned_bytes;
    used_bytes_ += aligned_bytes;

    return StagingSlice{
        backing_.data() + aligned_head,
        aligned_head,
        bytes,
        tick,
    };
}

} // namespace switch_nce::vk
