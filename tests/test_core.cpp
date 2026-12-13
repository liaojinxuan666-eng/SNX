#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk_renderer.hpp"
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

void TestArm64NceRewriter() {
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
    assert(stats.svc_patched == 1);
    assert(stats.tpidrro_patched == 1);
    std::cout << "[PASS] TestArm64NceRewriter\n";
}

void TestVulkanCompatibilityAndFallback() {
    // Case A: EDS1 enabled (e.g. full Vulkan 1.3 ICD) -> 1 pipeline shared across cull-mode changes
    {
        VulkanRenderer r;
        VulkanRendererConfig cfg{};
        cfg.icd_dylib_path = "Frameworks/libvulkan_kosmickrisp.dylib";
        cfg.staging_ring_bytes = 1024 * 1024;
        cfg.prefer_dynamic_rendering = true;
        cfg.prefer_extended_dynamic_state = true;
        assert(r.Initialize(cfg));
        assert(r.Caps().icd_vendor == vk::IcdVendor::KosmicKrisp);
        assert(r.Caps().rewrite_quads_and_fans);

        std::vector<u32> pb = {
            MakeDmaHeader(1, 4, 0x0360), FloatToBits(0.1f), FloatToBits(0.2f), FloatToBits(0.3f), FloatToBits(1.0f),
            MakeDmaHeader(4, 0x3C, 0x0674),
            MakeDmaHeader(3, 1, 0x0646), 1u,
            MakeDmaHeader(3, 1, 0x0648), 0x0405u, // Back
            MakeDmaHeader(3, 1, 0x0800), 0x1000u,
            MakeDmaHeader(3, 1, 0x0840), 0x2000u,
            MakeDmaHeader(4, 4, 0x0586),
            MakeDmaHeader(1, 2, 0x035D), 0u, 3u,
            MakeDmaHeader(4, 0, 0x0585), // Draw 1
            MakeDmaHeader(3, 1, 0x0648), 0x0404u, // Switch cull face -> Front
            MakeDmaHeader(4, 0, 0x0585), // Draw 2 (still hits same pipeline with EDS1!)
        };
        const u64 gpu_va = 0x200000000ULL;
        r.MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pb.data()), pb.size() * sizeof(u32));
        GpfifoEntryFfi e{gpu_va, static_cast<u32>(pb.size()), 0};
        assert(r.SubmitGpfifo(&e, 1));
        assert(r.CachedPipelines() == 1);
        assert(r.RenderPassBegins() == 1);
    }

    // Case B: EDS1 unavailable fallback -> cull-mode change bakes a 2nd pipeline safely (Eden fallback!)
    {
        VulkanRenderer r;
        VulkanRendererConfig cfg{};
        cfg.icd_dylib_path = "Frameworks/libMoltenVK.dylib";
        cfg.staging_ring_bytes = 1024 * 1024;
        cfg.prefer_dynamic_rendering = false;
        cfg.prefer_extended_dynamic_state = false;
        assert(r.Initialize(cfg));
        assert(r.Caps().icd_vendor == vk::IcdVendor::MoltenVK);
        assert(!r.Caps().has_extended_dynamic_state);

        std::vector<u32> pb = {
            MakeDmaHeader(3, 1, 0x0646), 1u,
            MakeDmaHeader(3, 1, 0x0648), 0x0405u, // Back
            MakeDmaHeader(3, 1, 0x0800), 0x1000u,
            MakeDmaHeader(3, 1, 0x0840), 0x2000u,
            MakeDmaHeader(4, 4, 0x0586),
            MakeDmaHeader(1, 2, 0x035D), 0u, 3u,
            MakeDmaHeader(4, 0, 0x0585), // Draw 1 -> pipeline 1
            MakeDmaHeader(3, 1, 0x0648), 0x0404u, // Front
            MakeDmaHeader(4, 0, 0x0585), // Draw 2 -> pipeline 2 (baked state fallback!)
        };
        const u64 gpu_va = 0x300000000ULL;
        r.MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pb.data()), pb.size() * sizeof(u32));
        GpfifoEntryFfi e{gpu_va, static_cast<u32>(pb.size()), 0};
        assert(r.SubmitGpfifo(&e, 1));
        assert(r.CachedPipelines() == 2);
    }

    std::cout << "[PASS] TestVulkanCompatibilityAndFallback (EDS1 + baked-pipeline fallback verified)\n";
}

} // namespace

int main() {
    TestArm64NceRewriter();
    TestVulkanCompatibilityAndFallback();
    std::cout << "All SwitchNCE iOS core tests passed!\n";
    return 0;
}
