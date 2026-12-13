#include "switch_nce/vk/maxwell_to_vk.hpp"

namespace switch_nce::vk {

TranslatedTopology TranslateTopology(u32 maxwell_topology) {
    // Vulkan VkPrimitiveTopology numeric values:
    // 0=POINT_LIST, 1=LINE_LIST, 2=LINE_STRIP, 3=TRIANGLE_LIST,
    // 4=TRIANGLE_STRIP, 5=TRIANGLE_FAN, 6=LINE_LIST_ADJ, 8=TRIANGLE_LIST_ADJ, 10=PATCH_LIST
    switch (static_cast<MaxwellPrimitiveTopology>(maxwell_topology)) {
        case MaxwellPrimitiveTopology::Points:             return {0, false};
        case MaxwellPrimitiveTopology::Lines:              return {1, false};
        case MaxwellPrimitiveTopology::LineLoop:           return {2, true};  // Rewrite closing vertex
        case MaxwellPrimitiveTopology::LineStrip:          return {2, false};
        case MaxwellPrimitiveTopology::Triangles:          return {3, false};
        case MaxwellPrimitiveTopology::TriangleStrip:      return {4, false};
        case MaxwellPrimitiveTopology::TriangleFan:        return {3, true};  // Apple/Metal lacks native fan
        case MaxwellPrimitiveTopology::Quads:              return {3, true};  // Expand quads -> triangles
        case MaxwellPrimitiveTopology::LinesAdjacency:     return {6, false};
        case MaxwellPrimitiveTopology::TrianglesAdjacency: return {8, false};
        case MaxwellPrimitiveTopology::Patches:            return {10, false};
        default:                                           return {3, false};
    }
}

u32 TranslateCullMode(bool cull_enable, u32 maxwell_cull_face) {
    if (!cull_enable) return 0; // VK_CULL_MODE_NONE
    switch (static_cast<MaxwellCullFace>(maxwell_cull_face)) {
        case MaxwellCullFace::Front:        return 1; // VK_CULL_MODE_FRONT_BIT
        case MaxwellCullFace::Back:         return 2; // VK_CULL_MODE_BACK_BIT
        case MaxwellCullFace::FrontAndBack: return 3; // VK_CULL_MODE_FRONT_AND_BACK
        default:                            return 0;
    }
}

u32 TranslateCompareOp(u32 maxwell_compare_op) {
    // VkCompareOp: 0=NEVER, 1=LESS, 2=EQUAL, 3=LESS_OR_EQUAL, 4=GREATER, 5=NOT_EQUAL, 6=GREATER_OR_EQUAL, 7=ALWAYS
    switch (static_cast<MaxwellCompareOp>(maxwell_compare_op)) {
        case MaxwellCompareOp::Never:          return 0;
        case MaxwellCompareOp::Less:           return 1;
        case MaxwellCompareOp::Equal:          return 2;
        case MaxwellCompareOp::LessOrEqual:    return 3;
        case MaxwellCompareOp::Greater:        return 4;
        case MaxwellCompareOp::NotEqual:       return 5;
        case MaxwellCompareOp::GreaterOrEqual: return 6;
        case MaxwellCompareOp::Always:         return 7;
        default:                               return 7;
    }
}

const char* TopologyName(u32 vk_topology) {
    switch (vk_topology) {
        case 0:  return "POINT_LIST";
        case 1:  return "LINE_LIST";
        case 2:  return "LINE_STRIP";
        case 3:  return "TRIANGLE_LIST";
        case 4:  return "TRIANGLE_STRIP";
        case 6:  return "LINE_LIST_ADJ";
        case 8:  return "TRIANGLE_LIST_ADJ";
        case 10: return "PATCH_LIST";
        default: return "UNKNOWN";
    }
}

} // namespace switch_nce::vk
