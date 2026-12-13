# SwitchNCE-KosmicKrisp

Hybrid **Rust (low-memory HLE control plane) + C++20 (ARM64 NCE hot path & Vulkan 1.3 renderer)** Nintendo Switch emulator starter designed directly for **KosmicKrisp-iOS** (`libvulkan_kosmickrisp.dylib`).

## Why This Split Saves RAM on iPhone

- **Rust (`rust/switch_hle/` → `libswitch_hle.a`)**: Handles all non-hot-path Horizon OS subsystems with zero external crate dependencies, zero heap bloat in CMIF IPC, and `opt-level = "z"` + LTO + `panic = "abort"`:
  - `nso.rs`: `NSO0` parser + zero-copy LZ4 block decompression straight into the RW JIT slice
  - `cmif.rs`: Stack-buffered `SFCI`/`SFCO` IPC parser & serializer
  - `kernel.rs`: Compact `BTreeMap` handle table + SVC dispatcher + `sm:` service broker
  - `services.rs`: `nvdrv` (`/dev/nvmap`, `/dev/nvhost-as-gpu`, `/dev/nvhost-gpu`), `vi:u`, `hid`
- **C++20 (`cpp/`)**: Keeps only the ultra-hot execution & graphics path:
  - `nce_runtime.cpp`: iOS `vm_remap` RW/RX dual-mapping JIT + AArch64 in-place rewriter (`SVC`, `TPIDRRO_EL0`, `CNTFRQ_EL0`, `CNTPCT_EL0`) + branch-island trampolines
  - `vk13_kosmic_renderer.cpp`: Pure **Vulkan 1.3** renderer modeled after Eden/Yuzu Android Vulkan + `KosmicKrisp-iOS` (`dlopen("libvulkan_kosmickrisp.dylib")` + `vk_icdGetInstanceProcAddr` + `VK_EXT_metal_surface` + Vulkan 1.3 Dynamic Rendering `vkCmdBeginRendering` + Pipeline Cache)
- **iOS Host (`ios/SwitchNCEKosmicHost.mm`)**: Directly mirrors `KosmicKrisp-iOS-main/app/main.m`—binds `CAMetalLayer*` and `Frameworks/libvulkan_kosmickrisp.dylib`, boots `switch_hle`, rewrites the NSO0, and bridges `nvdrv` `SUBMIT_GPFIFO` directly into `Vk13KosmicRenderer`.

## Build Instructions

### 1. Build Rust HLE static library for iOS (ARM64)
```bash
cd rust/switch_hle
cargo test
cargo build --release --target aarch64-apple-ios
```

### 2. Build C++20 Hot Path & Run Host Tests
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

### 3. Enable Real KosmicKrisp Vulkan 1.3 Headers on iOS
Pass `-DSWITCH_NCE_WITH_VULKAN_HEADERS=ON -DSWITCH_NCE_LINK_RUST_HLE=ON` with your Vulkan-Headers include path, and bundle `Frameworks/libvulkan_kosmickrisp.dylib` from `KosmicKrisp-iOS`.
