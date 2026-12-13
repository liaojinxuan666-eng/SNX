#pragma once

#include "switch_nce/types.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace switch_nce {

// Host callback targets invoked by generated ARM64 branch-island trampolines.
struct NceTrampolineTargets {
    u64 svc_dispatch_fn    = 0; // void (*)(u32 svc_id, u64* regs_x0_x7)
    u64 tls_read_fn        = 0; // u64  (*)(void) -> guest TPIDRRO_EL0
    u64 timer_cntpct_fn    = 0; // u64  (*)(void) -> scaled 19.2MHz counter
};

enum class PatchKind {
    SvcToTrampoline,
    MrsTpidrroToTrampoline,
    MrsCntfrqToImmediate,
    MrsCntpctToTrampoline,
};

struct PatchRecord {
    std::size_t code_offset = 0;
    u32 original_insn = 0;
    u32 patched_insn  = 0;
    PatchKind kind    = PatchKind::SvcToTrampoline;
    u32 detail        = 0; // svc_id or target register Rt
};

struct RewriteStats {
    std::size_t instructions_scanned = 0;
    std::size_t svc_patched          = 0;
    std::size_t tpidrro_patched      = 0;
    std::size_t cntfrq_patched       = 0;
    std::size_t cntpct_patched       = 0;
    std::size_t trampoline_bytes_used = 0;
    std::vector<PatchRecord> records;
};

class Arm64Rewriter {
public:
    // Bit-accurate AArch64 instruction matchers.
    static bool IsSvc(u32 insn, u16& out_imm16);
    static bool IsMrsTpidrroEl0(u32 insn, u8& out_rt);
    static bool IsMrsCntfrqEl0(u32 insn, u8& out_rt);
    static bool IsMrsCntpctEl0(u32 insn, u8& out_rt);

    // AArch64 encoders.
    static u32 EncodeBl(s64 byte_offset);
    static u32 EncodeBrk(u16 imm16);
    static u32 EncodeMovz(u8 rd, u16 imm16, u8 shift_bits);
    static u32 EncodeMovk(u8 rd, u16 imm16, u8 shift_bits);
    static u32 EncodeRet();
    static u32 EncodeNop();

    // Scans [.text] in-place inside rw_base and emits branch-island stubs inside
    // [trampoline_offset, trampoline_offset + trampoline_capacity).
    static bool RewriteTextInPlace(
        u8* rw_base,
        std::size_t text_offset,
        std::size_t text_size,
        std::size_t trampoline_offset,
        std::size_t trampoline_capacity,
        const NceTrampolineTargets& targets,
        RewriteStats& out_stats,
        std::string* error_out = nullptr);
};

} // namespace switch_nce
