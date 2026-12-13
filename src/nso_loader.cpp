#include "switch_nce/nso_loader.hpp"

#include <algorithm>
#include <cstring>

namespace switch_nce {

bool NsoLoader::DecompressLz4Block(
    const u8* src,
    std::size_t src_size,
    u8* dst,
    std::size_t dst_size) {
    std::size_t in = 0;
    std::size_t out = 0;

    while (in < src_size) {
        const u8 token = src[in++];

        // 1. Copy literals
        std::size_t literal_len = (token >> 4) & 0x0Fu;
        if (literal_len == 15) {
            while (in < src_size) {
                const u8 extra = src[in++];
                literal_len += extra;
                if (extra != 255) break;
            }
        }
        if (in + literal_len > src_size || out + literal_len > dst_size) {
            return false;
        }
        if (literal_len > 0) {
            std::memcpy(dst + out, src + in, literal_len);
            in += literal_len;
            out += literal_len;
        }

        if (in >= src_size) {
            break; // End of block
        }

        // 2. Copy match
        if (in + 2 > src_size) return false;
        const u16 offset = static_cast<u16>(src[in]) | (static_cast<u16>(src[in + 1]) << 8);
        in += 2;
        if (offset == 0 || offset > out) return false;

        std::size_t match_len = (token & 0x0Fu) + 4;
        if ((token & 0x0Fu) == 15) {
            while (in < src_size) {
                const u8 extra = src[in++];
                match_len += extra;
                if (extra != 255) break;
            }
        }
        if (out + match_len > dst_size) return false;

        // Byte-by-byte copy handles overlapping RLE matches cleanly
        for (std::size_t i = 0; i < match_len; ++i) {
            dst[out] = dst[out - offset];
            ++out;
        }
    }

    return out == dst_size;
}

bool NsoLoader::LoadFromMemory(
    const u8* file_data,
    std::size_t file_size,
    LoadedNsoImage& out_image,
    std::size_t trampoline_reserve_bytes,
    std::string* error_out) {
    if (!file_data || file_size < sizeof(NsoHeader)) {
        if (error_out) *error_out = "NSO0 buffer smaller than header";
        return false;
    }

    NsoHeader hdr{};
    std::memcpy(&hdr, file_data, sizeof(NsoHeader));
    if (hdr.magic != kNsoMagic) {
        if (error_out) *error_out = "Invalid NSO0 magic";
        return false;
    }

    const std::size_t text_end = static_cast<std::size_t>(hdr.text.memory_offset) + hdr.text.decompressed_size;
    const std::size_t ro_end   = static_cast<std::size_t>(hdr.ro.memory_offset) + hdr.ro.decompressed_size;
    const std::size_t data_end = static_cast<std::size_t>(hdr.data.memory_offset) + hdr.data.decompressed_size + hdr.bss_size;

    const std::size_t image_end = AlignUp(std::max({text_end, ro_end, data_end}), kIosPageSize);
    const std::size_t tramp_aligned = AlignUp(trampoline_reserve_bytes, kIosPageSize);
    const std::size_t total_bytes = image_end + tramp_aligned;

    if (!out_image.memory.Allocate(total_bytes, error_out)) {
        return false;
    }

    std::memset(out_image.memory.RwBase(), 0, total_bytes);

    auto load_segment = [&](const NsoSegmentHeader& seg, u32 compressed_size, bool is_compressed, const char* name) -> bool {
        if (seg.decompressed_size == 0) return true;
        const std::size_t src_bytes = is_compressed ? compressed_size : seg.decompressed_size;
        if (static_cast<std::size_t>(seg.file_offset) + src_bytes > file_size) {
            if (error_out) *error_out = std::string("Segment out of bounds: ") + name;
            return false;
        }
        u8* dst = out_image.memory.RwBase() + seg.memory_offset;
        const u8* src = file_data + seg.file_offset;
        if (is_compressed) {
            if (!DecompressLz4Block(src, src_bytes, dst, seg.decompressed_size)) {
                if (error_out) *error_out = std::string("LZ4 decompression failed: ") + name;
                return false;
            }
        } else {
            std::memcpy(dst, src, seg.decompressed_size);
        }
        return true;
    };

    if (!load_segment(hdr.text, hdr.text_compressed_size, (hdr.flags & 0x1u) != 0, ".text")) return false;
    if (!load_segment(hdr.ro,   hdr.ro_compressed_size,   (hdr.flags & 0x2u) != 0, ".rodata")) return false;
    if (!load_segment(hdr.data, hdr.data_compressed_size, (hdr.flags & 0x4u) != 0, ".data")) return false;

    out_image.text_offset       = hdr.text.memory_offset;
    out_image.text_size         = hdr.text.decompressed_size;
    out_image.ro_offset         = hdr.ro.memory_offset;
    out_image.ro_size           = hdr.ro.decompressed_size;
    out_image.data_offset       = hdr.data.memory_offset;
    out_image.data_size         = hdr.data.decompressed_size;
    out_image.bss_size          = hdr.bss_size;
    out_image.trampoline_offset = image_end;
    out_image.trampoline_size   = tramp_aligned;
    out_image.build_id          = hdr.build_id;

    return true;
}

} // namespace switch_nce
