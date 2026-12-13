#pragma once

#include "switch_nce/types.hpp"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace switch_nce {

// Standard Horizon OS SVC numbers (AArch64)
namespace svc {
constexpr u16 kSetHeapSize          = 0x01;
constexpr u16 kSetMemoryPermission  = 0x02;
constexpr u16 kQueryMemory          = 0x06;
constexpr u16 kExitProcess          = 0x07;
constexpr u16 kCreateThread         = 0x08;
constexpr u16 kStartThread          = 0x09;
constexpr u16 kSleepThread          = 0x0B;
constexpr u16 kCloseHandle          = 0x16;
constexpr u16 kWaitSynchronization  = 0x18;
constexpr u16 kArbitrateLock        = 0x1A;
constexpr u16 kConnectToNamedPort   = 0x1F;
constexpr u16 kSendSyncRequest      = 0x21;
constexpr u16 kOutputDebugString    = 0x27;
constexpr u16 kGetInfo              = 0x29;
} // namespace svc

// Minimal CPU register frame passed from NCE trampoline to HLE SVC handler.
struct SvcContext {
    std::array<u64, 8> x{}; // X0..X7 (arguments and return values)
};

// Parsed Horizon OS CMIF (SFCI) IPC request view.
struct CmifRequest {
    u32 command_id = 0;
    std::vector<u8> raw_data;
    std::vector<u64> send_buffer_addrs;
    std::vector<u64> send_buffer_sizes;
    std::vector<u64> recv_buffer_addrs;
    std::vector<u64> recv_buffer_sizes;
};

struct CmifResponse {
    ResultCode result = kResultSuccess;
    std::vector<u8> raw_data;
    std::vector<Handle> move_handles;
};

class IServiceSession {
public:
    virtual ~IServiceSession() = default;
    virtual std::string Name() const = 0;
    virtual CmifResponse HandleCmif(const CmifRequest& req) = 0;
};

class HleKernel {
public:
    HleKernel();

    // Register a named Horizon OS service (e.g. "nvdrv", "vi:u", "hid").
    void RegisterServiceFactory(
        const std::string& service_name,
        std::function<std::shared_ptr<IServiceSession>()> factory);

    // Guest Thread-Local Storage (0x200 bytes per Switch thread; IPC cmd buffer lives at offset 0).
    u8* CurrentTlsBuffer() { return tls_buffer_.data(); }
    u64 CurrentTlsGuestAddr() const { return reinterpret_cast<u64>(tls_buffer_.data()); }

    // Main SVC dispatcher invoked by rewritten ARM64 `SVC #imm16` trampolines.
    void DispatchSvc(u16 svc_id, SvcContext& ctx);

    bool HasExited() const { return exited_; }
    const std::vector<std::string>& DebugLogs() const { return debug_logs_; }

    // Helper for constructing a valid CMIF SFCI packet inside TLS for testing/IPC.
    static void WriteCmifRequest(u8* tls_cmd_buf, u32 command_id, const void* payload, std::size_t payload_size);
    static ResultCode ReadCmifResponse(const u8* tls_cmd_buf, std::vector<u8>& out_payload, Handle* out_move_handle = nullptr);

private:
    Handle AllocateHandle(std::shared_ptr<IServiceSession> session);
    std::shared_ptr<IServiceSession> GetSession(Handle handle) const;

    alignas(64) std::array<u8, 0x200> tls_buffer_{};
    std::unordered_map<Handle, std::shared_ptr<IServiceSession>> handle_table_;
    std::unordered_map<std::string, std::function<std::shared_ptr<IServiceSession>()>> service_factories_;
    Handle next_handle_ = 0x100;
    bool exited_ = false;
    u64 heap_size_ = 0;
    std::vector<std::string> debug_logs_;
};

} // namespace switch_nce
