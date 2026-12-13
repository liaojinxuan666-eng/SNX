#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace switch_nce {

struct GuestLaunchConfig {
    const u8* entry_rx_addr = nullptr; // RX address of NSO0/NRO0 entry point
    u64 arg_x0              = 0;       // Homebrew ConfigEntry* (for NRO0) or 0 (for NSO0)
    u64 arg_x1              = 0xFFFFFFFFFFFFFFFFULL; // -1 for libnx NRO0, or main thread handle
    std::size_t stack_bytes = 1024 * 1024;           // 1 MiB 16KB-aligned guest stack
    std::function<void()> on_thread_attach;          // Sets thread-local HleKernel* before jump
};

// Manages the native ARM64 guest execution thread for Switch NCE.
// On __aarch64__ (iPhone), switches to the isolated guest stack, loads X0/X1 per Switch/libnx ABI,
// and branches directly into the dual-mapped RX code region with clean sigsetjmp exit unwind.
class GuestThread {
public:
    GuestThread() = default;
    ~GuestThread();

    GuestThread(const GuestThread&) = delete;
    GuestThread& operator=(const GuestThread&) = delete;

    bool Start(const GuestLaunchConfig& cfg, std::string* err = nullptr);
    void StopAndJoin();

    // Invoked by svcExitProcess on the guest thread to unwind cleanly back to host.
    static void ExitCurrentGuestThread();

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    u64 GuestStackTop() const noexcept { return stack_top_; }

private:
    std::vector<u8> guest_stack_;
    u64 stack_top_ = 0;
    std::atomic<bool> running_{false};
    std::thread worker_;
};

} // namespace switch_nce
