//! Low-memory Horizon OS HLE services:
//! - `nvdrv`     (/dev/nvmap, /dev/nvhost-as-gpu, /dev/nvhost-gpu) -> C++ Vulkan 1.3 GPFIFO
//! - `vi:u`      (Display / Layer / BufferQueue)
//! - `hid`       (0x40000 SharedMemory controller state)
//! - `appletOE`  (Applet Manager lifecycle)
//! - `fsp-srv`   (File System Proxy minimal stub)
//! - `audren:u`  (Audio Renderer sync stub to prevent boot deadlocks)

use std::collections::BTreeMap;

use crate::cmif::{CmifRequest, CmifResponse, RESULT_UNIMPLEMENTED};
use crate::hid_shm::HidSharedMemory;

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
                resp.push_bytes(&0u32.to_le_bytes());
                resp
            }
            1 => {
                if req.payload.len() >= 8 + core::mem::size_of::<GpfifoEntryFfi>() {
                    let ioctl_cmd = u32::from_le_bytes(req.payload[4..8].try_into().unwrap());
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
    pub width: u32,
    pub height: u32,
}

impl ViDisplayState {
    pub fn new() -> Self {
        Self { display_id: 1, layer_id: 1, width: 1280, height: 720 }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            1010 => resp.push_bytes(&self.display_id.to_le_bytes()),
            1102 => {
                resp.push_bytes(&(self.width as u64).to_le_bytes());
                resp.push_bytes(&(self.height as u64).to_le_bytes());
            }
            2020 => resp.push_bytes(&self.layer_id.to_le_bytes()),
            _ => {}
        }
        resp
    }
}

pub struct AppletManagerState {
    pub focus_state: u8,
}

impl AppletManagerState {
    pub fn new() -> Self {
        Self { focus_state: 1 }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            9  => resp.push_bytes(&[self.focus_state, 0, 0, 0]),
            60 => resp.push_bytes(&0u32.to_le_bytes()),
            61 => resp.push_bytes(&0u32.to_le_bytes()),
            _  => {}
        }
        resp
    }
}

pub struct FspSrvState;

impl FspSrvState {
    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            1 => {} // SetCurrentProcess
            _ => {}
        }
        resp
    }
}

pub struct AudRenState {
    pub sample_rate: u32,
    pub voice_count: u32,
}

impl AudRenState {
    pub fn new() -> Self {
        Self { sample_rate: 48000, voice_count: 24 }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            1 => resp.push_bytes(&0x10000u64.to_le_bytes()), // GetWorkBufferSize
            _ => {}
        }
        resp
    }
}

pub struct HidState {
    pub buttons_mask: u64,
    pub shmem: HidSharedMemory,
}

impl HidState {
    pub fn new() -> Self {
        Self { buttons_mask: 0, shmem: HidSharedMemory::new() }
    }

    pub fn set_buttons(&mut self, mask: u64) {
        self.buttons_mask = mask;
        self.shmem.write_buttons(mask);
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        if req.command_id == 0 {
            resp.push_bytes(&(self.shmem.as_ptr() as u64).to_le_bytes());
        }
        resp
    }
}
