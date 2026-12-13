#include "switch_nce/nce_demo.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace switch_nce {

std::vector<u32> NceDemo::BuildArm64SelfTestCode() {
    // AAPCS64 guest routine: void nce_self_test(NceDemoMailbox* x0)
    // Exercises in-place rewriting of tpidrro_el0, cntfrq_el0, cntpct_el0, svc #0x29, svc #0x0B.
    return {
        0xA9BF7BFDu, // stp x29, x30, [sp, #-16]!
        0xA9BF53F3u, // stp x19, x20, [sp, #-16]!
        0xAA0003F4u, // mov x20, x0
        0xD53BD062u, // mrs x2, tpidrro_el0
        0xF9000282u, // str x2, [x20, #0]
        0xD53BE003u, // mrs x3, cntfrq_el0
        0xF9000683u, // str x3, [x20, #8]
        0xD53BE024u, // mrs x4, cntpct_el0
        0xF9000A84u, // str x4, [x20, #16]
        0xD2800000u, // movz x0, #0
        0xD28000C1u, // movz x1, #6          (InfoType::TotalMemorySize)
        0xD4000521u, // svc #0x29            (svcGetInfo)
        0xF9000E81u, // str x1, [x20, #24]
        0xD2884800u, // movz x0, #0x4240     (sleep ~17us)
        0xD4000161u, // svc #0x0B            (svcSleepThread)
        0xD28B0665u, // movz x5, #0x5833
        0xF2AA69C5u, // movk x5, #0x534E, lsl #16  ("SNX3")
        0xF9001285u, // str x5, [x20, #32]
        0xA8C153F3u, // ldp x19, x20, [sp], #16
        0xA8C17BFDu, // ldp x29, x30, [sp], #16
        0xD65F03C0u, // ret
    };
}

namespace {

inline void FillRect(u8* dst, u32 w, u32 h, int x0, int y0, int rw, int rh, u8 r, u8 g, u8 b) {
    const int x_start = std::max(0, x0);
    const int y_start = std::max(0, y0);
    const int x_end   = std::min(static_cast<int>(w), x0 + rw);
    const int y_end   = std::min(static_cast<int>(h), y0 + rh);
    for (int y = y_start; y < y_end; ++y) {
        u8* row = dst + (static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x_start)) * 4u;
        for (int x = x_start; x < x_end; ++x) {
            row[0] = r;
            row[1] = g;
            row[2] = b;
            row[3] = 255;
            row += 4;
        }
    }
}

} // namespace

void NceDemo::RenderFramebuffer(u8* rgba_dst, u32 width, u32 height,
                                u64 hid_buttons, NceDemoState& state) {
    if (!rgba_dst || width == 0 || height == 0) return;

    // Switch HID button bitmasks (matches VirtualControllerView)
    constexpr u64 kBtnA     = 1ULL << 0;
    constexpr u64 kBtnB     = 1ULL << 1;
    constexpr u64 kBtnX     = 1ULL << 2;
    constexpr u64 kBtnY     = 1ULL << 3;
    constexpr u64 kBtnL     = 1ULL << 6;
    constexpr u64 kBtnR     = 1ULL << 7;
    constexpr u64 kBtnLeft  = 1ULL << 12;
    constexpr u64 kBtnUp    = 1ULL << 13;
    constexpr u64 kBtnRight = 1ULL << 14;
    constexpr u64 kBtnDown  = 1ULL << 15;

    const float speed = (hid_buttons & (kBtnL | kBtnR)) ? 14.0f : 7.0f;
    if (hid_buttons & kBtnLeft)  state.cursor_x -= speed;
    if (hid_buttons & kBtnRight) state.cursor_x += speed;
    if (hid_buttons & kBtnUp)    state.cursor_y -= speed;
    if (hid_buttons & kBtnDown)  state.cursor_y += speed;
    state.cursor_x = std::clamp(state.cursor_x, 40.0f, static_cast<float>(width) - 40.0f);
    state.cursor_y = std::clamp(state.cursor_y, 40.0f, static_cast<float>(height) - 40.0f);

    const u32 t = state.frame_index++;
    const u8 pulse = static_cast<u8>(28 + 18 * std::sin(static_cast<float>(t) * 0.05f));

    // Fast animated 16:9 Switch-style dark grid background (4px-aligned scanline loop)
    for (u32 y = 0; y < height; ++y) {
        u8* row = rgba_dst + static_cast<std::size_t>(y) * width * 4u;
        const bool hgrid = ((y + t) & 63u) < 2u;
        const u8 bg_r = static_cast<u8>(14 + (y * 18) / height);
        const u8 bg_g = static_cast<u8>(18 + ((y * 26) / height));
        const u8 bg_b = static_cast<u8>(34 + pulse);
        for (u32 x = 0; x < width; ++x) {
            const bool vgrid = ((x + (t >> 1)) & 63u) < 2u;
            if (hgrid || vgrid) {
                row[0] = 36;
                row[1] = 52;
                row[2] = 88;
                row[3] = 255;
            } else {
                row[0] = bg_r;
                row[1] = bg_g;
                row[2] = bg_b;
                row[3] = 255;
            }
            row += 4;
        }
    }

    // Top banner bar: green if ARM64 NCE JIT self-test verified, amber otherwise
    if (state.nce_verified) {
        FillRect(rgba_dst, width, height, 0, 0, static_cast<int>(width), 14, 34, 211, 126);
    } else {
        FillRect(rgba_dst, width, height, 0, 0, static_cast<int>(width), 14, 245, 158, 11);
    }

    // Joy-Con inspired side accent bars (Neon Blue left, Neon Red right)
    FillRect(rgba_dst, width, height, 0, 14, 16, static_cast<int>(height) - 14, 0, 195, 227);
    FillRect(rgba_dst, width, height, static_cast<int>(width) - 16, 14, 16, static_cast<int>(height) - 14, 255, 69, 84);

    // Interactive cursor block reacting to A/B/X/Y
    u8 cr = 240, cg = 246, cb = 255;
    if (hid_buttons & kBtnA) { cr = 255; cg = 75;  cb = 85;  }
    else if (hid_buttons & kBtnB) { cr = 255; cg = 204; cb = 0;   }
    else if (hid_buttons & kBtnX) { cr = 52;  cg = 199; cb = 89;  }
    else if (hid_buttons & kBtnY) { cr = 10;  cg = 132; cb = 255; }

    const int cx = static_cast<int>(state.cursor_x);
    const int cy = static_cast<int>(state.cursor_y);
    FillRect(rgba_dst, width, height, cx - 38, cy - 38, 76, 76, 255, 255, 255);
    FillRect(rgba_dst, width, height, cx - 32, cy - 32, 64, 64, cr, cg, cb);

    // Bottom 6-pad indicator strip (L, R, A, B, X, Y)
    const u64 masks[6] = {kBtnL, kBtnR, kBtnA, kBtnB, kBtnX, kBtnY};
    for (int i = 0; i < 6; ++i) {
        const bool down = (hid_buttons & masks[i]) != 0;
        FillRect(rgba_dst, width, height,
                 static_cast<int>(width) / 2 - 190 + i * 64,
                 static_cast<int>(height) - 56, 48, 28,
                 down ? 52 : 44, down ? 211 : 50, down ? 153 : 68);
    }
}

} // namespace switch_nce
