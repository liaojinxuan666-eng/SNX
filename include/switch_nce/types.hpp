#pragma once

#include <cstddef>
#include <cstdint>

namespace switch_nce {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

using GuestAddr = u64;
using Handle    = u32;

constexpr std::size_t kSwitchPageSize = 4096;   // Horizon OS / Tegra X1 4KB page
constexpr std::size_t kIosPageSize    = 16384;  // Apple Silicon iOS 16KB page
constexpr u64         kSwitchTimerHz  = 19200000ULL; // Tegra X1 CNTFRQ_EL0 = 19.2 MHz
constexpr u64         kAppleTimerHz   = 24000000ULL; // Apple Silicon CNTFRQ_EL0 = 24.0 MHz

constexpr std::size_t AlignUp(std::size_t value, std::size_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

struct ResultCode {
    u32 raw = 0;

    constexpr ResultCode() = default;
    constexpr explicit ResultCode(u32 v) : raw(v) {}
    constexpr ResultCode(u32 module_id, u32 description)
        : raw((module_id & 0x1FFu) | ((description & 0x1FFFu) << 9)) {}

    constexpr bool IsSuccess() const { return raw == 0; }
    constexpr u32 Module() const { return raw & 0x1FFu; }
    constexpr u32 Description() const { return (raw >> 9) & 0x1FFFu; }
};

constexpr ResultCode kResultSuccess{0};
constexpr ResultCode kResultInvalidHandle{1, 114};
constexpr ResultCode kResultInvalidAddress{1, 102};
constexpr ResultCode kResultNotFound{1, 121};
constexpr ResultCode kResultUnimplemented{1, 120};

} // namespace switch_nce
