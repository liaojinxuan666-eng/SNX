#include "switch_nce/arm64_rewriter.hpp"

#include <cstring>

namespace switch_nce {

namespace {

constexpr u32 kSvcMask        = 0xFFE0001Fu;
constexpr u32 kSvcMatch       = 0xD4000001u;
constexpr u32 kMrsRegMask     = 0xFFFFFFE0u;
constexpr u32 kMrsTpidrroEl0  = 0xD53BD060u;
constexpr u32 kMrsCntfrqEl0   = 0xD53BE000u;
constexpr u32 kMrsCntpctEl0   = 0xD53BE020u;

// Emit a 64-bit immediate into Xd using 4 instructions (MOVZ + 3x MOVK).
void EmitLoadImm64(std::vector<u32>& code, u8 rd, u64 value) {
    code.push_back(Arm64Rewriter::EncodeMovz(rd, static_cast<u16>(value & 0xFFFFu), 0));
    code.push_back(Arm64Rewriter::EncodeMovk(rd, static_cast<u16>((value >> 16) & 0xFFFFu), 16));
    code.push_back(Arm64Rewriter::EncodeMovk(rd, static_cast<u16>((value >> 32) & 0xFFFFu), 32));
    code.push_back(Arm64Rewriter::EncodeMovk(rd, static_cast<u16>((value >> 48) & 0xFFFFu), 48));
}

// BLR Xn: 1101 0110 0011 1111 0000 00 [Rn: 9..5] 00000
u32 EncodeBlr(u8 rn) {
    return 0xD63F0000u | (static_cast<u32>(rn & 0x1Fu) << 5);
}

// MOV Xd, Xm (ORR Xd, XZR, Xm): 1010 1010 000 [Rm: 20..16] 000000 11111 [Rd: 4..0]
u32 EncodeMovReg(u8 rd, u8 rm) {
    return 0xAA0003E0u | (static_cast<u32>(rm & 0x1Fu) << 16) | (rd & 0x1Fu);
}

// STP Xt1, Xt2, [SP, #imm7*8]! (pre-indexed)
u32 EncodeStpPre(u8 rt1, u8 rt2, s32 imm_bytes) {
    const u32 imm7 = static_cast<u32>((imm_bytes / 8) & 0x7F);
    return 0xA9800000u | (imm7 << 15) | (static_cast<u32>(rt2 & 0x1Fu) << 10) | (31u << 5) | (rt1 & 0x1Fu);
}

// LDP Xt1, Xt2, [SP], #imm7*8 (post-indexed)
u32 EncodeLdpPost(u8 rt1, u8 rt2, s32 imm_bytes) {
    const u32 imm7 = static_cast<u32>((imm_bytes / 8) & 0x7F);
    return 0xA8C00000u | (imm7 << 15) | (static_cast<u32>(rt2 & 0x1Fu) << 10) | (31u << 5) | (rt1 & 0x1Fu);
}

// ADD Xd, SP, #imm12
u32 EncodeAddSpImm(u8 rd, u16 imm12) {
    return 0x91000000u | (static_cast<u32>(imm12 & 0xFFFu) << 10) | (31u << 5) | (rd & 0x1Fu);
}

} // namespace

bool Arm64Rewriter::IsSvc(u32 insn, u16& out_imm16) {
    if ((insn & kSvcMask) == kSvcMatch) {
        out_imm16 = static_cast<u16>((insn >> 5) & 0xFFFFu);
        return true;
    }
    return false;
}

bool Arm64Rewriter::IsMrsTpidrroEl0(u32 insn, u8& out_rt) {
    if ((insn & kMrsRegMask) == kMrsTpidrroEl0) {
        out_rt = static_cast<u8>(insn & 0x1Fu);
        return true;
    }
    return false;
}

bool Arm64Rewriter::IsMrsCntfrqEl0(u32 insn, u8& out_rt) {
    if ((insn & kMrsRegMask) == kMrsCntfrqEl0) {
        out_rt = static_cast<u8>(insn & 0x1Fu);
        return true;
    }
    return false;
}

bool Arm64Rewriter::IsMrsCntpctEl0(u32 insn, u8& out_rt) {
    if ((insn & kMrsRegMask) == kMrsCntpctEl0) {
        out_rt = static_cast<u8>(insn & 0x1Fu);
        return true;
    }
    return false;
}

u32 Arm64Rewriter::EncodeBl(s64 byte_offset) {
    const u32 imm26 = static_cast<u32>((byte_offset >> 2) & 0x03FFFFFF);
    return 0x94000000u | imm26;
}

u32 Arm64Rewriter::EncodeBrk(u16 imm16) {
    return 0xD4200000u | (static_cast<u32>(imm16) << 5);
}

u32 Arm64Rewriter::EncodeMovz(u8 rd, u16 imm16, u8 shift_bits) {
    const u32 hw = static_cast<u32>((shift_bits / 16) & 0x3u);
    return 0xD2800000u | (hw << 21) | (static_cast<u32>(imm16) << 5) | (rd & 0x1Fu);
}

u32 Arm64Rewriter::EncodeMovk(u8 rd, u16 imm16, u8 shift_bits) {
    const u32 hw = static_cast<u32>((shift_bits / 16) & 0x3u);
    return 0xF2800000u | (hw << 21) | (static_cast<u32>(imm16) << 5) | (rd & 0x1Fu);
}

u32 Arm64Rewriter::EncodeRet() { return 0xD65F03C0u; }
u32 Arm64Rewriter::EncodeNop() { return 0xD503201Fu; }

bool Arm64Rewriter::RewriteTextInPlace(
    u8* rw_base,
    std::size_t text_offset,
    std::size_t text_size,
    std::size_t trampoline_offset,
    std::size_t trampoline_capacity,
    const NceTrampolineTargets& targets,
    RewriteStats& out_stats,
    std::string* error_out) {
    if (!rw_base || (text_size % 4) != 0) {
        if (error_out) *error_out = "Invalid text buffer or unaligned size";
        return false;
    }

    out_stats = RewriteStats{};
    std::size_t tramp_cursor = 0;

    auto emit_trampoline = [&](const std::vector<u32>& stub, std::size_t& out_stub_offset) -> bool {
        const std::size_t bytes = stub.size() * sizeof(u32);
        if (tramp_cursor + bytes > trampoline_capacity) {
            if (error_out) *error_out = "Branch-island trampoline region exhausted";
            return false;
        }
        out_stub_offset = trampoline_offset + tramp_cursor;
        std::memcpy(rw_base + out_stub_offset, stub.data(), bytes);
        tramp_cursor += bytes;
        return true;
    };

    for (std::size_t off = 0; off < text_size; off += 4) {
        const std::size_t insn_offset = text_offset + off;
        u32 insn = 0;
        std::memcpy(&insn, rw_base + insn_offset, sizeof(u32));
        ++out_stats.instructions_scanned;

        u16 svc_id = 0;
        u8 rt = 0;

        if (IsSvc(insn, svc_id)) {
            // Build fast-path SVC trampoline:
            // Saves X29/X30 + X0..X7 onto stack, calls svc_dispatch_fn(svc_id, &regs[0]),
            // restores updated X0..X7 + X29/X30, and returns to guest.
            std::vector<u32> stub;
            stub.push_back(EncodeStpPre(29, 30, -16));
            stub.push_back(EncodeStpPre(6, 7, -16));
            stub.push_back(EncodeStpPre(4, 5, -16));
            stub.push_back(EncodeStpPre(2, 3, -16));
            stub.push_back(EncodeStpPre(0, 1, -16));
            stub.push_back(EncodeMovz(0, svc_id, 0));      // X0 = svc_id
            stub.push_back(EncodeAddSpImm(1, 0));          // X1 = &saved_x0_x7
            EmitLoadImm64(stub, 16, targets.svc_dispatch_fn);
            stub.push_back(EncodeBlr(16));
            stub.push_back(EncodeLdpPost(0, 1, 16));
            stub.push_back(EncodeLdpPost(2, 3, 16));
            stub.push_back(EncodeLdpPost(4, 5, 16));
            stub.push_back(EncodeLdpPost(6, 7, 16));
            stub.push_back(EncodeLdpPost(29, 30, 16));
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit_trampoline(stub, stub_off)) return false;

            const s64 delta = static_cast<s64>(stub_off) - static_cast<s64>(insn_offset);
            const u32 patched = EncodeBl(delta);
            std::memcpy(rw_base + insn_offset, &patched, sizeof(u32));

            ++out_stats.svc_patched;
            out_stats.records.push_back({insn_offset, insn, patched, PatchKind::SvcToTrampoline, svc_id});
        } else if (IsMrsTpidrroEl0(insn, rt)) {
            // Rewrite `MRS Xt, TPIDRRO_EL0` -> BL <tls_stub> which calls tls_read_fn() and moves X0 -> Xt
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
            if (!emit_trampoline(stub, stub_off)) return false;

            const s64 delta = static_cast<s64>(stub_off) - static_cast<s64>(insn_offset);
            const u32 patched = EncodeBl(delta);
            std::memcpy(rw_base + insn_offset, &patched, sizeof(u32));

            ++out_stats.tpidrro_patched;
            out_stats.records.push_back({insn_offset, insn, patched, PatchKind::MrsTpidrroToTrampoline, rt});
        } else if (IsMrsCntfrqEl0(insn, rt)) {
            // Tegra X1 timer frequency is 19.2 MHz (0x0124F800) vs Apple Silicon 24 MHz.
            std::vector<u32> stub;
            EmitLoadImm64(stub, rt, kSwitchTimerHz);
            stub.push_back(EncodeRet());

            std::size_t stub_off = 0;
            if (!emit_trampoline(stub, stub_off)) return false;

            const s64 delta = static_cast<s64>(stub_off) - static_cast<s64>(insn_offset);
            const u32 patched = EncodeBl(delta);
            std::memcpy(rw_base + insn_offset, &patched, sizeof(u32));

            ++out_stats.cntfrq_patched;
            out_stats.records.push_back({insn_offset, insn, patched, PatchKind::MrsCntfrqToImmediate, rt});
        } else if (IsMrsCntpctEl0(insn, rt)) {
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
            if (!emit_trampoline(stub, stub_off)) return false;

            const s64 delta = static_cast<s64>(stub_off) - static_cast<s64>(insn_offset);
            const u32 patched = EncodeBl(delta);
            std::memcpy(rw_base + insn_offset, &patched, sizeof(u32));

            ++out_stats.cntpct_patched;
            out_stats.records.push_back({insn_offset, insn, patched, PatchKind::MrsCntpctToTrampoline, rt});
        }
    }

    out_stats.trampoline_bytes_used = tramp_cursor;
    return true;
}

} // namespace switch_nce
