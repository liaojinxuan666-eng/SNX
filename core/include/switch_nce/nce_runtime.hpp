#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace switch_nce {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

constexpr std::size_t kIosPageSize   = 16384;
constexpr u64         kSwitchTimerHz = 19200000ULL;

constexpr std::size_t AlignUp(std::size_t v, std::size_t align) {
    return (v + align - 1) & ~(align - 1);
}

// iOS vm_remap dual-mapped RW/RX JIT region (POSIX mmap fallback on Linux).
class DualMappedJitRegion {
public:
    DualMappedJitRegion() = default;
    ~DualMappedJitRegion();
    DualMappedJitRegion(const DualMappedJitRegion&) = delete;
    DualMappedJitRegion& operator=(const DualMappedJitRegion&) = delete;

    bool Allocate(std::size_t requested_bytes, std::string* err = nullptr);
    void Release();
    void FlushInstructionCache(std::size_t offset, std::size_t size) const;

    u8* RwBase() const { return rw_base_; }
    const u8* RxBase() const { return rx_base_; }
    std::size_t Size() const { return size_; }
    bool IsValid() const { return rw_base_ != nullptr && rx_base_ != nullptr; }

private:
    u8* rw_base_ = nullptr;
    const u8* rx_base_ = nullptr;
    std::size_t size_ = 0;
    bool dual_mapped_ = false;
};

struct NceTrampolineTargets {
    u64 svc_dispatch_fn = 0;
    u64 tls_read_fn     = 0;
    u64 timer_cntpct_fn = 0;
};

struct RewriteStats {
    std::size_t scanned = 0;
    std::size_t svc_patched = 0;
    std::size_t tpidrro_patched = 0;
    std::size_t cntfrq_patched = 0;
    std::size_t cntpct_patched = 0;
    std::size_t trampoline_bytes_used = 0;
};

class Arm64Rewriter {
public:
    static bool RewriteTextInPlace(
        u8* rw_base,
        std::size_t text_offset,
        std::size_t text_size,
        std::size_t trampoline_offset,
        std::size_t trampoline_capacity,
        const NceTrampolineTargets& targets,
        RewriteStats& out_stats,
        std::string* err = nullptr);
};

} // namespace switch_nce
