# SwitchNCE-iOS

A modular **NCE (Native Code Execution) + HLE** Nintendo Switch emulator core starter designed for iOS (ARM64) with pluggable **Vulkan 1.3** (`VK_KHR_dynamic_rendering`) and **Metal** graphics backends.

## Architecture

1. **Dual-Mapping JIT Allocator (`jit_memory.*`)**
   - Uses `vm_remap` RW/RX dual-mapping + `sys_icache_invalidate` on iOS/Darwin (compatible with TrollStore / StikDebug / JIT-enabled environments) and `mmap` RWX fallback on Linux for host-side testing.
   - Handles Switch 4KB page alignment onto iOS 16KB host pages.
2. **NSO0 Loader (`nso_loader.*`)**
   - Parses native Switch `NSO0` executables (`.text`, `.rodata`, `.data`, `.bss`), includes a zero-dependency LZ4 block decompressor, and maps executable segments into the dual-mapped JIT region.
3. **ARM64 In-Place Rewriter (`arm64_rewriter.*`)**
   - Performs 1:1 AArch64 passthrough while rewriting only guest-incompatible instructions:
     - `SVC #imm16` -> `BL <trampoline>` (zero-`SIGTRAP` fast-path to HLE SVC dispatcher)
     - `MRS Xt, TPIDRRO_EL0` -> `BL <tls_trampoline>` (avoids iOS TLS register collision)
     - `MRS Xt, CNTFRQ_EL0` -> `MOVZ/MOVK` immediate `19,200,000` Hz (Tegra X1 timer frequency)
     - `MRS Xt, CNTPCT_EL0` -> `BL <timer_trampoline>` (scales Apple Silicon 24MHz counter to 19.2MHz)
4. **Horizon OS HLE Kernel & CMIF IPC (`hle_kernel.*`)**
   - Implements core Switch SVCs (`SetHeapSize`, `QueryMemory`, `ExitProcess`, `CreateThread`, `SleepThread`, `CloseHandle`, `ConnectToNamedPort`, `SendSyncRequest`, `OutputDebugString`, `GetInfo`).
   - Parses Horizon OS CMIF (`SFCI` / `SFCO`) IPC packets and routes `sm:` service lookups to `nvdrv`, `vi:u`, `hid`, etc.
5. **NvDrv + Maxwell GPFIFO Frontend (`nvdrv_frontend.*`) & Vulkan 1.3 / Metal Bridge (`gpu_backend.hpp`, `vk13_metal_bridge.cpp`)**
   - Handles `/dev/nvmap`, `/dev/nvhost-as-gpu`, and `/dev/nvhost-gpu` ioctls (`SUBMIT_GPFIFO`).
   - Decodes Maxwell DMA Pushbuffer headers (`NonIncreasing`, `Increasing`, `InlineData`, `IncreaseOnce`) and Maxwell 3D (`0xB197`) draw/clear/shader methods.
   - Dispatches clean GPU commands into `IGpuBackend`, with `Vk13MetalBridge` ready to plug into an existing Vulkan 1.3 or Metal renderer.

## Building & Running Tests (macOS / Linux)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Wiring Your Existing Vulkan 1.3 / Metal Renderer

Implement or hook `switch_nce::IGpuBackend` in `include/switch_nce/gpu_backend.hpp` (or inject your `VkDevice` / `VkQueue` / `id<MTLDevice>` callbacks into `Vk13MetalBridge` in `src/vk13_metal_bridge.cpp`). On iOS, pass your `CAMetalLayer*` via `ios/SwitchNCEBridge.mm`.
