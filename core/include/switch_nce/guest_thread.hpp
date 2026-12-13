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
    const u8* entry_rx_addr = nullptr;
    u64 arg_x0 = 0; // HBL config pointer for NRO, or 0 for NSO
    u64 arg_x1 = 0xFFFFFFFFFFFFFFFFULL;
    std::size_t stack_bytes = 2 * 1024 * 1024;
    std::function<void()> on_thread_attach;
};

class GuestThread {
public:
    GuestThread() = default;
    ~GuestThread();

    GuestThread(const GuestThread&) = delete;
    GuestThread& operator=(const GuestThread&) = delete;

    bool Start(const GuestLaunchConfig& cfg, std::string* err = nullptr);
    void RequestStop() { stop_requested_.store(true, std::memory_order_release); }
    bool IsStopRequested() const { return stop_requested_.load(std::memory_order_acquire); }
    void StopAndJoin();

    bool IsRunning() const { return running_.load(std::memory_order_acquire); }
    u64 StackTop() const { return stack_top_; }
    u64 GuestStackTop() const { return stack_top_; }

    static void ExitCurrentGuestThread();

private:
    std::vector<u8> guest_stack_;
    u64 stack_top_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::thread worker_;
};

} // namespace switch_nce
