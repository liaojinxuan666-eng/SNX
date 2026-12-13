#include "switch_nce/guest_thread.hpp"

#include <csetjmp>
#include <cstdint>

namespace switch_nce {

namespace {

thread_local jmp_buf g_guest_exit_env;
thread_local bool    g_guest_exit_armed = false;

#if defined(__aarch64__)
[[maybe_unused]] void EnterGuestArm64(const void* entry_rx, u64 guest_sp, u64 x0, u64 x1) {
    // Save callee-saved host SP in X19, switch to 16-byte aligned Switch guest stack,
    // pass X0/X1 per Horizon OS / libnx Homebrew ABI, and BLR into native RX code.
    register u64 r_x0 asm("x0") = x0;
    register u64 r_x1 asm("x1") = x1;
    register u64 r_sp asm("x9") = guest_sp;
    register const void* r_entry asm("x10") = entry_rx;

    asm volatile(
        "mov x19, sp\n"
        "mov sp, %[gsp]\n"
        "blr %[entry]\n"
        "mov sp, x19\n"
        : "+r"(r_x0), "+r"(r_x1)
        : [gsp] "r"(r_sp), [entry] "r"(r_entry)
        : "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x11", "x12", "x13",
          "x14", "x15", "x16", "x17", "x19", "x30", "memory", "cc");
}
#endif

} // namespace

GuestThread::~GuestThread() {
    StopAndJoin();
}

void GuestThread::ExitCurrentGuestThread() {
    if (g_guest_exit_armed) {
        g_guest_exit_armed = false;
        longjmp(g_guest_exit_env, 1);
    }
}

bool GuestThread::Start(const GuestLaunchConfig& cfg, std::string* err) {
    StopAndJoin();
    if (!cfg.entry_rx_addr) {
        if (err) *err = "Null guest entry RX address";
        return false;
    }

    const std::size_t aligned_stack = AlignUp(cfg.stack_bytes, kIosPageSize);
    guest_stack_.assign(aligned_stack, 0);
    const u64 raw_top = reinterpret_cast<u64>(guest_stack_.data() + guest_stack_.size());
    stack_top_ = raw_top & ~0xFULL; // ARM64 ABI requires 16-byte SP alignment

    running_.store(true, std::memory_order_release);
    worker_ = std::thread([this, cfg]() {
        if (cfg.on_thread_attach) {
            cfg.on_thread_attach();
        }
        g_guest_exit_armed = true;
        if (setjmp(g_guest_exit_env) == 0) {
#if defined(__aarch64__)
            EnterGuestArm64(cfg.entry_rx_addr, stack_top_, cfg.arg_x0, cfg.arg_x1);
#else
            // Host non-ARM64 sandbox: validate launch contract cleanly without executing AArch64 opcodes.
            (void)cfg;
#endif
        }
        g_guest_exit_armed = false;
        running_.store(false, std::memory_order_release);
    });

    return true;
}

void GuestThread::StopAndJoin() {
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

} // namespace switch_nce
