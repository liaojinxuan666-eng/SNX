#if defined(__APPLE__)
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include "switch_nce/arm64_rewriter.hpp"
#include "switch_nce/gpu_backend.hpp"
#include "switch_nce/hle_kernel.hpp"
#include "switch_nce/nso_loader.hpp"
#include "switch_nce/nvdrv_frontend.hpp"

#include <mach/mach_time.h>

namespace {

// Thread-local active kernel for fast C-ABI trampoline callbacks from native ARM64 guest code.
thread_local switch_nce::HleKernel* g_active_kernel = nullptr;

extern "C" void SwitchNceSvcTrampoline(switch_nce::u32 svc_id, switch_nce::u64* regs_x0_x7) {
    if (!g_active_kernel || !regs_x0_x7) return;
    switch_nce::SvcContext ctx{};
    for (int i = 0; i < 8; ++i) ctx.x[i] = regs_x0_x7[i];
    g_active_kernel->DispatchSvc(static_cast<switch_nce::u16>(svc_id), ctx);
    for (int i = 0; i < 8; ++i) regs_x0_x7[i] = ctx.x[i];
}

extern "C" switch_nce::u64 SwitchNceReadTlsTrampoline() {
    return g_active_kernel ? g_active_kernel->CurrentTlsGuestAddr() : 0;
}

extern "C" switch_nce::u64 SwitchNceReadCntpctTrampoline() {
    // Scale Apple Silicon 24MHz mach_absolute_time() to Tegra X1 19.2MHz (ratio 4/5).
    const switch_nce::u64 host_ticks = mach_absolute_time();
    return (host_ticks * 4ULL) / 5ULL;
}

} // namespace

@interface SwitchNCEHost : NSObject
- (BOOL)bootNsoData:(NSData *)nsoData
         metalLayer:(CAMetalLayer *)layer
        useVulkan13:(BOOL)useVulkan13
              error:(NSError **)error;
@end

@implementation SwitchNCEHost {
    switch_nce::LoadedNsoImage _image;
    std::unique_ptr<switch_nce::HleKernel> _kernel;
    std::shared_ptr<switch_nce::Vk13MetalBridge> _gpuBackend;
    std::shared_ptr<switch_nce::MaxwellCommandProcessor> _maxwell;
}

- (BOOL)bootNsoData:(NSData *)nsoData
         metalLayer:(CAMetalLayer *)layer
        useVulkan13:(BOOL)useVulkan13
              error:(NSError **)error {
    std::string err;
    if (!switch_nce::NsoLoader::LoadFromMemory(
            static_cast<const switch_nce::u8 *>(nsoData.bytes),
            static_cast<std::size_t>(nsoData.length),
            _image,
            256 * 1024,
            &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE"
                                         code:1
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    switch_nce::NceTrampolineTargets targets{};
    targets.svc_dispatch_fn = reinterpret_cast<switch_nce::u64>(&SwitchNceSvcTrampoline);
    targets.tls_read_fn     = reinterpret_cast<switch_nce::u64>(&SwitchNceReadTlsTrampoline);
    targets.timer_cntpct_fn = reinterpret_cast<switch_nce::u64>(&SwitchNceReadCntpctTrampoline);

    switch_nce::RewriteStats stats{};
    if (!switch_nce::Arm64Rewriter::RewriteTextInPlace(
            _image.memory.RwBase(),
            _image.text_offset,
            _image.text_size,
            _image.trampoline_offset,
            _image.trampoline_size,
            targets,
            stats,
            &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE"
                                         code:2
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    _image.memory.FlushInstructionCache(_image.text_offset, _image.text_size);
    _image.memory.FlushInstructionCache(_image.trampoline_offset, stats.trampoline_bytes_used);

    _gpuBackend = std::make_shared<switch_nce::Vk13MetalBridge>(
        useVulkan13 ? switch_nce::GraphicsApi::Vulkan13 : switch_nce::GraphicsApi::Metal);
    _gpuBackend->Initialize((__bridge void *)layer, 1280, 720);

    _maxwell = std::make_shared<switch_nce::MaxwellCommandProcessor>(_gpuBackend);
    _kernel = std::make_unique<switch_nce::HleKernel>();
    _kernel->RegisterServiceFactory("nvdrv", [maxwell = _maxwell]() {
        return std::make_shared<switch_nce::NvDrvServiceSession>(maxwell);
    });

    g_active_kernel = _kernel.get();
    // Guest entry point is `_image.memory.RxBase() + _image.text_offset`
    return YES;
}

@end
#endif
