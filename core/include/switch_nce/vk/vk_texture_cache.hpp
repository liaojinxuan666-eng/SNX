#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <cstddef>
#include <unordered_map>
#include <vector>

namespace switch_nce::vk {

// Tegra X1 Maxwell Block-Linear (GOB 64B x 8 rows) texture descriptor & cache.
struct TextureKey {
    u64 gpu_va = 0;
    u32 width  = 0;
    u32 height = 0;
    u32 bytes_per_pixel = 4;
    u32 gob_blocks_y    = 1; // 1, 2, 4, 8, 16, 32

    bool operator==(const TextureKey& o) const {
        return gpu_va == o.gpu_va && width == o.width && height == o.height &&
               bytes_per_pixel == o.bytes_per_pixel && gob_blocks_y == o.gob_blocks_y;
    }
};

struct TextureKeyHash {
    std::size_t operator()(const TextureKey& k) const {
        return static_cast<std::size_t>(k.gpu_va) ^
               (static_cast<std::size_t>(k.width) << 17) ^
               (static_cast<std::size_t>(k.height) << 5) ^
               (static_cast<std::size_t>(k.gob_blocks_y) << 29);
    }
};

struct TextureEntry {
    TextureKey key{};
    u64 last_used_tick = 0;
    std::vector<u8> linear_pixels; // Deswizzled RGBA/linear bytes ready for vkCmdCopyBufferToImage
};

class TextureCache {
public:
    explicit TextureCache(std::size_t vram_budget_bytes = 256 * 1024 * 1024);

    // Real Tegra X1 Block-Linear -> Pitch-Linear deswizzler (GOB = 64 bytes wide x 8 rows high).
    static void DeswizzleBlockLinear(
        const u8* src_swizzled,
        std::size_t src_size,
        u8* dst_linear,
        u32 width,
        u32 height,
        u32 bytes_per_pixel,
        u32 gob_blocks_y);

    TextureEntry& ObtainTexture(
        const TextureKey& key,
        const u8* swizzled_src,
        std::size_t swizzled_size,
        u64 current_tick);

    std::size_t RunGarbageCollector(u64 current_tick, u64 min_age_ticks = 120);

    std::size_t EntryCount() const noexcept { return entries_.size(); }
    std::size_t ResidentBytes() const noexcept { return resident_bytes_; }

private:
    std::size_t vram_budget_bytes_;
    std::size_t resident_bytes_ = 0;
    std::unordered_map<TextureKey, TextureEntry, TextureKeyHash> entries_;
};

} // namespace switch_nce::vk
