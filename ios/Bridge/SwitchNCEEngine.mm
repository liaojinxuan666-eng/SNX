#import "SwitchNCEEngine.h"

#include "switch_nce/guest_thread.hpp"
#include "switch_nce/hle_ffi.h"
#include "switch_nce/nce_runtime.hpp"
#include "switch_nce/vk_renderer.hpp"

#include <cmath>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <unistd.h>

extern "C" int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
static constexpr unsigned int kCsOpsStatus = 0;
static constexpr uint32_t kCsDebugged      = 0x10000000u;

namespace {

thread_local HleKernel* g_active_rust_kernel = nullptr;

extern "C" void SwitchNceSvcTrampoline(uint32_t svc_id, uint64_t* regs_x0_x7) {
    if (!g_active_rust_kernel) return;
    switch_hle_dispatch_svc(g_active_rust_kernel, static_cast<uint16_t>(svc_id), regs_x0_x7);
    if (switch_hle_has_exited(g_active_rust_kernel)) {
        switch_nce::GuestThread::ExitCurrentGuestThread();
    }
}

extern "C" uint64_t SwitchNceTlsTrampoline() {
    return g_active_rust_kernel ? reinterpret_cast<uint64_t>(switch_hle_tls_ptr(g_active_rust_kernel)) : 0;
}

extern "C" uint64_t SwitchNceCntpctTrampoline() {
    return (mach_absolute_time() * 4ULL) / 5ULL;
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

// Searches Documents/Drivers/ first (hot-loaded user drivers) then App/Frameworks/.
NSString* LocateVulkanIcd(NSString** outName) {
    NSFileManager *fm = [NSFileManager defaultManager];
    NSArray<NSString *> *candidates = @[
        @"libvulkan_kosmickrisp.dylib",
        @"libMoltenVK.dylib",
        @"libvulkan.1.dylib",
    ];

    NSString *docsDir = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    NSString *driversDir = [docsDir stringByAppendingPathComponent:@"Drivers"];
    if (driversDir) {
        for (NSString *name in candidates) {
            NSString *full = [driversDir stringByAppendingPathComponent:name];
            if ([fm fileExistsAtPath:full]) {
                if (outName) *outName = [NSString stringWithFormat:@"%@ (Drivers)", name];
                return full;
            }
        }
        // Also accept any custom *.dylib dropped into Documents/Drivers/
        NSArray<NSString *> *files = [fm contentsOfDirectoryAtPath:driversDir error:nil];
        for (NSString *f in files) {
            if ([[f pathExtension].lowercaseString isEqualToString:@"dylib"]) {
                if (outName) *outName = [NSString stringWithFormat:@"%@ (Drivers)", f];
                return [driversDir stringByAppendingPathComponent:f];
            }
        }
    }

    NSString *fwDir = [[NSBundle mainBundle] privateFrameworksPath];
    for (NSString *name in candidates) {
        NSString *full = [fwDir stringByAppendingPathComponent:name];
        if ([fm fileExistsAtPath:full]) {
            if (outName) *outName = name;
            return full;
        }
    }
    if (outName) *outName = @"None (Tap + to import .dylib)";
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
    switch_nce::GuestThread _guestThread;
    BOOL _running;
    BOOL _smokeMode;
    float _smokePhase;
    NSString *_gpuSummary;
}

+ (SwitchNCEStatus *)probeRuntimeEnvironment {
    SwitchNCEStatus *st = [[SwitchNCEStatus alloc] init];
    uint32_t cs_flags = 0;
    if (csops(getpid(), kCsOpsStatus, &cs_flags, sizeof(cs_flags)) == 0) {
        st.jitEnabled = (cs_flags & kCsDebugged) != 0;
    }
    NSString *icdName = nil;
    st.vulkanIcdPath = LocateVulkanIcd(&icdName);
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

- (BOOL)startVulkanSmokeTestWithMetalLayer:(CAMetalLayer *)layer
                                     width:(uint32_t)width
                                    height:(uint32_t)height
                                     error:(NSError **)error {
    [self shutdown];

    NSString *icdName = nil;
    NSString *icdPath = LocateVulkanIcd(&icdName);
    if (icdPath.length == 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:99
                                     userInfo:@{NSLocalizedDescriptionKey: @"No Vulkan ICD found. Tap + to import libvulkan_kosmickrisp.dylib into Documents/Drivers/ or embed it in Frameworks/."}];
        }
        return NO;
    }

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

    const auto &caps = _renderer.Caps();
    _gpuSummary = [NSString stringWithFormat:@"%s (%s) • %s",
        caps.device_name.c_str(),
        switch_nce::vk::DeviceCapsProbe::VendorName(caps.icd_vendor),
        caps.has_dynamic_rendering ? "Vk1.3 DynRender" : "RenderPass Fallback"];
    _smokeMode = YES;
    _smokePhase = 0.0f;
    _running = YES;
    return YES;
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
    NSString *icdPath = LocateVulkanIcd(&icdName);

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

    BinaryLayoutFfi layout{};
    if (switch_hle_probe_binary(static_cast<const uint8_t *>(fileData.bytes), fileData.length, &layout) != 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:101
                                     userInfo:@{NSLocalizedDescriptionKey: @"Selected file is not a valid Switch NSO0 or NRO0 binary"}];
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

    if (switch_hle_load_binary_into(static_cast<const uint8_t *>(fileData.bytes), fileData.length,
                                    _jit.RwBase(), layout.image_span) != 0) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:103
                                     userInfo:@{NSLocalizedDescriptionKey: @"Failed to unpack NSO0/NRO0 segments"}];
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

    switch_nce::GuestLaunchConfig launch{};
    launch.entry_rx_addr = _jit.RxBase() + layout.text_offset;
    launch.arg_x0 = layout.is_nro ? reinterpret_cast<uint64_t>(switch_hle_hbl_config_ptr(_rustKernel)) : 0;
    launch.arg_x1 = layout.is_nro ? 0xFFFFFFFFFFFFFFFFULL : 0xFFFF8000ULL;
    HleKernel *kernelPtr = _rustKernel;
    launch.on_thread_attach = [kernelPtr]() { g_active_rust_kernel = kernelPtr; };

    if (!_guestThread.Start(launch, &err)) {
        if (error) {
            *error = [NSError errorWithDomain:@"SwitchNCE" code:105
                                     userInfo:@{NSLocalizedDescriptionKey: @(err.c_str())}];
        }
        return NO;
    }

    const auto &caps = _renderer.Caps();
    _gpuSummary = [NSString stringWithFormat:@"%s (%s) • %s • %s",
        caps.device_name.c_str(),
        switch_nce::vk::DeviceCapsProbe::VendorName(caps.icd_vendor),
        caps.has_dynamic_rendering ? "Vk1.3 DynRender" : "RenderPass Fallback",
        layout.is_nro ? "NRO0" : "NSO0"];
    _smokeMode = NO;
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
    if (_smokeMode) {
        _smokePhase += 0.03f;
        float r = 0.12f + 0.10f * std::sin(_smokePhase);
        float g = 0.18f + 0.14f * std::sin(_smokePhase + 2.094f);
        float b = 0.28f + 0.18f * std::sin(_smokePhase + 4.188f);
        _renderer.PresentFrame(r, g, b, 1.0f);
    } else {
        _renderer.PresentFrame(0.06f, 0.08f, 0.14f, 1.0f);
    }
}

- (void)shutdown {
    _running = NO;
    _smokeMode = NO;
    _guestThread.StopAndJoin();
    _renderer.Shutdown();
    _jit.Release();
    if (_rustKernel) {
        if (g_active_rust_kernel == _rustKernel) g_active_rust_kernel = nullptr;
        switch_hle_destroy(_rustKernel);
        _rustKernel = nullptr;
    }
}

@end
