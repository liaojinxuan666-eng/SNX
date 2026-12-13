#include "switch_nce/gpu_backend.hpp"

#include <sstream>

namespace switch_nce {

Vk13MetalBridge::Vk13MetalBridge(GraphicsApi api) : api_(api) {}

bool Vk13MetalBridge::Initialize(void* native_layer_or_surface, u32 width, u32 height) {
    native_surface_ = native_layer_or_surface;
    width_ = width;
    height_ = height;
    initialized_ = true;

    std::ostringstream oss;
    oss << "[Init] api=" << (api_ == GraphicsApi::Vulkan13 ? "Vulkan1.3(DynamicRendering)" : "Metal")
        << " size=" << width_ << "x" << height_;
    command_trace_.push_back(oss.str());
    return true;
}

void Vk13MetalBridge::BeginFrame() {
    // Hook point:
    // - Vulkan 1.3: vkAcquireNextImageKHR -> vkBeginCommandBuffer -> vkCmdBeginRendering
    // - Metal: [CAMetalLayer nextDrawable] -> [MTLCommandQueue commandBuffer] -> renderCommandEncoderWithDescriptor
    command_trace_.push_back("[BeginFrame]");
}

void Vk13MetalBridge::CmdClearColor(const ClearColorCommand& cmd) {
    ++submitted_clears_;
    std::ostringstream oss;
    oss << "[ClearColor] rgba=(" << cmd.r << "," << cmd.g << "," << cmd.b << "," << cmd.a << ")";
    command_trace_.push_back(oss.str());
}

void Vk13MetalBridge::CmdBindShader(const ShaderBindCommand& cmd) {
    ++submitted_shader_binds_;
    std::ostringstream oss;
    oss << "[BindShader] stage=" << cmd.stage << " offset=0x" << std::hex << cmd.offset;
    command_trace_.push_back(oss.str());
}

void Vk13MetalBridge::CmdDrawArrays(const DrawArraysCommand& cmd) {
    ++submitted_draws_;
    std::ostringstream oss;
    oss << "[DrawArrays] topo=" << cmd.topology
        << " first=" << cmd.vertex_first
        << " count=" << cmd.vertex_count
        << " instances=" << cmd.instance_count;
    command_trace_.push_back(oss.str());
}

void Vk13MetalBridge::EndFrameAndPresent(const FramePresentInfo& present) {
    // Hook point:
    // - Vulkan 1.3: vkCmdEndRendering -> vkEndCommandBuffer -> vkQueueSubmit2 -> vkQueuePresentKHR
    // - Metal: [encoder endEncoding] -> [cmdBuf presentDrawable:drawable] -> [cmdBuf commit]
    std::ostringstream oss;
    oss << "[Present] " << present.width << "x" << present.height;
    command_trace_.push_back(oss.str());
}

} // namespace switch_nce
