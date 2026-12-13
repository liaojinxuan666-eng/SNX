#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk13_kosmic_renderer.hpp"
#include "switch_nce/vk/maxwell_to_vk.hpp"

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
        0xD4000421u, // SVC #0x21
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

void TestEdenVulkan13Subsystems() {
    // 1. Verify Maxwell->Vk topology translation (including Apple/KosmicKrisp quad rewrite flag)
    assert(vk::TranslateTopology(0x0004).vk_primitive_topology == 3);
    assert(!vk::TranslateTopology(0x0004).needs_index_rewrite);
    assert(vk::TranslateTopology(0x0007).needs_index_rewrite); // Quads -> Triangles

    // 2. Initialize Vk13KosmicRenderer with 1 MiB test staging ring
    Vk13KosmicRenderer renderer;
    Vk13RendererConfig cfg{};
    cfg.icd_dylib_path = "Frameworks/libvulkan_kosmickrisp.dylib";
    cfg.width = 1280;
    cfg.height = 720;
    cfg.staging_ring_bytes = 1024 * 1024;
    cfg.enable_dynamic_rendering = true;

    std::string err;
    assert(renderer.Initialize(cfg, &err));

    // 3. Verify tick-reclaimed StagingBufferPool
    const u32 uniform_data[4] = {1, 2, 3, 4};
    auto slice = renderer.UploadStaging(uniform_data, sizeof(uniform_data), 256);
    assert(slice.mapped != nullptr);
    assert(slice.tick == 1);
    assert(renderer.StagingPool().UsedBytes() == 256);

    // 4. Submit Maxwell GPFIFO with Clear + Cull/Depth state + 2 batched draws inside ONE Dynamic Rendering pass
    std::vector<u32> pb = {
        MakeDmaHeader(1, 4, 0x0360), FloatToBits(0.05f), FloatToBits(0.1f), FloatToBits(0.2f), FloatToBits(1.0f),
        MakeDmaHeader(4, 0x3C, 0x0674), // ClearBuffers -> starts Dynamic Rendering pass #1
        MakeDmaHeader(3, 1, 0x0646), 1u,      // CullEnable = true
        MakeDmaHeader(3, 1, 0x0648), 0x0405u, // CullFace = Back
        MakeDmaHeader(3, 1, 0x04B3), 1u,      // DepthTestEnable = true
        MakeDmaHeader(3, 1, 0x04C3), 0x0201u, // DepthFunc = Less
        MakeDmaHeader(3, 1, 0x0800), 0x1000u, // VS
        MakeDmaHeader(3, 1, 0x0840), 0x2000u, // FS
        MakeDmaHeader(4, 4, 0x0586),          // Triangles
        MakeDmaHeader(1, 2, 0x035D), 0u, 3u,
        MakeDmaHeader(4, 0, 0x0585),          // Draw #1 (flushes dirty dynamic states, pipe MISS)
        MakeDmaHeader(1, 2, 0x035D), 3u, 6u,
        MakeDmaHeader(4, 0, 0x0585),          // Draw #2 (0 dirty state calls! pipe HIT! same RenderPass!)
    };

    const u64 gpu_va = 0x200000000ULL;
    renderer.MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pb.data()), pb.size() * sizeof(u32));

    GpfifoEntryFfi entry{gpu_va, static_cast<u32>(pb.size()), 0};
    assert(renderer.SubmitGpfifo(&entry, 1));

    // Verify Eden-style optimizations:
    assert(renderer.ClearCalls() == 1);
    assert(renderer.DrawCalls() == 2);
    assert(renderer.CachedPipelines() == 1);     // Second draw hit pipeline cache
    assert(renderer.RenderPassBegins() == 1);    // Both draws batched into 1 Dynamic Rendering pass!
    assert(renderer.DynamicStateEmissions() == 5); // Viewport, Scissor, Topology, Cull, Depth emitted once, NOT twice!

    // Simulate GPU retiring tick 1 -> StagingBufferPool reclaims all 256 bytes cleanly
    renderer.Semaphore().SignalGpuTick(1);
    assert(renderer.StagingPool().ReclaimCompleted() == 256);
    assert(renderer.StagingPool().UsedBytes() == 0);

    std::cout << "[PASS] TestEdenVulkan13Subsystems (passes=" << renderer.RenderPassBegins()
              << ", draws=" << renderer.DrawCalls()
              << ", dyn_states=" << renderer.DynamicStateEmissions()
              << ", cached_pipes=" << renderer.CachedPipelines() << ")\n";
    for (const auto& line : renderer.FrameTrace()) {
        std::cout << "  " << line << "\n";
    }
}

} // namespace

int main() {
    TestArm64RewriterHotpath();
    TestEdenVulkan13Subsystems();
    std::cout << "All SwitchNCE-KosmicKrisp Eden-Vulkan1.3 tests passed!\n";
    return 0;
}
