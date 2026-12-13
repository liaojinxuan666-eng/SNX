//! Low-memory Horizon OS HLE services:
//! - `nvdrv` (/dev/nvmap, /dev/nvhost-as-gpu, /dev/nvhost-gpu) forwarding GPFIFO to C++ Vulkan 1.3
//! - `vi:u`  (Display / Layer / BufferQueue stub)
//! - `hid`   (Shared-memory controller state stub)

use std::collections::BTreeMap;

use crate::cmif::{CmifRequest, CmifResponse, RESULT_UNIMPLEMENTED};

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct GpfifoEntryFfi {
    pub gpu_va: u64,
    pub word_count: u32,
    pub _pad: u32,
}

pub type GpuSubmitCallback =
    extern "C" fn(user_data: *mut core::ffi::c_void, entries: *const GpfifoEntryFfi, count: usize) -> i32;

pub struct NvDrvState {
    next_fd: i32,
    open_fds: BTreeMap<i32, &'static str>,
    pub submit_cb: Option<GpuSubmitCallback>,
    pub submit_user_data: *mut core::ffi::c_void,
}

impl NvDrvState {
    pub fn new() -> Self {
        Self {
            next_fd: 1,
            open_fds: BTreeMap::new(),
            submit_cb: None,
            submit_user_data: core::ptr::null_mut(),
        }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        match req.command_id {
            // Command 0: Open(device_path) -> (fd: i32, nv_err: u32)
            0 => {
                let path_end = req.payload.iter().position(|&b| b == 0).unwrap_or(req.payload.len());
                let path = core::str::from_utf8(&req.payload[..path_end]).unwrap_or("");
                let tag: &'static str = match path {
                    "/dev/nvmap" => "nvmap",
                    "/dev/nvhost-as-gpu" => "nvhost-as-gpu",
                    "/dev/nvhost-gpu" => "nvhost-gpu",
                    "/dev/nvhost-ctrl" => "nvhost-ctrl",
                    _ => "unknown",
                };
                let fd = self.next_fd;
                self.next_fd += 1;
                self.open_fds.insert(fd, tag);

                let mut resp = CmifResponse::ok();
                resp.push_bytes(&fd.to_le_bytes());
                resp.push_bytes(&0u32.to_le_bytes()); // NV_SUCCESS
                resp
            }
            // Command 1: Ioctl(fd: i32, ioctl_cmd: u32, ...) -> (nv_err: u32)
            1 => {
                // If caller submits packed GpfifoEntryFfi records in payload[8..], forward straight to Vulkan 1.3
                if req.payload.len() >= 8 + core::mem::size_of::<GpfifoEntryFfi>() {
                    let ioctl_cmd = u32::from_le_bytes(req.payload[4..8].try_into().unwrap());
                    // NVGPU_IOCTL_CHANNEL_SUBMIT_GPFIFO (0xC0184808 / 0xC018481B)
                    if (ioctl_cmd & 0xFF) == 0x08 || (ioctl_cmd & 0xFF) == 0x1B {
                        if let Some(cb) = self.submit_cb {
                            let entry_bytes = &req.payload[8..];
                            let count = entry_bytes.len() / core::mem::size_of::<GpfifoEntryFfi>();
                            let ptr = entry_bytes.as_ptr() as *const GpfifoEntryFfi;
                            let _ = cb(self.submit_user_data, ptr, count);
                        }
                    }
                }
                let mut resp = CmifResponse::ok();
                resp.push_bytes(&0u32.to_le_bytes());
                resp
            }
            // Command 2: Close(fd: i32) -> (nv_err: u32)
            2 => {
                if req.payload.len() >= 4 {
                    let fd = i32::from_le_bytes(req.payload[0..4].try_into().unwrap());
                    self.open_fds.remove(&fd);
                }
                let mut resp = CmifResponse::ok();
                resp.push_bytes(&0u32.to_le_bytes());
                resp
            }
            _ => CmifResponse::err(RESULT_UNIMPLEMENTED),
        }
    }
}

pub struct ViDisplayState {
    pub display_id: u64,
    pub layer_id: u64,
}

impl ViDisplayState {
    pub fn new() -> Self {
        Self {
            display_id: 1,
            layer_id: 1,
        }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            1010 => resp.push_bytes(&self.display_id.to_le_bytes()), // OpenDisplay
            2020 => resp.push_bytes(&self.layer_id.to_le_bytes()),   // OpenLayer
            _ => {}
        }
        resp
    }
}

pub struct HidState {
    pub buttons_mask: u64,
}

impl HidState {
    pub fn new() -> Self {
        Self { buttons_mask: 0 }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        if req.command_id == 0 {
            resp.push_bytes(&self.buttons_mask.to_le_bytes());
        }
        resp
    }
}
