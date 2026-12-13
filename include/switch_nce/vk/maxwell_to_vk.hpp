#pragma once

#include "switch_nce/nce_runtime.hpp"

namespace switch_nce::vk {

// Eden/Yuzu-style Maxwell 3D (class 0xB197) -> Vulkan 1.3 enum translation tables.
// Uses numeric Vk enum values directly so headers compile with or without <vulkan/vulkan.h>.

enum class MaxwellPrimitiveTopology : u32 {
    Points                 = 0x0000,
    Lines                  = 0x0001,
    LineLoop               = 0x0002,
    LineStrip              = 0x0003,
    Triangles              = 0x0004,
    TriangleStrip          = 0x0005,
    TriangleFan            = 0x0006,
    Quads                  = 0x0007,
    LinesAdjacency         = 0x000A,
    TrianglesAdjacency     = 0x000C,
    Patches                = 0x000E,
};

enum class MaxwellCullFace : u32 {
    Front          = 0x0404,
    Back           = 0x0405,
    FrontAndBack   = 0x0408,
};

enum class MaxwellCompareOp : u32 {
    Never          = 0x0200,
    Less           = 0x0201,
    Equal          = 0x0202,
    LessOrEqual    = 0x0203,
    Greater        = 0x0204,
    NotEqual       = 0x0205,
    GreaterOrEqual = 0x0206,
    Always         = 0x0207,
};

struct TranslatedTopology {
    u32 vk_primitive_topology = 3; // VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    bool needs_index_rewrite  = false; // e.g. Quads / LineLoop on Apple GPU / KosmicKrisp
};

TranslatedTopology TranslateTopology(u32 maxwell_topology);
u32 TranslateCullMode(bool cull_enable, u32 maxwell_cull_face);
u32 TranslateCompareOp(u32 maxwell_compare_op);
const char* TopologyName(u32 vk_topology);

} // namespace switch_nce::vk
