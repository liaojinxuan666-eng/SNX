#pragma once

#include "switch_nce/types.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace switch_nce {

enum class GraphicsApi {
    Vulkan13,
    Metal,
};

struct ClearColorCommand {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    u32 render_target_index = 0;
};

struct DrawArraysCommand {
    u32 topology = 4; // Triangles
    u32 vertex_first = 0;
    u32 vertex_count = 0;
    u32 instance_count = 1;
};

struct ShaderBindCommand {
    u32 stage = 0;      // 0: Vertex, 1: Fragment, 2: Compute
    u64 gpu_va = 0;     // Maxwell SASS shader GPU virtual address
    u32 offset = 0;
};

struct FramePresentInfo {
    u32 width = 1280;
    u32 height = 720;
    u64 framebuffer_gpu_va = 0;
};

// Clean graphics abstraction layer:
// Plug your existing Vulkan 1.3 (VK_KHR_dynamic_rendering) or Metal renderer here.
class IGpuBackend {
public:
    virtual ~IGpuBackend() = default;

    virtual GraphicsApi Api() const = 0;
    virtual bool Initialize(void* native_layer_or_surface, u32 width, u32 height) = 0;
    virtual void BeginFrame() = 0;
    virtual void CmdClearColor(const ClearColorCommand& cmd) = 0;
    virtual void CmdBindShader(const ShaderBindCommand& cmd) = 0;
    virtual void CmdDrawArrays(const DrawArraysCommand& cmd) = 0;
    virtual void EndFrameAndPresent(const FramePresentInfo& present) = 0;
};

// Concrete adapter that supports both Vulkan 1.3 and direct Metal hook callbacks.
class Vk13MetalBridge : public IGpuBackend {
public:
    explicit Vk13MetalBridge(GraphicsApi api = GraphicsApi::Vulkan13);

    GraphicsApi Api() const override { return api_; }
    bool Initialize(void* native_layer_or_surface, u32 width, u32 height) override;
    void BeginFrame() override;
    void CmdClearColor(const ClearColorCommand& cmd) override;
    void CmdBindShader(const ShaderBindCommand& cmd) override;
    void CmdDrawArrays(const DrawArraysCommand& cmd) override;
    void EndFrameAndPresent(const FramePresentInfo& present) override;

    // Diagnostics / recorded draw stream for verification or external replay.
    std::size_t SubmittedDraws() const { return submitted_draws_; }
    std::size_t SubmittedClears() const { return submitted_clears_; }
    std::size_t SubmittedShaderBinds() const { return submitted_shader_binds_; }
    const std::vector<std::string>& CommandTrace() const { return command_trace_; }

private:
    GraphicsApi api_;
    void* native_surface_ = nullptr;
    u32 width_ = 1280;
    u32 height_ = 720;
    bool initialized_ = false;
    std::size_t submitted_draws_ = 0;
    std::size_t submitted_clears_ = 0;
    std::size_t submitted_shader_binds_ = 0;
    std::vector<std::string> command_trace_;
};

} // namespace switch_nce
