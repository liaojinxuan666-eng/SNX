#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk13_kosmic_renderer.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>

using namespace switch_nce;

namespace {

u32 MakeDmaHeader(u32 mode, u32 count, u32 method) {
    return ((mode & 0x7u) << 29) | ((count & 0x1FFFu) << 16) | (method & 0x1FFFu);
}

u32 FloatToBits(float f) {
    u32 bits = 0;
    std::memcpy(&bits, &f, sizeof(u32));
    return bits;
}

void TestArm64RewriterHotpath() {
    DualMappedJitRegion jit;
    std::string err;
    assert(jit.Allocate(kIosPageSize * 2, &err));

    const std::vector<u32> guest_code = {
        0xD53BD060u, // MRS X0, TPIDRRO_EL0
        0xD53BE001u, // MRS X1, CNTFRQ_EL0
        0xD53BE022u, // MRS X2, CNTPCT_EL0
        0xD4000421u, // SVC #0x21 (SendSyncRequest)
        0xD65F03C0u, // RET
    };
    std::memcpy(jit.RwBase(), guest_code.data(), guest_code.size() * sizeof(u32));

    NceTrampolineTargets targets{0x100001000ULL, 0x100002000ULL, 0x100003000ULL};
    RewriteStats stats{};
    assert(Arm64Rewriter::RewriteTextInPlace(
        jit.RwBase(), 0, guest_code.size() * sizeof(u32),
        kIosPageSize, kIosPageSize, targets, stats, &err));

    assert(stats.scanned == 5);
    assert(stats.tpidrro_patched == 1);
    assert(stats.cntfrq_patched == 1);
    assert(stats.cntpct_patched == 1);
    assert(stats.svc_patched == 1);
    std::cout << "[PASS] TestArm64RewriterHotpath (trampolines=" << stats.trampoline_bytes_used << "B)\n";
}

void TestVk13KosmicPipelineAndCache() {
    Vk13KosmicRenderer renderer;
    Vk13RendererConfig cfg{};
    cfg.icd_dylib_path = "Frameworks/libvulkan_kosmickrisp.dylib";
    cfg.width = 1280;
    cfg.height = 720;
    cfg.enable_dynamic_rendering = true;

    std::string err;
    assert(renderer.Initialize(cfg, &err));

    // Register dummy SPIR-V words for VS/FS offsets
    renderer.RegisterSpirvShader(0x1000, {0x07230203u, 0x00010500u});
    renderer.RegisterSpirvShader(0x2000, {0x07230203u, 0x00010500u});

    // Build Maxwell GPFIFO pushbuffer issuing Clear + 2 draws (tests pipeline cache MISS -> HIT)
    std::vector<u32> pb = {
        MakeDmaHeader(1, 4, 0x0360), FloatToBits(0.05f), FloatToBits(0.1f), FloatToBits(0.2f), FloatToBits(1.0f),
        MakeDmaHeader(4, 0x3C, 0x0674), // ClearBuffers
        MakeDmaHeader(3, 1, 0x0800), 0x1000u,
        MakeDmaHeader(3, 1, 0x0840), 0x2000u,
        MakeDmaHeader(4, 4, 0x0586), // Triangles
        MakeDmaHeader(1, 2, 0x035D), 0u, 3u,
        MakeDmaHeader(4, 0, 0x0585), // Draw 1 (pipeline cache MISS)
        MakeDmaHeader(1, 2, 0x035D), 3u, 6u,
        MakeDmaHeader(4, 0, 0x0585), // Draw 2 (pipeline cache HIT)
    };

    const u64 gpu_va = 0x200000000ULL;
    renderer.MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pb.data()), pb.size() * sizeof(u32));

    GpfifoEntryFfi entry{gpu_va, static_cast<u32>(pb.size()), 0};
    assert(renderer.SubmitGpfifo(&entry, 1));
    assert(renderer.ClearCalls() == 1);
    assert(renderer.DrawCalls() == 2);
    assert(renderer.CachedPipelines() == 1); // Second draw hit the cached pipeline

    std::cout << "[PASS] TestVk13KosmicPipelineAndCache (draws=" << renderer.DrawCalls()
              << ", cached_pipelines=" << renderer.CachedPipelines() << ")\n";
    for (const auto& line : renderer.FrameTrace()) {
        std::cout << "  " << line << "\n";
    }
}

} // namespace

int main() {
    TestArm64RewriterHotpath();
    TestVk13KosmicPipelineAndCache();
    std::cout << "All SwitchNCE-KosmicKrisp hotpath tests passed!\n";
    return 0;
}
