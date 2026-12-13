#include "switch_nce/arm64_rewriter.hpp"
#include "switch_nce/gpu_backend.hpp"
#include "switch_nce/hle_kernel.hpp"
#include "switch_nce/nso_loader.hpp"
#include "switch_nce/nvdrv_frontend.hpp"

#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>

using namespace switch_nce;

namespace {

// Helper to build a valid Tegra X1 DMA pushbuffer header.
u32 MakeDmaHeader(u32 mode, u32 count, u32 method) {
    return ((mode & 0x7u) << 29) | ((count & 0x1FFFu) << 16) | (method & 0x1FFFu);
}

u32 FloatToBits(float f) {
    u32 bits = 0;
    std::memcpy(&bits, &f, sizeof(u32));
    return bits;
}

void TestNsoLoadAndArm64Rewrite() {
    // Synthesize a minimal valid NSO0 binary containing real AArch64 Switch instructions:
    //   0x00: MRS X0, TPIDRRO_EL0   (0xD53BD060)
    //   0x04: MRS X1, CNTFRQ_EL0    (0xD53BE001)
    //   0x08: MRS X2, CNTPCT_EL0    (0xD53BE022)
    //   0x0C: SVC #0x27             (OutputDebugString)
    //   0x10: SVC #0x07             (ExitProcess)
    //   0x14: RET                   (0xD65F03C0)
    const std::vector<u32> guest_code = {
        0xD53BD060u,
        0xD53BE001u,
        0xD53BE022u,
        0xD40004E1u, // SVC #0x27
        0xD40000E1u, // SVC #0x07
        0xD65F03C0u, // RET
    };

    std::vector<u8> nso_file(sizeof(NsoHeader) + guest_code.size() * sizeof(u32), 0);
    NsoHeader hdr{};
    hdr.magic = kNsoMagic;
    hdr.flags = 0; // uncompressed
    hdr.text.file_offset = sizeof(NsoHeader);
    hdr.text.memory_offset = 0;
    hdr.text.decompressed_size = static_cast<u32>(guest_code.size() * sizeof(u32));
    std::memcpy(nso_file.data(), &hdr, sizeof(NsoHeader));
    std::memcpy(nso_file.data() + sizeof(NsoHeader), guest_code.data(), guest_code.size() * sizeof(u32));

    LoadedNsoImage img{};
    std::string err;
    assert(NsoLoader::LoadFromMemory(nso_file.data(), nso_file.size(), img, 64 * 1024, &err));
    assert(img.memory.IsValid());
    assert(img.text_size == guest_code.size() * sizeof(u32));

    NceTrampolineTargets targets{};
    targets.svc_dispatch_fn = 0x100000001000ULL;
    targets.tls_read_fn     = 0x100000002000ULL;
    targets.timer_cntpct_fn = 0x100000003000ULL;

    RewriteStats stats{};
    assert(Arm64Rewriter::RewriteTextInPlace(
        img.memory.RwBase(),
        img.text_offset,
        img.text_size,
        img.trampoline_offset,
        img.trampoline_size,
        targets,
        stats,
        &err));

    assert(stats.instructions_scanned == 6);
    assert(stats.tpidrro_patched == 1);
    assert(stats.cntfrq_patched == 1);
    assert(stats.cntpct_patched == 1);
    assert(stats.svc_patched == 2);
    assert(stats.trampoline_bytes_used > 0);

    // Verify every patched instruction is now a BL (top 6 bits == 0b100101 -> 0x94000000..0x97FFFFFF)
    for (const auto& rec : stats.records) {
        assert((rec.patched_insn & 0xFC000000u) == 0x94000000u);
    }

    // Verify RET at index 5 was untouched
    u32 last_insn = 0;
    std::memcpy(&last_insn, img.memory.RwBase() + 5 * 4, sizeof(u32));
    assert(last_insn == Arm64Rewriter::EncodeRet());

    std::cout << "[PASS] TestNsoLoadAndArm64Rewrite ("
              << stats.records.size() << " instructions rewritten, "
              << stats.trampoline_bytes_used << " bytes of branch-island stubs)\n";
}

void TestHleKernelAndMaxwellToVulkan13() {
    auto gpu = std::make_shared<Vk13MetalBridge>(GraphicsApi::Vulkan13);
    assert(gpu->Initialize(nullptr, 1280, 720));

    auto maxwell = std::make_shared<MaxwellCommandProcessor>(gpu);
    HleKernel kernel;
    kernel.RegisterServiceFactory("nvdrv", [maxwell]() {
        return std::make_shared<NvDrvServiceSession>(maxwell);
    });

    // 1. Test SVC OutputDebugString
    const char* msg = "Hello from Switch NCE!";
    SvcContext ctx{};
    ctx.x[0] = reinterpret_cast<u64>(msg);
    ctx.x[1] = std::strlen(msg);
    kernel.DispatchSvc(svc::kOutputDebugString, ctx);
    assert(kernel.DebugLogs().size() == 1);
    assert(kernel.DebugLogs()[0] == msg);

    // 2. Test ConnectToNamedPort("sm:") -> GetService("nvdrv") -> Open("/dev/nvhost-gpu")
    const char* sm_port = "sm:";
    ctx = {};
    ctx.x[1] = reinterpret_cast<u64>(sm_port);
    kernel.DispatchSvc(svc::kConnectToNamedPort, ctx);
    assert(ctx.x[0] == kResultSuccess.raw);
    const Handle sm_handle = static_cast<Handle>(ctx.x[1]);

    const char* target_svc = "nvdrv";
    HleKernel::WriteCmifRequest(kernel.CurrentTlsBuffer(), 1 /* GetService */, target_svc, std::strlen(target_svc) + 1);
    ctx = {};
    ctx.x[0] = sm_handle;
    kernel.DispatchSvc(svc::kSendSyncRequest, ctx);
    assert(ctx.x[0] == kResultSuccess.raw);

    std::vector<u8> payload;
    Handle nvdrv_handle = 0;
    assert(HleKernel::ReadCmifResponse(kernel.CurrentTlsBuffer(), payload, &nvdrv_handle).IsSuccess());
    assert(nvdrv_handle != 0);

    const char* dev_gpu = "/dev/nvhost-gpu";
    HleKernel::WriteCmifRequest(kernel.CurrentTlsBuffer(), 0 /* Open */, dev_gpu, std::strlen(dev_gpu) + 1);
    ctx = {};
    ctx.x[0] = nvdrv_handle;
    kernel.DispatchSvc(svc::kSendSyncRequest, ctx);
    assert(ctx.x[0] == kResultSuccess.raw);
    assert(HleKernel::ReadCmifResponse(kernel.CurrentTlsBuffer(), payload).IsSuccess());
    assert(payload.size() == 8);

    // 3. Submit a real Maxwell 3D GPFIFO pushbuffer (ClearColor + BindShaders + DrawArrays)
    std::vector<u32> pushbuf = {
        // Increasing(1), count=4, method=ClearColorR(0x0360) -> R,G,B,A
        MakeDmaHeader(1, 4, maxwell3d::kClearColorR),
        FloatToBits(0.1f), FloatToBits(0.2f), FloatToBits(0.35f), FloatToBits(1.0f),
        // InlineData(4), arg=0x3C, method=ClearBuffers(0x0674)
        MakeDmaHeader(4, 0x3C, maxwell3d::kClearBuffers),
        // NonIncreasing(3), count=1, Vertex Shader offset
        MakeDmaHeader(3, 1, maxwell3d::kShaderProgram0), 0x00001000u,
        // NonIncreasing(3), count=1, Fragment Shader offset
        MakeDmaHeader(3, 1, maxwell3d::kShaderProgram4), 0x00002000u,
        // InlineData(4), topology=4 (Triangles), VertexBeginGl
        MakeDmaHeader(4, 4, maxwell3d::kVertexBeginGl),
        // Increasing(1), count=2, DrawVertexFirst(0x035D) + DrawVertexCount(0x035E)
        MakeDmaHeader(1, 2, maxwell3d::kDrawVertexFirst), 0u, 3u,
        // InlineData(4), VertexEndGl -> triggers DrawArrays
        MakeDmaHeader(4, 0, maxwell3d::kVertexEndGl),
    };

    const u64 gpu_va = 0x0000001000000000ULL;
    maxwell->MapGpuMemory(gpu_va, reinterpret_cast<const u8*>(pushbuf.data()), pushbuf.size() * sizeof(u32));
    assert(maxwell->SubmitGpfifo({{gpu_va, static_cast<u32>(pushbuf.size())}}));

    assert(gpu->SubmittedClears() == 1);
    assert(gpu->SubmittedShaderBinds() == 2);
    assert(gpu->SubmittedDraws() == 1);

    std::cout << "[PASS] TestHleKernelAndMaxwellToVulkan13 ("
              << gpu->CommandTrace().size() << " GPU commands bridged)\n";
    for (const auto& line : gpu->CommandTrace()) {
        std::cout << "  " << line << "\n";
    }
}

} // namespace

int main() {
    TestNsoLoadAndArm64Rewrite();
    TestHleKernelAndMaxwellToVulkan13();
    std::cout << "All SwitchNCE-iOS core tests passed!\n";
    return 0;
}
