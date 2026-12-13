#if defined(__APPLE__)
#import <Foundation/Foundation.h>
#import <QuartzCore/CAMetalLayer.h>

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk13_kosmic_renderer.hpp"

#include <mach/mach_time.h>

namespace {

thread_local HleKernel* g_rust_kernel = nullptr;

extern "C" void SwitchNceSvcTrampoline(uint32_t svc_id, uint64_t* regs_x0_x7) {
    if (g_rust_kernel) {
        switch_hle_dispatch_svc(g_rust_kernel, static_cast<uint16_t>(svc_id), regs_x0_x7);
    }
}

extern "C" uint64_t SwitchNceTlsTrampoline() {
    return g_rust_kernel ? reinterpret_cast<uint64_t>(switch_hle_tls_ptr(g_rust_kernel)) : 0;
}

extern "C" uint64_t SwitchNceCntpctTrampoline() {
    // Apple Silicon 24MHz -> Tegra X1 19.2MHz (4/5)
    return (mach_absolute_time() * 4ULL) / 5ULL;
}

extern "C" int32_t SwitchNceGpuSubmitTrampoline(void* user_data, const GpfifoEntryFfi* entries, size_t count) {
    auto* renderer = static_cast<switch_nce::Vk13KosmicRenderer*>(user_data);
    return (renderer && renderer->SubmitGpfifo(entries, count)) ? 0 : -1;
}

} // namespace

@interface SwitchNCEKosmicHost : NSObject
- (BOOL)bootNsoData:(NSData *)nsoData
         metalLayer:(CAMetalLayer *)layer
              width:(uint32_t)width
             height:(uint32_t)height
              error:(NSError **)error;
@end

@implementation SwitchNCEKosmicHost {
    HleKernel* _rustKernel;
    switch_nce::DualMappedJitRegion _jit;
    switch_nce::Vk13KosmicRenderer _vkRenderer;
}

- (void)dealloc {
    _vkRenderer.Shutdown();
    if (_rustKernel) {
        switch_hle_destroy(_rustKernel);
        _rustKernel = nullptr;
    }
}

- (BOOL)bootNsoData:(NSData *)nsoData
         metalLayer:(CAMetalLayer *)layer
              width:(uint32_t)width
             height:(uint32_t)height
              error:(NSError **)error {
    // 1. Resolve bundled KosmicKrisp-iOS ICD (same layout as KosmicKrisp-iOS-main/app/main.m)
    NSString *icdPath = [[[NSBundle mainBundle] privateFrameworksPath]
        stringByAppendingPathComponent:@"libvulkan_kosmickrisp.dylib"];

    switch_nce::Vk13RendererConfig vkCfg{};
    vkCfg.icd_dylib_path = icdPath.UTF8String;
    vkCfg.ca_metal_layer = (__bridge void *)layer;
    vkCfg.width = width;
    vkCfg.height = height;
    vkCfg.enable_dynamic_rendering = true;

    std::string err;
    if (!_vkRenderer.Initialize(vkCfg, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:10
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    // 2. Probe NSO0 image span via Rust HLE (zero-copy)
    NsoLayoutFfi layout{};
    if (switch_hle_probe_nso_span(static_cast<const uint8_t *>(nsoData.bytes), nsoData.length, &layout) != 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:11
                                     userInfo:@{NSLocalizedDescriptionKey: @"Invalid NSO0 binary"}];
        }
        return NO;
    }

    // 3. Allocate iOS dual-mapped JIT region (image + 256KB branch island)
    constexpr size_t kTrampolineReserve = 256 * 1024;
    if (!_jit.Allocate(layout.image_span + kTrampolineReserve, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:12
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    // 4. Unpack NSO0 directly into RW JIT alias via Rust LZ4 decompressor
    if (switch_hle_load_nso_into(static_cast<const uint8_t *>(nsoData.bytes), nsoData.length,
                                 _jit.RwBase(), layout.image_span) != 0) {
        return NO;
    }

    // 5. In-place ARM64 NCE rewrite + I-cache invalidation
    switch_nce::NceTrampolineTargets targets{};
    targets.svc_dispatch_fn = reinterpret_cast<uint64_t>(&SwitchNceSvcTrampoline);
    targets.tls_read_fn     = reinterpret_cast<uint64_t>(&SwitchNceTlsTrampoline);
    targets.timer_cntpct_fn = reinterpret_cast<uint64_t>(&SwitchNceCntpctTrampoline);

    switch_nce::RewriteStats stats{};
    if (!switch_nce::Arm64Rewriter::RewriteTextInPlace(
            _jit.RwBase(), layout.text_offset, layout.text_size,
            layout.image_span, kTrampolineReserve, targets, stats, &err)) {
        return NO;
    }
    _jit.FlushInstructionCache(layout.text_offset, layout.text_size);
    _jit.FlushInstructionCache(layout.image_span, stats.trampoline_bytes_used);

    // 6. Boot Rust HLE kernel and bind nvdrv SUBMIT_GPFIFO -> Vk13KosmicRenderer
    _rustKernel = switch_hle_create();
    switch_hle_set_gpu_submit_cb(_rustKernel, &SwitchNceGpuSubmitTrampoline, &_vkRenderer);
    g_rust_kernel = _rustKernel;

    // Ready to jump to `_jit.RxBase() + layout.text_offset` on guest thread
    return YES;
}

@end
#endif
