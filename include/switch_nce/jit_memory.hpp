#pragma once

#include "switch_nce/types.hpp"

#include <cstddef>
#include <string>

namespace switch_nce {

// Dual-mapped executable region:
// - rw_base: writable alias for loading NSO0 segments, in-place ARM64 patching, and trampoline emission
// - rx_base: executable alias for native AArch64 execution (W^X compliant on iOS via vm_remap)
class DualMappedJitRegion {
public:
    DualMappedJitRegion() = default;
    ~DualMappedJitRegion();

    DualMappedJitRegion(const DualMappedJitRegion&) = delete;
    DualMappedJitRegion& operator=(const DualMappedJitRegion&) = delete;

    DualMappedJitRegion(DualMappedJitRegion&& other) noexcept;
    DualMappedJitRegion& operator=(DualMappedJitRegion&& other) noexcept;

    bool Allocate(std::size_t requested_bytes, std::string* error_out = nullptr);
    void Release();

    // Flush D-cache / invalidate I-cache for [offset, offset + size) on the RX alias.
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

} // namespace switch_nce
