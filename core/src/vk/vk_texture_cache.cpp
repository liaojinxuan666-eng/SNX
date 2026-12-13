#include "switch_nce/vk/vk_texture_cache.hpp"

#include <algorithm>
#include <cstring>

namespace switch_nce::vk {

namespace {

// Tegra X1 / Maxwell GOB (Group of Bytes): 64 bytes wide x 8 rows high = 512 bytes.
// Within a GOB, x in [0..63] and y in [0..7] map via Nvidia's standard bit interleaving:
//   offset = ((x & 0x20) << 3) | ((y & 0x06) << 5) | ((x & 0x10) << 1) | ((y & 0x01) << 4) | (x & 0x0F)
inline std::size_t GobOffset(u32 x_byte, u32 y_row) {
    return static_cast<std::size_t>(
        ((x_byte & 0x20u) << 3) |
        ((y_row  & 0x06u) << 5) |
        ((x_byte & 0x10u) << 1) |
        ((y_row  & 0x01u) << 4) |
        (x_byte & 0x0Fu));
}

} // namespace

TextureCache::TextureCache(std::size_t vram_budget_bytes)
    : vram_budget_bytes_(vram_budget_bytes) {}

void TextureCache::DeswizzleBlockLinear(
    const u8* src_swizzled,
    std::size_t src_size,
    u8* dst_linear,
    u32 width,
    u32 height,
    u32 bytes_per_pixel,
    u32 gob_blocks_y) {
    if (!src_swizzled || !dst_linear || width == 0 || height == 0 || bytes_per_pixel == 0) return;

    const u32 block_h_gobs = std::max<u32>(gob_blocks_y, 1);
    const u32 block_h_rows = block_h_gobs * 8u;
    const u32 pitch_bytes  = width * bytes_per_pixel;
    const u32 gobs_x       = (pitch_bytes + 63u) / 64u;
    const std::size_t block_size_bytes = static_cast<std::size_t>(block_h_gobs) * 512u;

    for (u32 y = 0; y < height; ++y) {
        const u32 block_y   = y / block_h_rows;
        const u32 gob_in_by = (y % block_h_rows) / 8u;
        const u32 row_in_g  = y % 8u;

        for (u32 x = 0; x < width; ++x) {
            const u32 x_byte   = x * bytes_per_pixel;
            const u32 gob_x    = x_byte / 64u;
            const u32 bx_in_g  = x_byte % 64u;

            const std::size_t block_index = static_cast<std::size_t>(block_y) * gobs_x + gob_x;
            const std::size_t src_off = block_index * block_size_bytes +
                                        static_cast<std::size_t>(gob_in_by) * 512u +
                                        GobOffset(bx_in_g, row_in_g);
            const std::size_t dst_off = static_cast<std::size_t>(y) * pitch_bytes + x_byte;

            if (src_off + bytes_per_pixel <= src_size) {
                std::memcpy(dst_linear + dst_off, src_swizzled + src_off, bytes_per_pixel);
            }
        }
    }
}

TextureEntry& TextureCache::ObtainTexture(
    const TextureKey& key,
    const u8* swizzled_src,
    std::size_t swizzled_size,
    u64 current_tick) {
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        it->second.last_used_tick = current_tick;
        return it->second;
    }

    TextureEntry entry{};
    entry.key = key;
    entry.last_used_tick = current_tick;
    const std::size_t linear_bytes = static_cast<std::size_t>(key.width) * key.height * key.bytes_per_pixel;
    entry.linear_pixels.assign(linear_bytes, 0);
    DeswizzleBlockLinear(swizzled_src, swizzled_size, entry.linear_pixels.data(),
                         key.width, key.height, key.bytes_per_pixel, key.gob_blocks_y);
    resident_bytes_ += linear_bytes;

    auto [inserted, _] = entries_.emplace(key, std::move(entry));
    return inserted->second;
}

std::size_t TextureCache::RunGarbageCollector(u64 current_tick, u64 min_age_ticks) {
    if (resident_bytes_ <= vram_budget_bytes_) return 0;

    std::vector<std::pair<u64, TextureKey>> candidates;
    for (const auto& [k, e] : entries_) {
        if (current_tick >= e.last_used_tick + min_age_ticks) {
            candidates.emplace_back(e.last_used_tick, k);
        }
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    std::size_t evicted = 0;
    for (const auto& [tick, k] : candidates) {
        (void)tick;
        if (resident_bytes_ <= vram_budget_bytes_) break;
        auto it = entries_.find(k);
        if (it != entries_.end()) {
            const std::size_t sz = it->second.linear_pixels.size();
            resident_bytes_ = (resident_bytes_ >= sz) ? (resident_bytes_ - sz) : 0;
            evicted += sz;
            entries_.erase(it);
        }
    }
    return evicted;
}

} // namespace switch_nce::vk
