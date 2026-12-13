#include "switch_nce/guest_thread.hpp"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/nce_demo.hpp"
#include "switch_nce/vk_renderer.hpp"
#include "switch_nce/vk/maxwell_to_vk.hpp"
#include "switch_nce/vk/shader_recompiler_bridge.hpp"
#include "switch_nce/vk/vk_buffer_cache.hpp"
#include "switch_nce/vk/vk_texture_cache.hpp"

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

void TestArm64NceAndGuestThread() {
    DualMappedJitRegion jit;
    std::string err;
    assert(jit.Allocate(kIosPageSize * 2, &err));

    const std::vector<u32> guest_code = {
        0xD53BD060u, 0xD53BE001u, 0xD53BE022u, 0xD4000421u, 0xD65F03C0u,
    };
    std::memcpy(jit.RwBase(), guest_code.data(), guest_code.size() * sizeof(u32));

    NceTrampolineTargets targets{0x100001000ULL, 0x100002000ULL, 0x100003000ULL};
    RewriteStats stats{};
    assert(Arm64Rewriter::RewriteTextInPlace(
        jit.RwBase(), 0, guest_code.size() * sizeof(u32),
        kIosPageSize, kIosPageSize, targets, stats, &err));
    assert(stats.svc_patched == 1);

    GuestThread gt;
    bool attached = false;
    GuestLaunchConfig cfg{};
    cfg.entry_rx_addr = jit.RxBase();
    cfg.stack_bytes = 64 * 1024;
    cfg.on_thread_attach = [&]() { attached = true; };
    assert(gt.Start(cfg, &err));
    gt.StopAndJoin();
    assert(attached && (gt.GuestStackTop() & 0xFULL) == 0);
    std::cout << "[PASS] TestArm64NceAndGuestThread\n";
}

void TestVulkanPresentAndFallback() {
    VulkanRenderer r;
    VulkanRendererConfig cfg{};
    cfg.icd_dylib_path = "Frameworks/libvulkan_kosmickrisp.dylib";
    cfg.staging_ring_bytes = 1024 * 1024;
    assert(r.Initialize(cfg));

    std::vector<u32> pb = {
        MakeDmaHeader(1, 4, 0x0360), FloatToBits(0.1f), FloatToBits(0.2f), FloatToBits(0.3f), FloatToBits(1.0f),
        MakeDmaHeader(4, 0x3C, 0x0674),
        MakeDmaHeader(3, 1, 0x0800), 0x1000u,
        MakeDmaHeader(3, 1, 0x0840), 0x2000u,
        MakeDmaHeader(4, 4, 0x0586),
        MakeDmaHeader(1, 2, 0x035D), 0u, 3u,
        MakeDmaHeader(4, 0, 0x0585),
    };
    const u64 gpu_va = 0x200000000ULL;
    r.MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pb.data()), pb.size() * sizeof(u32));
    GpfifoEntryFfi e{gpu_va, static_cast<u32>(pb.size()), 0};
    assert(r.SubmitGpfifo(&e, 1));
    assert(r.PresentFrame());
    assert(r.PresentedFrames() == 1);
    std::cout << "[PASS] TestVulkanPresentAndFallback\n";
}

void TestMilestone2CachesAndShaders() {
    // 1. BufferCache dirty tracking + Jetsam LRU eviction
    vk::BufferCache buf_cache(1024); // 1KB test budget
    std::vector<u8> vbo1(768, 0xAA);
    std::vector<u8> vbo2(768, 0xBB);
    auto& e1 = buf_cache.ObtainBuffer(0x10000, vbo1.data(), vbo1.size(), 10);
    assert(e1.shadow_data[0] == 0xAA);
    buf_cache.ObtainBuffer(0x20000, vbo2.data(), vbo2.size(), 80);
    assert(buf_cache.ResidentBytes() == 1536);

    // Mark vbo2 dirty and verify re-sync
    vbo2[0] = 0xCC;
    assert(buf_cache.MarkRangeDirty(0x20000, 16) == 1);
    auto& e2 = buf_cache.ObtainBuffer(0x20000, vbo2.data(), vbo2.size(), 90);
    assert(e2.shadow_data[0] == 0xCC);

    // Run GC at tick 100 -> evicts old vbo1 (tick 10), keeps hot vbo2 (tick 90)
    assert(buf_cache.RunGarbageCollector(100, 60) == 768);
    assert(buf_cache.EntryCount() == 1);
    assert(buf_cache.ResidentBytes() == 768);

    // 2. TextureCache Tegra X1 Block-Linear GOB deswizzle + cache
    vk::TextureCache tex_cache(4096);
    std::vector<u8> swizzled(512, 0);
    // Place pixel (0,0) = 0x11223344 at GOB offset 0
    swizzled[0] = 0x44; swizzled[1] = 0x33; swizzled[2] = 0x22; swizzled[3] = 0x11;
    vk::TextureKey tk{0x50000, 16, 8, 4, 1};
    auto& tex = tex_cache.ObtainTexture(tk, swizzled.data(), swizzled.size(), 1);
    assert(tex.linear_pixels.size() == 16 * 8 * 4);
    assert(tex.linear_pixels[0] == 0x44 && tex.linear_pixels[3] == 0x11);

    // 3. MaxwellShaderCache persistent disk cache round-trip
    vk::MaxwellShaderCache sc1;
    const u8 dummy_sass[16] = {0x01, 0x02, 0x03, 0x04, 0x55, 0x66, 0x77, 0x88};
    const auto& compiled = sc1.TranslateOrLookup(vk::ShaderStage::Vertex, dummy_sass, sizeof(dummy_sass));
    assert(compiled.spirv_words[0] == 0x07230203u);
    assert(sc1.SaveToDisk("/tmp/snx_test_cache.snxsc"));

    vk::MaxwellShaderCache sc2;
    assert(sc2.LoadFromDisk("/tmp/snx_test_cache.snxsc"));
    assert(sc2.CachedCount() == 1);
    const auto& loaded = sc2.TranslateOrLookup(vk::ShaderStage::Vertex, dummy_sass, sizeof(dummy_sass));
    assert(loaded.from_disk_cache);

    std::cout << "[PASS] TestMilestone2CachesAndShaders (BufferCache GC + BlockLinear GOB + SNXSC01 disk cache)\n";
}


void TestMilestone3Arm64NceDemoAndFramebuffer() {
    using namespace switch_nce;

    // 1. Verify LR-preserving B/B branch island rewriting on NceDemo self-test payload
    const auto code = NceDemo::BuildArm64SelfTestCode();
    DualMappedJitRegion jit;
    std::string err;
    assert(jit.Allocate(64 * 1024, &err));
    std::memcpy(jit.RwBase(), code.data(), code.size() * sizeof(u32));

    NceTrampolineTargets targets{0x11110000ULL, 0x22220000ULL, 0x33330000ULL};
    RewriteStats stats{};
    assert(Arm64Rewriter::RewriteTextInPlace(
        jit.RwBase(), 0, code.size() * sizeof(u32), 16 * 1024, 32 * 1024, targets, stats, &err));
    assert(stats.svc_patched == 2);
    assert(stats.tpidrro_patched == 1);
    assert(stats.cntfrq_patched == 1);
    assert(stats.cntpct_patched == 1);

    // Check that patched instructions use unconditional B (top 6 bits = 000101 -> 0x14000000), preserving LR
    u32 patched_tpidr = 0;
    std::memcpy(&patched_tpidr, jit.RwBase() + 3 * sizeof(u32), sizeof(u32));
    assert((patched_tpidr & 0xFC000000u) == 0x14000000u);

    // 2. Verify interactive 720p framebuffer generation + VulkanRenderer PresentFramebuffer + TrimMemory
    std::vector<u8> fb(1280 * 720 * 4, 0);
    NceDemoState demo{};
    demo.nce_verified = true;
    NceDemo::RenderFramebuffer(fb.data(), 1280, 720, (1ULL << 0) | (1ULL << 14), demo);
    assert(demo.cursor_x > 640.0f);
    assert(fb[1] == 211 && fb[3] == 255); // Green verified top bar

    VulkanRenderer vr;
    VulkanRendererConfig cfg{};
    cfg.icd_dylib_path = "libvulkan_kosmickrisp.dylib";
    assert(vr.Initialize(cfg, &err));
    assert(vr.PresentFramebuffer(fb.data(), 1280, 720));
    assert(vr.PresentedFrames() == 1);
    vr.TrimMemory();
    vr.Shutdown();

    std::cout << "[PASS] TestMilestone3Arm64NceDemoAndFramebuffer (LR-safe B/B rewrite + 720p Blit + TrimMemory)\n";
}

} // namespace

int main() {
    TestArm64NceAndGuestThread();
    TestVulkanPresentAndFallback();
    TestMilestone2CachesAndShaders();
    TestMilestone3Arm64NceDemoAndFramebuffer();
    std::cout << "All SNX Milestone 3 tests passed!\n";
    return 0;
}
