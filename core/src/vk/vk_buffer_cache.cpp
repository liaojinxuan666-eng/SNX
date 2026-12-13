#include "switch_nce/vk/vk_buffer_cache.hpp"

#include <algorithm>
#include <cstring>

namespace switch_nce::vk {

BufferCache::BufferCache(std::size_t vram_budget_bytes)
    : vram_budget_bytes_(vram_budget_bytes) {}

BufferEntry& BufferCache::ObtainBuffer(u64 gpu_va, const u8* guest_src, std::size_t size, u64 current_tick) {
    auto it = entries_.find(gpu_va);
    if (it != entries_.end() && it->second.size >= size) {
        BufferEntry& entry = it->second;
        entry.last_used_tick = current_tick;
        if (entry.dirty && guest_src && size > 0) {
            std::memcpy(entry.shadow_data.data(), guest_src, size);
            entry.dirty = false;
        }
        return entry;
    }

    if (it != entries_.end()) {
        resident_bytes_ = (resident_bytes_ >= it->second.size) ? (resident_bytes_ - it->second.size) : 0;
        entries_.erase(it);
    }

    BufferEntry entry{};
    entry.gpu_va = gpu_va;
    entry.size = size;
    entry.last_used_tick = current_tick;
    entry.dirty = false;
    entry.shadow_data.resize(size, 0);
    if (guest_src && size > 0) {
        std::memcpy(entry.shadow_data.data(), guest_src, size);
    }
    resident_bytes_ += size;

    auto [inserted, _] = entries_.emplace(gpu_va, std::move(entry));
    return inserted->second;
}

std::size_t BufferCache::MarkRangeDirty(u64 gpu_va, std::size_t size) {
    const u64 end = gpu_va + size;
    std::size_t marked = 0;
    for (auto& [base, entry] : entries_) {
        const u64 entry_end = base + entry.size;
        if (!(end <= base || gpu_va >= entry_end)) {
            entry.dirty = true;
            ++marked;
        }
    }
    return marked;
}

std::size_t BufferCache::RunGarbageCollector(u64 current_tick, u64 min_age_ticks) {
    if (resident_bytes_ <= vram_budget_bytes_) return 0;

    std::vector<std::pair<u64, u64>> candidates; // (last_used_tick, gpu_va)
    candidates.reserve(entries_.size());
    for (const auto& [va, entry] : entries_) {
        if (current_tick >= entry.last_used_tick + min_age_ticks) {
            candidates.emplace_back(entry.last_used_tick, va);
        }
    }
    std::sort(candidates.begin(), candidates.end());

    std::size_t evicted_bytes = 0;
    for (const auto& [tick, va] : candidates) {
        (void)tick;
        if (resident_bytes_ <= vram_budget_bytes_) break;
        auto it = entries_.find(va);
        if (it != entries_.end()) {
            const std::size_t sz = it->second.size;
            resident_bytes_ = (resident_bytes_ >= sz) ? (resident_bytes_ - sz) : 0;
            evicted_bytes += sz;
            entries_.erase(it);
        }
    }
    return evicted_bytes;
}

} // namespace switch_nce::vk
