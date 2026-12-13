#include "switch_nce/hle_kernel.hpp"

#include <chrono>
#include <cstring>
#include <thread>

namespace switch_nce {

namespace {

constexpr u32 kSfciMagic = 0x49434653u; // "SFCI"
constexpr u32 kSfcoMagic = 0x4F434653u; // "SFCO"

class SmServiceSession final : public IServiceSession {
public:
    using LookupFn = std::function<Handle(const std::string&)>;
    explicit SmServiceSession(LookupFn lookup) : lookup_(std::move(lookup)) {}

    std::string Name() const override { return "sm:"; }

    CmifResponse HandleCmif(const CmifRequest& req) override {
        CmifResponse resp{};
        if (req.command_id == 0) { // Initialize
            resp.result = kResultSuccess;
            return resp;
        }
        if (req.command_id == 1) { // GetService
            std::string service_name;
            for (u8 ch : req.raw_data) {
                if (ch == 0) break;
                service_name.push_back(static_cast<char>(ch));
            }
            const Handle h = lookup_(service_name);
            if (h == 0) {
                resp.result = kResultNotFound;
                return resp;
            }
            resp.result = kResultSuccess;
            resp.move_handles.push_back(h);
            return resp;
        }
        resp.result = kResultUnimplemented;
        return resp;
    }

private:
    LookupFn lookup_;
};

} // namespace

HleKernel::HleKernel() {
    RegisterServiceFactory("sm:", [this]() {
        return std::make_shared<SmServiceSession>([this](const std::string& svc_name) -> Handle {
            auto it = service_factories_.find(svc_name);
            if (it == service_factories_.end()) return 0;
            return AllocateHandle(it->second());
        });
    });
}

void HleKernel::RegisterServiceFactory(
    const std::string& service_name,
    std::function<std::shared_ptr<IServiceSession>()> factory) {
    service_factories_[service_name] = std::move(factory);
}

Handle HleKernel::AllocateHandle(std::shared_ptr<IServiceSession> session) {
    const Handle h = next_handle_++;
    handle_table_[h] = std::move(session);
    return h;
}

std::shared_ptr<IServiceSession> HleKernel::GetSession(Handle handle) const {
    auto it = handle_table_.find(handle);
    return it == handle_table_.end() ? nullptr : it->second;
}

void HleKernel::WriteCmifRequest(u8* tls_cmd_buf, u32 command_id, const void* payload, std::size_t payload_size) {
    std::memset(tls_cmd_buf, 0, 0x100);
    // Simplified Horizon OS CMIF header at offset 0:
    // [0x00] type=4 (Request), [0x04] raw_data_words, [0x10] SFCI magic, [0x18] command_id, [0x20] payload
    const u32 word0 = 4u; // CMIF Request
    const u32 raw_words = static_cast<u32>((16 + payload_size + 3) / 4);
    std::memcpy(tls_cmd_buf + 0x00, &word0, sizeof(u32));
    std::memcpy(tls_cmd_buf + 0x04, &raw_words, sizeof(u32));
    std::memcpy(tls_cmd_buf + 0x10, &kSfciMagic, sizeof(u32));
    std::memcpy(tls_cmd_buf + 0x18, &command_id, sizeof(u32));
    if (payload && payload_size > 0) {
        std::memcpy(tls_cmd_buf + 0x20, payload, payload_size);
    }
}

ResultCode HleKernel::ReadCmifResponse(const u8* tls_cmd_buf, std::vector<u8>& out_payload, Handle* out_move_handle) {
    u32 magic = 0;
    std::memcpy(&magic, tls_cmd_buf + 0x10, sizeof(u32));
    if (magic != kSfcoMagic) {
        return kResultInvalidAddress;
    }
    u32 raw_res = 0;
    std::memcpy(&raw_res, tls_cmd_buf + 0x18, sizeof(u32));
    u32 payload_len = 0;
    std::memcpy(&payload_len, tls_cmd_buf + 0x1C, sizeof(u32));
    if (payload_len > 0 && payload_len <= 0xC0) {
        out_payload.resize(payload_len);
        std::memcpy(out_payload.data(), tls_cmd_buf + 0x20, payload_len);
    } else {
        out_payload.clear();
    }
    if (out_move_handle) {
        std::memcpy(out_move_handle, tls_cmd_buf + 0x08, sizeof(Handle));
    }
    return ResultCode{raw_res};
}

void HleKernel::DispatchSvc(u16 svc_id, SvcContext& ctx) {
    switch (svc_id) {
        case svc::kSetHeapSize: {
            heap_size_ = ctx.x[1];
            ctx.x[0] = kResultSuccess.raw;
            ctx.x[1] = 0x200000000ULL; // Virtual guest heap base
            break;
        }
        case svc::kExitProcess: {
            exited_ = true;
            ctx.x[0] = kResultSuccess.raw;
            break;
        }
        case svc::kSleepThread: {
            const s64 ns = static_cast<s64>(ctx.x[0]);
            if (ns > 0) {
                std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
            } else {
                std::this_thread::yield();
            }
            ctx.x[0] = kResultSuccess.raw;
            break;
        }
        case svc::kCloseHandle: {
            const Handle h = static_cast<Handle>(ctx.x[0]);
            const auto erased = handle_table_.erase(h);
            ctx.x[0] = (erased > 0 ? kResultSuccess : kResultInvalidHandle).raw;
            break;
        }
        case svc::kConnectToNamedPort: {
            const char* port_name = reinterpret_cast<const char*>(ctx.x[1]);
            if (!port_name) {
                ctx.x[0] = kResultInvalidAddress.raw;
                break;
            }
            auto it = service_factories_.find(port_name);
            if (it == service_factories_.end()) {
                ctx.x[0] = kResultNotFound.raw;
                break;
            }
            const Handle h = AllocateHandle(it->second());
            ctx.x[0] = kResultSuccess.raw;
            ctx.x[1] = h;
            break;
        }
        case svc::kSendSyncRequest: {
            const Handle h = static_cast<Handle>(ctx.x[0]);
            auto session = GetSession(h);
            if (!session) {
                ctx.x[0] = kResultInvalidHandle.raw;
                break;
            }

            u32 sfci_magic = 0;
            u32 raw_words = 0;
            u32 command_id = 0;
            std::memcpy(&raw_words, tls_buffer_.data() + 0x04, sizeof(u32));
            std::memcpy(&sfci_magic, tls_buffer_.data() + 0x10, sizeof(u32));
            std::memcpy(&command_id, tls_buffer_.data() + 0x18, sizeof(u32));
            if (sfci_magic != kSfciMagic) {
                ctx.x[0] = kResultInvalidAddress.raw;
                break;
            }

            CmifRequest req{};
            req.command_id = command_id;
            const std::size_t payload_bytes = raw_words > 4 ? (raw_words - 4) * 4 : 0;
            if (payload_bytes > 0 && payload_bytes <= 0xC0) {
                req.raw_data.resize(payload_bytes);
                std::memcpy(req.raw_data.data(), tls_buffer_.data() + 0x20, payload_bytes);
            }

            const CmifResponse resp = session->HandleCmif(req);
            std::memset(tls_buffer_.data(), 0, 0x100);
            if (!resp.move_handles.empty()) {
                std::memcpy(tls_buffer_.data() + 0x08, &resp.move_handles[0], sizeof(Handle));
            }
            std::memcpy(tls_buffer_.data() + 0x10, &kSfcoMagic, sizeof(u32));
            std::memcpy(tls_buffer_.data() + 0x18, &resp.result.raw, sizeof(u32));
            const u32 resp_len = static_cast<u32>(resp.raw_data.size());
            std::memcpy(tls_buffer_.data() + 0x1C, &resp_len, sizeof(u32));
            if (!resp.raw_data.empty() && resp.raw_data.size() <= 0xC0) {
                std::memcpy(tls_buffer_.data() + 0x20, resp.raw_data.data(), resp.raw_data.size());
            }

            ctx.x[0] = kResultSuccess.raw;
            break;
        }
        case svc::kOutputDebugString: {
            const char* str = reinterpret_cast<const char*>(ctx.x[0]);
            const std::size_t len = static_cast<std::size_t>(ctx.x[1]);
            if (str && len > 0) {
                debug_logs_.emplace_back(str, len);
            }
            ctx.x[0] = kResultSuccess.raw;
            break;
        }
        case svc::kGetInfo: {
            const u32 info_id = static_cast<u32>(ctx.x[1]);
            ctx.x[0] = kResultSuccess.raw;
            if (info_id == 6) { // TotalMemorySize
                ctx.x[1] = 3ULL * 1024 * 1024 * 1024; // 3GB Switch game budget
            } else {
                ctx.x[1] = 0;
            }
            break;
        }
        default: {
            ctx.x[0] = kResultUnimplemented.raw;
            break;
        }
    }
}

} // namespace switch_nce
