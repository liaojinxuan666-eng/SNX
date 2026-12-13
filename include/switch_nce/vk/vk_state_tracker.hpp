#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <array>

namespace switch_nce::vk {

// Modeled after Eden/Yuzu's StateTracker (renderer_vulkan/vk_state_tracker.h).
// Tracks dirty 64-bit flags for Maxwell 3D dynamic state so only changed Vulkan 1.3
// Extended Dynamic State calls (vkCmdSetViewportWithCount, vkCmdSetCullMode, etc.) are emitted.
namespace dirty {
constexpr u64 kNone              = 0;
constexpr u64 kViewport          = 1ULL << 0;
constexpr u64 kScissor           = 1ULL << 1;
constexpr u64 kPrimitiveTopology = 1ULL << 2;
constexpr u64 kCullMode          = 1ULL << 3;
constexpr u64 kDepthTest         = 1ULL << 4;
constexpr u64 kBlendConstants    = 1ULL << 5;
constexpr u64 kShaders           = 1ULL << 6;
constexpr u64 kVertexBuffers     = 1ULL << 7;
constexpr u64 kAllDynamic        = kViewport | kScissor | kPrimitiveTopology | kCullMode |
                                   kDepthTest | kBlendConstants | kShaders | kVertexBuffers;
} // namespace dirty

struct DynamicGraphicsState {
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_w = 1280.0f;
    float viewport_h = 720.0f;
    float min_depth  = 0.0f;
    float max_depth  = 1.0f;

    s32 scissor_x = 0;
    s32 scissor_y = 0;
    u32 scissor_w = 1280;
    u32 scissor_h = 720;

    u32 vk_topology = 3; // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    bool cull_enable = false;
    u32 maxwell_cull_face = 0x0405; // Back
    bool depth_test_enable = false;
    bool depth_write_enable = false;
    u32 maxwell_depth_func = 0x0201; // Less

    std::array<float, 4> blend_constants{0.0f, 0.0f, 0.0f, 1.0f};
    u32 vs_offset = 0;
    u32 fs_offset = 0;
};

class StateTracker {
public:
    void InvalidateAll() noexcept { dirty_flags_ = dirty::kAllDynamic; }

    void MarkDirty(u64 flag) noexcept { dirty_flags_ |= flag; }

    bool ExchangeDirty(u64 flag) noexcept {
        const bool was_dirty = (dirty_flags_ & flag) != 0;
        dirty_flags_ &= ~flag;
        return was_dirty;
    }

    u64 DirtyFlags() const noexcept { return dirty_flags_; }
    DynamicGraphicsState& State() noexcept { return state_; }
    const DynamicGraphicsState& State() const noexcept { return state_; }

private:
    u64 dirty_flags_ = dirty::kAllDynamic;
    DynamicGraphicsState state_{};
};

} // namespace switch_nce::vk
