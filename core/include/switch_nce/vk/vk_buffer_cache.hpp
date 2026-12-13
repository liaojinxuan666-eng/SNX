#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <cstddef>
#include <unordered_map>
#include <vector>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's BufferCache with iOS Jetsam LRU VRAM GC.
// Tracks guest 40-bit GPU VA ranges -> host-mirrored Vulkan buffer entries & dirty page flags.
struct BufferEntry {
    u64 gpu_va = 0;
    std::size_t size = 0;
    u64 last_used_tick = 0;
    bool dirty = true;
    std::vector<u8> shadow_data; // Host staging mirror (binds to VkBuffer on device)
};

class BufferCache {
public:
    explicit BufferCache(std::size_t vram_budget_bytes = 256 * 1024 * 1024);

    // Find or allocate a cached buffer for [gpu_va, gpu_va + size) and sync from guest memory if dirty.
    BufferEntry& ObtainBuffer(u64 gpu_va, const u8* guest_src, std::size_t size, u64 current_tick);

    // Mark any cached buffer overlapping [gpu_va, gpu_va + size) as dirty (called on CPU write / Mach fault).
    std::size_t MarkRangeDirty(u64 gpu_va, std::size_t size);

    // Jetsam-friendly LRU GC: evicts least-recently-used buffers when ResidentBytes() > VramBudget().
    std::size_t RunGarbageCollector(u64 current_tick, u64 min_age_ticks = 60);

    std::size_t EntryCount() const noexcept { return entries_.size(); }
    std::size_t ResidentBytes() const noexcept { return resident_bytes_; }
    std::size_t VramBudget() const noexcept { return vram_budget_bytes_; }

private:
    std::size_t vram_budget_bytes_;
    std::size_t resident_bytes_ = 0;
    std::unordered_map<u64, BufferEntry> entries_;
};

} // namespace switch_nce::vk
