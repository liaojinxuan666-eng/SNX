# SwitchNCE (iOS)

A native ARM64 Nintendo Switch emulator iOS app built with a **hybrid Rust + C++20 + Swift/UIKit** architecture and a **pluggable Vulkan 1.3 rendering backend** (compatible with `KosmicKrisp-iOS`, `MoltenVK`, or any `VK_EXT_metal_surface` ICD placed in `Frameworks/`).

## Project Structure

- **`project.yml`** — XcodeGen specification generating `SwitchNCE.xcodeproj` (iOS 16+, ARM64, Swift 5.9, C++20, linking `libswitch_hle.a`).
- **`ios/App/`** — Native UIKit iOS application:
  - `GameLibraryViewController.swift`: Game browser, `UIDocumentPickerViewController` importer (`Documents/Games`), live `csops(CS_DEBUGGED)` JIT status & Vulkan ICD detector.
  - `EmulatorViewController.swift`: Full-screen `CAMetalLayer` host view, `CADisplayLink` frame loop, FPS/RAM HUD, and `GCController` Bluetooth gamepad support.
  - `VirtualControllerView.swift`: On-screen Switch Joy-Con / Pro Controller touch overlay wired to Rust `hid`.
- **`ios/Bridge/`** — `SwitchNCEEngine.mm` ObjC++ bridge wiring Swift UIKit ↔ Rust `switch_hle` ↔ C++20 NCE JIT & Vulkan 1.3 renderer.
- **`rust/switch_hle/`** — Zero-dependency, Jetsam-friendly Rust staticlib (`opt-level = "z"`, LTO, `panic = "abort"`) handling `NSO0`/LZ4 loading, stack-buffered CMIF IPC, Horizon OS kernel/SVCs, and `nvdrv`/`vi:u`/`hid` services.
- **`core/`** — C++20 hot path:
  - `nce_runtime.*`: iOS `vm_remap` RW/RX dual-mapping JIT + AArch64 in-place rewriter (`SVC`, `TPIDRRO_EL0`, `CNTFRQ_EL0`, `CNTPCT_EL0`).
  - `vk_renderer.*` & `vk/*`: Eden-inspired Vulkan 1.3 renderer with `DeviceCapsProbe` (automatic iOS/Apple GPU quirk detection & EDS1/RenderPass compatibility fallbacks), `MasterSemaphore` (Timeline Semaphore), `CommandScheduler` (TBDR pass batching), `StateTracker` (64-bit dirty flags), `StagingBufferPool` (16 MiB tick-reclaimed ring), and `maxwell_to_vk`.

## Building the iOS App

1. **Build the Rust HLE static library**:
   ```bash
   cd rust/switch_hle
   cargo test
   cargo build --release --target aarch64-apple-ios
   ```
2. **Drop your chosen Vulkan 1.3 ICD library** (e.g. `libvulkan_kosmickrisp.dylib`) into `Frameworks/`.
3. **Generate & build the Xcode project**:
   ```bash
   xcodegen generate
   open SwitchNCE.xcodeproj
   ```
   Or trigger `.github/workflows/build-ios-ipa.yml` on GitHub Actions to produce a TrollStore/sideload-ready `SwitchNCE.ipa`.
