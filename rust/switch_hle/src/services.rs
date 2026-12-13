//! Low-memory Horizon OS HLE services:
//! - `nvdrv`     (/dev/nvmap handle table, /dev/nvhost-as-gpu, /dev/nvhost-gpu -> Vulkan 1.3 GPFIFO)
//! - `vi:u`      (Display / Layer / lazy 1280x720 RGBA8 Framebuffer Queue)
//! - `hid`       (0x40000 SharedMemory controller state)
//! - `appletOE`  (Applet Manager lifecycle)
//! - `fsp-srv`   (File System Proxy minimal stub)
//! - `audren:u`  (Audio Renderer sync stub)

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

#[derive(Debug, Clone, Copy)]
pub struct NvMapObject {
    pub id: u32,
    pub size: u32,
    pub address: u64,
}

pub struct NvDrvState {
    next_fd: i32,
    next_nvmap_id: u32,
    open_fds: BTreeMap<i32, &'static str>,
    nvmap_handles: BTreeMap<u32, NvMapObject>,
    pub submit_cb: Option<GpuSubmitCallback>,
    pub submit_user_data: *mut core::ffi::c_void,
}

impl NvDrvState {
    pub fn new() -> Self {
        Self {
            next_fd: 1,
            next_nvmap_id: 1,
            open_fds: BTreeMap::new(),
            nvmap_handles: BTreeMap::new(),
            submit_cb: None,
            submit_user_data: core::ptr::null_mut(),
        }
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        match req.command_id {
            0 => {
                // Open(path) -> fd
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
                // Ioctl(fd, ioctl_cmd, ...)
                let mut resp = CmifResponse::ok();
                if req.payload.len() >= 8 {
                    let fd = i32::from_le_bytes([req.payload[0], req.payload[1], req.payload[2], req.payload[3]]);
                    let ioctl_cmd = u32::from_le_bytes([req.payload[4], req.payload[5], req.payload[6], req.payload[7]]);
                    let dev = self.open_fds.get(&fd).copied().unwrap_or("");

                    if dev == "nvmap" {
                        match ioctl_cmd & 0xFF {
                            0x01 => {
                                // NVMAP_IOC_CREATE
                                let size = if req.payload.len() >= 12 {
                                    u32::from_le_bytes([req.payload[8], req.payload[9], req.payload[10], req.payload[11]])
                                } else {
                                    0
                                };
                                let id = self.next_nvmap_id;
                                self.next_nvmap_id += 1;
                                self.nvmap_handles.insert(id, NvMapObject { id, size, address: 0 });
                                resp.push_bytes(&0u32.to_le_bytes()); // nv_err = 0
                                resp.push_bytes(&id.to_le_bytes());
                                return resp;
                            }
                            0x04 => {
                                // NVMAP_IOC_ALLOC
                                if req.payload.len() >= 24 {
                                    let id = u32::from_le_bytes([req.payload[8], req.payload[9], req.payload[10], req.payload[11]]);
                                    let addr = u64::from_le_bytes([
                                        req.payload[16], req.payload[17], req.payload[18], req.payload[19],
                                        req.payload[20], req.payload[21], req.payload[22], req.payload[23],
                                    ]);
                                    if let Some(obj) = self.nvmap_handles.get_mut(&id) {
                                        obj.address = addr;
                                    }
                                }
                                resp.push_bytes(&0u32.to_le_bytes());
                                return resp;
                            }
                            _ => {}
                        }
                    } else if ((ioctl_cmd & 0xFF) == 0x08 || (ioctl_cmd & 0xFF) == 0x1B)
                        && req.payload.len() >= 8 + core::mem::size_of::<GpfifoEntryFfi>()
                    {
                        if let Some(cb) = self.submit_cb {
                            let entry_bytes = &req.payload[8..];
                            let count = entry_bytes.len() / core::mem::size_of::<GpfifoEntryFfi>();
                            let ptr = entry_bytes.as_ptr() as *const GpfifoEntryFfi;
                            let _ = cb(self.submit_user_data, ptr, count);
                        }
                    }
                }
                resp.push_bytes(&0u32.to_le_bytes());
                resp
            }
            2 => {
                if req.payload.len() >= 4 {
                    let fd = i32::from_le_bytes([req.payload[0], req.payload[1], req.payload[2], req.payload[3]]);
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
    pub framebuffer: Vec<u8>,
}

impl ViDisplayState {
    pub fn new() -> Self {
        Self {
            display_id: 1,
            layer_id: 1,
            width: 1280,
            height: 720,
            framebuffer: Vec::new(), // Lazy-allocated only when a guest/demo writes pixels
        }
    }

    pub fn ensure_framebuffer(&mut self) -> *mut u8 {
        let needed = (self.width as usize) * (self.height as usize) * 4;
        if self.framebuffer.len() != needed {
            self.framebuffer.resize(needed, 0);
        }
        self.framebuffer.as_mut_ptr()
    }

    pub fn handle_cmif(&mut self, req: &CmifRequest<'_>) -> CmifResponse {
        let mut resp = CmifResponse::ok();
        match req.command_id {
            1010 => resp.push_bytes(&self.display_id.to_le_bytes()), // OpenDisplay
            1102 => {
                // GetDisplayResolution
                resp.push_bytes(&(self.width as u64).to_le_bytes());
                resp.push_bytes(&(self.height as u64).to_le_bytes());
            }
            2020 => resp.push_bytes(&self.layer_id.to_le_bytes()), // OpenLayer
            2021 => {} // CloseLayer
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
        let resp = CmifResponse::ok();
        let _ = req.command_id;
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
