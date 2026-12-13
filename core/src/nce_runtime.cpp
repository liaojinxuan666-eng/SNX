#include "switch_nce/nce_runtime.hpp"

#include <cstring>

#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/vm_map.h>
#else
#include <sys/mman.h>
#endif

namespace switch_nce {

namespace {

constexpr u32 kSvcMask       = 0xFFE0001Fu;
constexpr u32 kSvcMatch      = 0xD4000001u;
constexpr u32 kMrsRegMask    = 0xFFFFFFE0u;
constexpr u32 kMrsTpidrroEl0 = 0xD53BD060u;
constexpr u32 kMrsCntfrqEl0  = 0xD53BE000u;
constexpr u32 kMrsCntpctEl0  = 0xD53BE020u;

u32 EncodeBl(s64 byte_offset) {
    return 0x94000000u | static_cast<u32>((byte_offset >> 2) & 0x03FFFFFF);
}
u32 EncodeMovz(u8 rd, u16 imm16, u8 shift) {
    return 0xD2800000u | (static_cast<u32>((shift / 16) & 3) << 21) | (static_cast<u32>(imm16) << 5) | (rd & 31);
}
u32 EncodeMovk(u8 rd, u16 imm16, u8 shift) {
    return 0xF2800000u | (static_cast<u32>((shift / 16) & 3) << 21) | (static_cast<u32>(imm16) << 5) | (rd & 31);
}
u32 EncodeBlr(u8 rn) { return 0xD63F0000u | (static_cast<u32>(rn & 31) << 5); }
u32 EncodeMovReg(u8 rd, u8 rm) { return 0xAA0003E0u | (static_cast<u32>(rm & 31) << 16) | (rd & 31); }
u32 EncodeRet() { return 0xD65F03C0u; }
u32 EncodeStpPre(u8 rt1, u8 rt2, s32 imm_bytes) {
    const u32 imm7 = static_cast<u32>((imm_bytes / 8) & 0x7F);
    return 0xA9800000u | (imm7 << 15) | (static_cast<u32>(rt2 & 31) << 10) | (31u << 5) | (rt1 & 31);
}
u32 EncodeLdpPost(u8 rt1, u8 rt2, s32 imm_bytes) {
    const u32 imm7 = static_cast<u32>((imm_bytes / 8) & 0x7F);
    return 0xA8C00000u | (imm7 << 15) | (static_cast<u32>(rt2 & 31) << 10) | (31u << 5) | (rt1 & 31);
}
u32 EncodeAddSpImm(u8 rd, u16 imm12) {
    return 0x91000000u | (static_cast<u32>(imm12 & 0xFFFu) << 10) | (31u << 5) | (rd & 31);
}

void EmitLoadImm64(std::vector<u32>& code, u8 rd, u64 value) {
    code.push_back(EncodeMovz(rd, static_cast<u16>(value & 0xFFFFu), 0));
    code.push_back(EncodeMovk(rd, static_cast<u16>((value >> 16) & 0xFFFFu), 16));
    code.push_back(EncodeMovk(rd, static_cast<u16>((value >> 32) & 0xFFFFu), 32));
    code.push_back(EncodeMovk(rd, static_cast<u16>((value >> 48) & 0xFFFFu), 48));
}

} // namespace

DualMappedJitRegion::~DualMappedJitRegion() { Release(); }

bool DualMappedJitRegion::Allocate(std::size_t requested_bytes, std::string* err) {
    Release();
    const std::size_t aligned = AlignUp(requested_bytes, kIosPageSize);
    if (aligned == 0) {
        if (err) *err = "Zero JIT allocation size";
        return false;
    }

#if defined(__APPLE__)
    vm_address_t rx_addr = 0;
    if (vm_allocate(mach_task_self(), &rx_addr, aligned, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) {
        if (err) *err = "vm_allocate failed";
        return false;
    }
    if (vm_protect(mach_task_self(), rx_addr, aligned, FALSE, VM_PROT_READ | VM_PROT_EXECUTE) != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (err) *err = "vm_protect RX failed (JIT/CS_DEBUGGED required)";
        return false;
    }
    vm_address_t rw_addr = 0;
    vm_prot_t cur_prot = 0, max_prot = 0;
    if (vm_remap(mach_task_self(), &rw_addr, aligned, 0, VM_FLAGS_ANYWHERE | VM_FLAGS_RETURN_DATA_ADDR,
                 mach_task_self(), rx_addr, FALSE, &cur_prot, &max_prot, VM_INHERIT_DEFAULT) != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (err) *err = "vm_remap failed";
        return false;
    }
    if (vm_protect(mach_task_self(), rw_addr, aligned, FALSE, VM_PROT_READ | VM_PROT_WRITE) != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rw_addr, aligned);
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (err) *err = "vm_protect RW failed";
        return false;
    }
    rw_base_ = reinterpret_cast<u8*>(rw_addr);
    rx_base_ = reinterpret_cast<const u8*>(rx_addr);
    size_ = aligned;
    dual_mapped_ = true;
    return true;
#else
    void* p = mmap(nullptr, aligned, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        p = mmap(nullptr, aligned, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (p == MAP_FAILED) {
        if (err) *err = "mmap failed";
        return false;
    }
    rw_base_ = static_cast<u8*>(p);
    rx_base_ = static_cast<const u8*>(p);
    size_ = aligned;
    dual_mapped_ = false;
    return true;
#endif
}

void DualMappedJitRegion::Release() {
    if (!IsValid()) return;
#if defined(__APPLE__)
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(rw_base_), size_);
    if (dual_mapped_) {
        vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(rx_base_), size_);
    }
#else
    munmap(rw_base_, size_);
#endif
    rw_base_ = nullptr;
    rx_base_ = nullptr;
    size_ = 0;
    dual_mapped_ = false;
}

void DualMappedJitRegion::FlushInstructionCache(std::size_t offset, std::size_t size) const {
    if (!IsValid() || offset + size > size_) return;
#if defined(__APPLE__)
    sys_icache_invalidate(const_cast<u8*>(rx_base_ + offset), size);
#elif defined(__GNUC__) || defined(__clang__)
    char* begin = reinterpret_cast<char*>(const_cast<u8*>(rx_base_ + offset));
    __builtin___clear_cache(begin, begin + size);
#endif
}

bool Arm64Rewriter::RewriteTextInPlace(
    u8* rw_base,
    std::size_t text_offset,
    std::size_t text_size,
    std::size_t trampoline_offset,
    std::size_t trampoline_capacity,
    const NceTrampolineTargets& targets,
    RewriteStats& out_stats,
    std::string* err) {
    if (!rw_base || (text_size % 4) != 0) {
        if (err) *err = "Invalid text buffer or unaligned size";
        return false;
    }

    out_stats = RewriteStats{};
    std::size_t cursor = 0;

    auto emit = [&](const std::vector<u32>& stub, std::size_t& out_off) -> bool {
        const std::size_t bytes = stub.size() * sizeof(u32);
        if (cursor + bytes > trampoline_capacity) {
            if (err) *err = "Branch-island trampoline exhausted";
            return false;
        }
        out_off = trampoline_offset + cursor;
        std::memcpy(rw_base + out_off, stub.data(), bytes);
        cursor += bytes;
        return true;
    };

    for (std::size_t off = 0; off < text_size; off += 4) {
        const std::size_t insn_off = text_offset + off;
        u32 insn = 0;
        std::memcpy(&insn, rw_base + insn_off, sizeof(u32));
        ++out_stats.scanned;

        if ((insn & kSvcMask) == kSvcMatch) {
            const u16 svc_id = static_cast<u16>((insn >> 5) & 0xFFFFu);
            std::vector<u32> stub = {
                EncodeStpPre(29, 30, -16),
                EncodeStpPre(6, 7, -16),
                EncodeStpPre(4, 5, -16),
                EncodeStpPre(2, 3, -16),
                EncodeStpPre(0, 1, -16),
                EncodeMovz(0, svc_id, 0),
                EncodeAddSpImm(1, 0),
            };
            EmitLoadImm64(stub, 16, targets.svc_dispatch_fn);
            stub.push_back(EncodeBlr(16));
            stub.push_back(EncodeLdpPost(0, 1, 16));
            stub.push_back(EncodeLdpPost(2, 3, 16));
            stub.push_back(EncodeLdpPost(4, 5, 16));
            stub.push_back(EncodeLdpPost(6, 7, 16));
            stub.push_back(EncodeLdpPost(29, 30, 16));
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit(stub, stub_off)) return false;
            const u32 bl = EncodeBl(static_cast<s64>(stub_off) - static_cast<s64>(insn_off));
            std::memcpy(rw_base + insn_off, &bl, sizeof(u32));
            ++out_stats.svc_patched;
        } else if ((insn & kMrsRegMask) == kMrsTpidrroEl0) {
            const u8 rt = static_cast<u8>(insn & 31);
            std::vector<u32> stub;
            stub.push_back(EncodeStpPre(29, 30, -16));
            if (rt != 0) stub.push_back(EncodeStpPre(0, 1, -16));
            EmitLoadImm64(stub, 16, targets.tls_read_fn);
            stub.push_back(EncodeBlr(16));
            if (rt != 0 && rt != 31) stub.push_back(EncodeMovReg(rt, 0));
            if (rt != 0) stub.push_back(EncodeLdpPost(0, 1, 16));
            stub.push_back(EncodeLdpPost(29, 30, 16));
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit(stub, stub_off)) return false;
            const u32 bl = EncodeBl(static_cast<s64>(stub_off) - static_cast<s64>(insn_off));
            std::memcpy(rw_base + insn_off, &bl, sizeof(u32));
            ++out_stats.tpidrro_patched;
        } else if ((insn & kMrsRegMask) == kMrsCntfrqEl0) {
            const u8 rt = static_cast<u8>(insn & 31);
            std::vector<u32> stub;
            EmitLoadImm64(stub, rt, kSwitchTimerHz);
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit(stub, stub_off)) return false;
            const u32 bl = EncodeBl(static_cast<s64>(stub_off) - static_cast<s64>(insn_off));
            std::memcpy(rw_base + insn_off, &bl, sizeof(u32));
            ++out_stats.cntfrq_patched;
        } else if ((insn & kMrsRegMask) == kMrsCntpctEl0) {
            const u8 rt = static_cast<u8>(insn & 31);
            std::vector<u32> stub;
            stub.push_back(EncodeStpPre(29, 30, -16));
            if (rt != 0) stub.push_back(EncodeStpPre(0, 1, -16));
            EmitLoadImm64(stub, 16, targets.timer_cntpct_fn);
            stub.push_back(EncodeBlr(16));
            if (rt != 0 && rt != 31) stub.push_back(EncodeMovReg(rt, 0));
            if (rt != 0) stub.push_back(EncodeLdpPost(0, 1, 16));
            stub.push_back(EncodeLdpPost(29, 30, 16));
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit(stub, stub_off)) return false;
            const u32 bl = EncodeBl(static_cast<s64>(stub_off) - static_cast<s64>(insn_off));
            std::memcpy(rw_base + insn_off, &bl, sizeof(u32));
            ++out_stats.cntpct_patched;
        }
    }

    out_stats.trampoline_bytes_used = cursor;
    return true;
}

} // namespace switch_nce
