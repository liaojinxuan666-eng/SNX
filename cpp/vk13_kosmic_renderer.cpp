#include "switch_nce/vk13_kosmic_renderer.hpp"
#include "switch_nce/vk/maxwell_to_vk.hpp"

#include <cstring>
#include <sstream>

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
#define VK_USE_PLATFORM_METAL_EXT
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#endif

namespace switch_nce {

namespace {

// Maxwell 3D (class 0xB197) method offsets
constexpr u32 kMethodClearColorR     = 0x0360;
constexpr u32 kMethodClearColorG     = 0x0361;
constexpr u32 kMethodClearColorB     = 0x0362;
constexpr u32 kMethodClearColorA     = 0x0363;
constexpr u32 kMethodClearBuffers    = 0x0674;
constexpr u32 kMethodDrawVertexFirst = 0x035D;
constexpr u32 kMethodDrawVertexCount = 0x035E;
constexpr u32 kMethodDepthTestEnable = 0x04B3;
constexpr u32 kMethodDepthFunc       = 0x04C3;
constexpr u32 kMethodCullEnable      = 0x0646;
constexpr u32 kMethodCullFace        = 0x0648;
constexpr u32 kMethodVertexEndGl     = 0x0585;
constexpr u32 kMethodVertexBeginGl   = 0x0586;
constexpr u32 kMethodShaderProgram0  = 0x0800; // Vertex shader
constexpr u32 kMethodShaderProgram4  = 0x0840; // Fragment shader

float BitsToFloat(u32 bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(float));
    return v;
}

} // namespace

Vk13KosmicRenderer::Vk13KosmicRenderer()
    : scheduler_(semaphore_),
      staging_pool_(std::make_unique<vk::StagingBufferPool>(semaphore_, 16 * 1024 * 1024)) {}

Vk13KosmicRenderer::~Vk13KosmicRenderer() {
    Shutdown();
}

bool Vk13KosmicRenderer::Initialize(const Vk13RendererConfig& cfg, std::string* err) {
    Shutdown();
    config_ = cfg;
    staging_pool_ = std::make_unique<vk::StagingBufferPool>(semaphore_, cfg.staging_ring_bytes);

    auto& st = state_tracker_.State();
    st.viewport_w = static_cast<float>(cfg.width);
    st.viewport_h = static_cast<float>(cfg.height);
    st.scissor_w  = cfg.width;
    st.scissor_h  = cfg.height;
    state_tracker_.InvalidateAll();

#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    icd_handle_ = dlopen(cfg.icd_dylib_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!icd_handle_) {
        if (err) *err = std::string("dlopen KosmicKrisp ICD failed: ") + dlerror();
        return false;
    }
    auto get_iproc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(icd_handle_, "vk_icdGetInstanceProcAddr"));
    if (!get_iproc) {
        get_iproc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            dlsym(icd_handle_, "vkGetInstanceProcAddr"));
    }
    if (!get_iproc) {
        if (err) *err = "vk_icdGetInstanceProcAddr missing from KosmicKrisp";
        Shutdown();
        return false;
    }

    auto vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(
        get_iproc(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!vkCreateInstance) {
        if (err) *err = "vkCreateInstance missing";
        Shutdown();
        return false;
    }

    const char* inst_exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_EXT_METAL_SURFACE_EXTENSION_NAME,
    };
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "SwitchNCE-KosmicKrisp";
    app.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = inst_exts;

    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
        if (err) *err = "vkCreateInstance(Vulkan 1.3) failed";
        Shutdown();
        return false;
    }
#else
    (void)err;
#endif

    initialized_ = true;
    std::ostringstream oss;
    oss << "[Vk1.3/KosmicKrisp] init icd=" << (cfg.icd_dylib_path.empty() ? "<headless>" : cfg.icd_dylib_path)
        << " " << cfg.width << "x" << cfg.height
        << " staging=" << (staging_pool_->Capacity() / (1024 * 1024)) << "MiB";
    scheduler_.AppendTrace(oss.str());
    return true;
}

void Vk13KosmicRenderer::Shutdown() {
#if defined(SWITCH_NCE_WITH_VULKAN_HEADERS)
    if (icd_handle_) {
        dlclose(icd_handle_);
        icd_handle_ = nullptr;
    }
#endif
    initialized_ = false;
}

void Vk13KosmicRenderer::RegisterSpirvShader(u32 maxwell_offset, std::vector<u32> spirv_words) {
    spirv_shaders_[maxwell_offset] = std::move(spirv_words);
}

void Vk13KosmicRenderer::MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size) {
    mappings_.push_back({gpu_va, host_ptr, size});
}

vk::StagingSlice Vk13KosmicRenderer::UploadStaging(const void* data, std::size_t bytes, std::size_t alignment) {
    auto slice = staging_pool_->Request(bytes, alignment);
    if (slice.mapped && data && bytes > 0) {
        std::memcpy(slice.mapped, data, bytes);
    }
    return slice;
}

const u8* Vk13KosmicRenderer::ResolveGpuVa(u64 gpu_va, std::size_t bytes) const {
    for (const auto& m : mappings_) {
        if (gpu_va >= m.gpu_va && (gpu_va + bytes) <= (m.gpu_va + m.size)) {
            return m.host_ptr + (gpu_va - m.gpu_va);
        }
    }
    return nullptr;
}

void Vk13KosmicRenderer::FlushDirtyDynamicState() {
    const auto& st = state_tracker_.State();
    if (state_tracker_.ExchangeDirty(vk::dirty::kViewport)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("[vkCmdSetViewportWithCount]");
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kScissor)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace("[vkCmdSetScissorWithCount]");
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kPrimitiveTopology)) {
        ++dynamic_state_emissions_;
        scheduler_.AppendTrace(std::string("[vkCmdSetPrimitiveTopology] ") + vk::TopologyName(st.vk_topology));
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kCullMode)) {
        ++dynamic_state_emissions_;
        const u32 vk_cull = vk::TranslateCullMode(st.cull_enable, st.maxwell_cull_face);
        scheduler_.AppendTrace("[vkCmdSetCullMode] mode=" + std::to_string(vk_cull));
    }
    if (state_tracker_.ExchangeDirty(vk::dirty::kDepthTest)) {
        ++dynamic_state_emissions_;
        const u32 vk_op = vk::TranslateCompareOp(st.maxwell_depth_func);
        scheduler_.AppendTrace("[vkCmdSetDepthTestEnable+CompareOp] enable=" +
                               std::to_string(st.depth_test_enable ? 1 : 0) +
                               " op=" + std::to_string(vk_op));
    }
}

void Vk13KosmicRenderer::RecordClear() {
    ++clear_calls_;
    scheduler_.RequestRenderpass(config_.width, config_.height, true, clear_color_.data());
}

void Vk13KosmicRenderer::RecordDraw() {
    ++draw_calls_;
    // Reuse active Dynamic Rendering pass if already open (TBDR tile batching!)
    scheduler_.RequestRenderpass(config_.width, config_.height, false, nullptr);
    FlushDirtyDynamicState();

    const auto& st = state_tracker_.State();
    const PipelineKey key{st.vs_offset, st.fs_offset, st.vk_topology};
    auto it = pipeline_cache_.find(key);
    const bool hit = (it != pipeline_cache_.end());
    if (!hit) {
        pipeline_cache_.emplace(key, static_cast<u64>(pipeline_cache_.size() + 1));
    }

    std::ostringstream oss;
    oss << "[vkCmdDraw] pipe=" << (hit ? "HIT" : "MISS(build)")
        << " vs=0x" << std::hex << key.vs_offset
        << " fs=0x" << key.fs_offset << std::dec
        << " first=" << vertex_first_
        << " count=" << vertex_count_;
    scheduler_.AppendTrace(oss.str());
}

void Vk13KosmicRenderer::ExecuteMaxwellMethod(u32 method, u32 arg) {
    auto& st = state_tracker_.State();
    switch (method) {
        case kMethodClearColorR: clear_color_[0] = BitsToFloat(arg); break;
        case kMethodClearColorG: clear_color_[1] = BitsToFloat(arg); break;
        case kMethodClearColorB: clear_color_[2] = BitsToFloat(arg); break;
        case kMethodClearColorA: clear_color_[3] = BitsToFloat(arg); break;
        case kMethodClearBuffers: RecordClear(); break;

        case kMethodShaderProgram0:
            if (st.vs_offset != arg) {
                st.vs_offset = arg;
                state_tracker_.MarkDirty(vk::dirty::kShaders);
            }
            break;
        case kMethodShaderProgram4:
            if (st.fs_offset != arg) {
                st.fs_offset = arg;
                state_tracker_.MarkDirty(vk::dirty::kShaders);
            }
            break;

        case kMethodCullEnable:
            st.cull_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodCullFace:
            st.maxwell_cull_face = arg;
            state_tracker_.MarkDirty(vk::dirty::kCullMode);
            break;
        case kMethodDepthTestEnable:
            st.depth_test_enable = (arg != 0);
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;
        case kMethodDepthFunc:
            st.maxwell_depth_func = arg;
            state_tracker_.MarkDirty(vk::dirty::kDepthTest);
            break;

        case kMethodVertexBeginGl: {
            const auto topo = vk::TranslateTopology(arg & 0xFFFFu);
            if (st.vk_topology != topo.vk_primitive_topology) {
                st.vk_topology = topo.vk_primitive_topology;
                state_tracker_.MarkDirty(vk::dirty::kPrimitiveTopology);
            }
            break;
        }
        case kMethodDrawVertexFirst: vertex_first_ = arg; break;
        case kMethodDrawVertexCount: vertex_count_ = arg; break;
        case kMethodVertexEndGl:     RecordDraw(); break;
        default: break;
    }
}

bool Vk13KosmicRenderer::SubmitGpfifo(const GpfifoEntryFfi* entries, std::size_t count) {
    if (!initialized_ || !entries) return false;

    scheduler_.RequestOutsideRenderPass();
    scheduler_.AppendTrace("[vkCmdPipelineBarrier2:UNDEFINED->COLOR_ATTACHMENT_OPTIMAL]");

    for (std::size_t e = 0; e < count; ++e) {
        const std::size_t bytes = static_cast<std::size_t>(entries[e].word_count) * sizeof(u32);
        const u8* raw = ResolveGpuVa(entries[e].gpu_va, bytes);
        if (!raw) return false;

        std::size_t i = 0;
        while (i < entries[e].word_count) {
            u32 hdr = 0;
            std::memcpy(&hdr, raw + i * sizeof(u32), sizeof(u32));
            ++i;

            const u32 mode   = (hdr >> 29) & 0x7u;
            const u32 cnt    = (hdr >> 16) & 0x1FFFu;
            const u32 method = hdr & 0x1FFFu;

            if (mode == 4) {
                ExecuteMaxwellMethod(method, cnt);
                continue;
            }
            if (i + cnt > entries[e].word_count) return false;

            u32 cur = method;
            for (u32 k = 0; k < cnt; ++k) {
                u32 arg = 0;
                std::memcpy(&arg, raw + (i + k) * sizeof(u32), sizeof(u32));
                ExecuteMaxwellMethod(cur, arg);
                if (mode == 1) ++cur;
                else if (mode == 5 && k == 0) ++cur;
            }
            i += cnt;
        }
    }

    scheduler_.Flush(false);
    scheduler_.AppendTrace("[vkQueuePresentKHR]");
    return true;
}

} // namespace switch_nce
