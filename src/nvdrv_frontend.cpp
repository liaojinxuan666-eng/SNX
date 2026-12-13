#include "switch_nce/nvdrv_frontend.hpp"

#include <cstring>

namespace switch_nce {

namespace {

float BitsToFloat(u32 bits) {
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
}

} // namespace

MaxwellCommandProcessor::MaxwellCommandProcessor(std::shared_ptr<IGpuBackend> backend)
    : backend_(std::move(backend)) {}

void MaxwellCommandProcessor::MapGpuMemory(u64 gpu_va, const u8* host_ptr, std::size_t size) {
    mappings_.push_back({gpu_va, host_ptr, size});
}

const u8* MaxwellCommandProcessor::ResolveGpuVa(u64 gpu_va, std::size_t bytes_needed) const {
    for (const auto& m : mappings_) {
        if (gpu_va >= m.gpu_va && (gpu_va + bytes_needed) <= (m.gpu_va + m.size)) {
            return m.host_ptr + (gpu_va - m.gpu_va);
        }
    }
    return nullptr;
}

void MaxwellCommandProcessor::ExecuteMethod(u32 method, u32 argument) {
    switch (method) {
        case maxwell3d::kClearColorR:
            pending_clear_.r = BitsToFloat(argument);
            break;
        case maxwell3d::kClearColorG:
            pending_clear_.g = BitsToFloat(argument);
            break;
        case maxwell3d::kClearColorB:
            pending_clear_.b = BitsToFloat(argument);
            break;
        case maxwell3d::kClearColorA:
            pending_clear_.a = BitsToFloat(argument);
            break;
        case maxwell3d::kClearBuffers:
            if (backend_) backend_->CmdClearColor(pending_clear_);
            break;
        case maxwell3d::kShaderProgram0:
            if (backend_) backend_->CmdBindShader({0, 0, argument});
            break;
        case maxwell3d::kShaderProgram4:
            if (backend_) backend_->CmdBindShader({1, 0, argument});
            break;
        case maxwell3d::kVertexBeginGl:
            pending_draw_.topology = argument & 0xFFFFu;
            break;
        case maxwell3d::kDrawVertexFirst:
            pending_draw_.vertex_first = argument;
            break;
        case maxwell3d::kDrawVertexCount:
            pending_draw_.vertex_count = argument;
            break;
        case maxwell3d::kVertexEndGl:
            if (backend_) backend_->CmdDrawArrays(pending_draw_);
            break;
        default:
            break;
    }
}

bool MaxwellCommandProcessor::SubmitGpfifo(const std::vector<GpfifoEntry>& entries) {
    if (backend_) backend_->BeginFrame();

    for (const auto& entry : entries) {
        const std::size_t byte_len = static_cast<std::size_t>(entry.word_count) * sizeof(u32);
        const u8* raw = ResolveGpuVa(entry.gpu_va, byte_len);
        if (!raw) return false;

        std::size_t i = 0;
        while (i < entry.word_count) {
            u32 header = 0;
            std::memcpy(&header, raw + i * sizeof(u32), sizeof(u32));
            ++i;

            // Standard Nvidia Tegra X1 DMA Pushbuffer Header:
            // [31:29] mode: 1=Increasing, 3=NonIncreasing, 4=InlineData, 5=IncreaseOnce
            // [28:16] count (or inline data)
            // [12:0]  method offset
            const u32 mode   = (header >> 29) & 0x7u;
            const u32 count  = (header >> 16) & 0x1FFFu;
            const u32 method = header & 0x1FFFu;

            if (mode == 4) { // InlineData
                ExecuteMethod(method, count);
                continue;
            }

            if (i + count > entry.word_count) return false;

            u32 cur_method = method;
            for (u32 arg_idx = 0; arg_idx < count; ++arg_idx) {
                u32 arg = 0;
                std::memcpy(&arg, raw + (i + arg_idx) * sizeof(u32), sizeof(u32));
                ExecuteMethod(cur_method, arg);
                if (mode == 1) {
                    ++cur_method; // Increasing
                } else if (mode == 5 && arg_idx == 0) {
                    ++cur_method; // IncreaseOnce
                }
            }
            i += count;
        }
    }

    if (backend_) backend_->EndFrameAndPresent({1280, 720, 0});
    return true;
}

NvDrvServiceSession::NvDrvServiceSession(std::shared_ptr<MaxwellCommandProcessor> processor)
    : processor_(std::move(processor)) {}

CmifResponse NvDrvServiceSession::HandleCmif(const CmifRequest& req) {
    CmifResponse resp{};
    // Command 0: Open(device_path) -> (s32 fd, u32 err)
    if (req.command_id == 0) {
        std::string dev_path;
        for (u8 c : req.raw_data) {
            if (c == 0) break;
            dev_path.push_back(static_cast<char>(c));
        }
        const s32 fd = next_fd_++;
        open_fds_[fd] = dev_path;
        resp.raw_data.resize(8, 0);
        std::memcpy(resp.raw_data.data(), &fd, sizeof(s32));
        return resp;
    }
    // Command 1: Ioctl(s32 fd, u32 ioctl_cmd) -> (u32 err)
    if (req.command_id == 1) {
        resp.raw_data.resize(4, 0); // NV_SUCCESS = 0
        return resp;
    }
    // Command 2: Close(s32 fd)
    if (req.command_id == 2 && req.raw_data.size() >= sizeof(s32)) {
        s32 fd = 0;
        std::memcpy(&fd, req.raw_data.data(), sizeof(s32));
        open_fds_.erase(fd);
        resp.raw_data.resize(4, 0);
        return resp;
    }
    resp.result = kResultUnimplemented;
    return resp;
}

} // namespace switch_nce
