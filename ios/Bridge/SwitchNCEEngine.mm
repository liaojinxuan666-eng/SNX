#import "SwitchNCEEngine.h"

#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk_renderer.hpp"

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <unistd.h>

// Darwin csops() private syscall to query CS_DEBUGGED (0x10000000) JIT status on iOS
extern "C" int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
static constexpr unsigned int kCsOpsStatus = 0;
static constexpr uint32_t kCsDebugged      = 0x10000000u;

namespace {

thread_local HleKernel* g_active_rust_kernel = nullptr;

extern "C" void SwitchNceSvcTrampoline(uint32_t svc_id, uint64_t* regs_x0_x7) {
    if (g_active_rust_kernel) {
        switch_hle_dispatch_svc(g_active_rust_kernel, static_cast<uint16_t>(svc_id), regs_x0_x7);
    }
}

extern "C" uint64_t SwitchNceTlsTrampoline() {
    return g_active_rust_kernel ? reinterpret_cast<uint64_t>(switch_hle_tls_ptr(g_active_rust_kernel)) : 0;
}

extern "C" uint64_t SwitchNceCntpctTrampoline() {
    return (mach_absolute_time() * 4ULL) / 5ULL; // 24 MHz Apple Silicon -> 19.2 MHz Tegra X1
}

extern "C" int32_t SwitchNceGpuSubmitTrampoline(void* user_data, const GpfifoEntryFfi* entries, size_t count) {
    auto* renderer = static_cast<switch_nce::VulkanRenderer*>(user_data);
    return (renderer && renderer->SubmitGpfifo(entries, count)) ? 0 : -1;
}

uint64_t CurrentResidentMemoryMB() {
    task_vm_info_data_t vm_info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm_info), &count) == KERN_SUCCESS) {
        return vm_info.phys_footprint / (1024ULL * 1024ULL);
    }
    return 0;
}

NSString* LocateBundledVulkanIcd(NSString** outName) {
    NSString *fwDir = [[NSBundle mainBundle] privateFrameworksPath];
    NSArray<NSString *> *candidates = @[
        @"libvulkan_kosmickrisp.dylib",
        @"libMoltenVK.dylib",
        @"libvulkan.1.dylib",
    ];
    NSFileManager *fm = [NSFileManager defaultManager];
    for (NSString *name in candidates) {
        NSString *full = [fwDir stringByAppendingPathComponent:name];
        if ([fm fileExistsAtPath:full]) {
            if (outName) *outName = name;
            return full;
        }
    }
    if (outName) *outName = @"None (Drop ICD into Frameworks/)";
    return @"";
}

} // namespace

@interface SwitchNCEStatus ()
@property (nonatomic, assign, readwrite) BOOL jitEnabled;
@property (nonatomic, copy, readwrite) NSString *vulkanIcdName;
@property (nonatomic, copy, readwrite) NSString *vulkanIcdPath;
@property (nonatomic, assign, readwrite) uint64_t residentMemoryMB;
@end

@implementation SwitchNCEStatus
@end

@implementation SwitchNCEEngine {
    HleKernel* _rustKernel;
    switch_nce::DualMappedJitRegion _jit;
    switch_nce::VulkanRenderer _renderer;
    BOOL _running;
    NSString *_gpuSummary;
}

+ (SwitchNCEStatus *)probeRuntimeEnvironment {
    SwitchNCEStatus *st = [[SwitchNCEStatus alloc] init];
    uint32_t cs_flags = 0;
    if (csops(getpid(), kCsOpsStatus, &cs_flags, sizeof(cs_flags)) == 0) {
        st.jitEnabled = (cs_flags & kCsDebugged) != 0;
    }
    NSString *icdName = nil;
    st.vulkanIcdPath = LocateBundledVulkanIcd(&icdName);
    st.vulkanIcdName = icdName ?: @"Unknown";
    st.residentMemoryMB = CurrentResidentMemoryMB();
    return st;
}

- (void)dealloc {
    [self shutdown];
}

- (BOOL)isRunning {
    return _running;
}

- (NSString *)gpuBackendSummary {
    return _gpuSummary ?: @"Vulkan 1.3 (Not Initialized)";
}

- (BOOL)bootGameAtPath:(NSString *)filePath
            metalLayer:(CAMetalLayer *)layer
                 width:(uint32_t)width
                height:(uint32_t)height
                 error:(NSError **)error {
    [self shutdown];

    NSData *fileData = [NSData dataWithContentsOfFile:filePath options:NSDataReadingMappedIfSafe error:error];
    if (!fileData) return NO;

    NSString *icdName = nil;
    NSString *icdPath = LocateBundledVulkanIcd(&icdName);

    switch_nce::VulkanRendererConfig vkCfg{};
    vkCfg.icd_dylib_path = icdPath.UTF8String;
    vkCfg.native_metal_layer = (__bridge void *)layer;
    vkCfg.width = width;
    vkCfg.height = height;
    vkCfg.staging_ring_bytes = 16 * 1024 * 1024;
    vkCfg.prefer_dynamic_rendering = true;
    vkCfg.prefer_extended_dynamic_state = true;

    std::string err;
    if (!_renderer.Initialize(vkCfg, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:100
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    NsoLayoutFfi layout{};
    if (switch_hle_probe_nso_span(static_cast<const uint8_t *>(fileData.bytes), fileData.length, &layout) != 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:101
                                     userInfo:@{NSLocalizedDescriptionKey: @"Selected file is not a valid Switch NSO0 binary"}];
        }
        return NO;
    }

    constexpr size_t kTrampolineReserve = 256 * 1024;
    if (!_jit.Allocate(layout.image_span + kTrampolineReserve, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:102
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    if (switch_hle_load_nso_into(static_cast<const uint8_t *>(fileData.bytes), fileData.length,
                                 _jit.RwBase(), layout.image_span) != 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:103
                                     userInfo:@{NSLocalizedDescriptionKey: @"Failed to unpack NSO0 segments"}];
        }
        return NO;
    }

    switch_nce::NceTrampolineTargets targets{};
    targets.svc_dispatch_fn = reinterpret_cast<uint64_t>(&SwitchNceSvcTrampoline);
    targets.tls_read_fn     = reinterpret_cast<uint64_t>(&SwitchNceTlsTrampoline);
    targets.timer_cntpct_fn = reinterpret_cast<uint64_t>(&SwitchNceCntpctTrampoline);

    switch_nce::RewriteStats stats{};
    if (!switch_nce::Arm64Rewriter::RewriteTextInPlace(
            _jit.RwBase(), layout.text_offset, layout.text_size,
            layout.image_span, kTrampolineReserve, targets, stats, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:104
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    _jit.FlushInstructionCache(layout.text_offset, layout.text_size);
    _jit.FlushInstructionCache(layout.image_span, stats.trampoline_bytes_used);

    _rustKernel = switch_hle_create();
    switch_hle_set_gpu_submit_cb(_rustKernel, &SwitchNceGpuSubmitTrampoline, &_renderer);
    g_active_rust_kernel = _rustKernel;

    const auto &caps = _renderer.Caps();
    _gpuSummary = [NSString stringWithFormat:@"%s (%s) • %s",
        caps.device_name.c_str(),
        switch_nce::vk::DeviceCapsProbe::VendorName(caps.icd_vendor),
        caps.has_dynamic_rendering ? "Vk1.3 DynRender" : "RenderPass Fallback"];
    _running = YES;
    return YES;
}

- (void)updateHidButtons:(uint64_t)buttonsMask {
    if (_rustKernel) {
        switch_hle_set_hid_buttons(_rustKernel, buttonsMask);
    }
}

- (void)stepFrame {
    if (!_running) return;
    _renderer.StagingPool().ReclaimCompleted();
}

- (void)shutdown {
    _running = NO;
    _renderer.Shutdown();
    _jit.Release();
    if (_rustKernel) {
        if (g_active_rust_kernel == _rustKernel) g_active_rust_kernel = nullptr;
        switch_hle_destroy(_rustKernel);
        _rustKernel = nullptr;
    }
}

@end
