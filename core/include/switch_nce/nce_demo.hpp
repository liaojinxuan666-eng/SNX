#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <cstddef>
#include <vector>

namespace switch_nce {

struct NceDemoMailbox {
    u64 tls_ptr = 0;
    u64 cntfrq = 0;
    u64 cntpct = 0;
    u64 total_mem_bytes = 0;
    u64 magic = 0; // Expected: 0x534E5833 ("SNX3")
};

struct NceDemoState {
    float cursor_x = 640.0f;
    float cursor_y = 360.0f;
    u32 frame_index = 0;
    bool nce_verified = false;
    NceDemoMailbox mailbox{};
};

class NceDemo {
public:
    static constexpr u64 kExpectedMagic = 0x534E5833ULL;

    // Builds an ARM64 guest binary exercising tpidrro_el0, cntfrq_el0, cntpct_el0,
    // svc #0x29 (GetInfo TotalMemorySize), and svc #0x0B (SleepThread).
    static std::vector<u32> BuildArm64SelfTestCode();

    // Renders a 1280x720 RGBA8 interactive framebuffer reacting to live HID buttons.
    static void RenderFramebuffer(u8* rgba_dst, u32 width, u32 height,
                                  u64 hid_buttons, NceDemoState& state);
};

} // namespace switch_nce
