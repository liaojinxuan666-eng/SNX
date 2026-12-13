#pragma once

#include "switch_nce/jit_memory.hpp"
#include "switch_nce/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace switch_nce {

#pragma pack(push, 1)
struct NsoSegmentHeader {
    u32 file_offset;
    u32 memory_offset;
    u32 decompressed_size;
};

struct NsoHeader {
    u32 magic;                  // 'NSO0' (0x304F534E)
    u32 version;
    u32 reserved0;
    u32 flags;                  // bit0: text LZ4, bit1: ro LZ4, bit2: data LZ4
    NsoSegmentHeader text;
    u32 module_name_offset;
    NsoSegmentHeader ro;
    u32 module_name_size;
    NsoSegmentHeader data;
    u32 bss_size;
    std::array<u8, 32> build_id;
    u32 text_compressed_size;
    u32 ro_compressed_size;
    u32 data_compressed_size;
    std::array<u8, 28> reserved1;
    u32 api_info_offset;
    u32 api_info_size;
    u32 dynstr_offset;
    u32 dynstr_size;
    u32 dynsym_offset;
    u32 dynsym_size;
    std::array<u8, 32> text_hash;
    std::array<u8, 32> ro_hash;
    std::array<u8, 32> data_hash;
};
#pragma pack(pop)

static_assert(sizeof(NsoHeader) == 0x100, "NSO0 header must be 0x100 bytes");

constexpr u32 kNsoMagic = 0x304F534Eu; // "NSO0" little-endian

struct LoadedNsoImage {
    DualMappedJitRegion memory;
    std::size_t text_offset = 0;
    std::size_t text_size   = 0;
    std::size_t ro_offset   = 0;
    std::size_t ro_size     = 0;
    std::size_t data_offset = 0;
    std::size_t data_size   = 0;
    std::size_t bss_size    = 0;
    std::size_t trampoline_offset = 0;
    std::size_t trampoline_size   = 0;
    std::array<u8, 32> build_id{};
};

class NsoLoader {
public:
    // Loads an NSO0 buffer into a 16KB-aligned DualMappedJitRegion, reserving a trailing
    // branch-island region for ARM64 NCE trampolines within +/-128MB of .text.
    static bool LoadFromMemory(
        const u8* file_data,
        std::size_t file_size,
        LoadedNsoImage& out_image,
        std::size_t trampoline_reserve_bytes = 256 * 1024,
        std::string* error_out = nullptr);

    // Minimal zero-dependency LZ4 raw block decompressor used by NSO0 segments.
    static bool DecompressLz4Block(
        const u8* src,
        std::size_t src_size,
        u8* dst,
        std::size_t dst_size);
};

} // namespace switch_nce
