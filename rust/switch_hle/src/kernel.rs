//! Compact Horizon OS HLE Kernel (SVC dispatcher + handle table + service broker).

use std::collections::BTreeMap;

use crate::cmif::{
    parse_request, write_response, CmifResponse, RESULT_INVALID_ADDRESS, RESULT_INVALID_HANDLE,
    RESULT_NOT_FOUND, RESULT_SUCCESS, RESULT_UNIMPLEMENTED,
};
use crate::nro::{build_default_hbl_config, HomebrewConfigEntry};
use crate::services::{
    AppletManagerState, AudRenState, FspSrvState, GpuSubmitCallback, HidState, NvDrvState,
    ViDisplayState,
};

pub mod svc {
    pub const SET_HEAP_SIZE: u16 = 0x01;
    pub const EXIT_PROCESS: u16 = 0x07;
    pub const SLEEP_THREAD: u16 = 0x0B;
    pub const CLOSE_HANDLE: u16 = 0x16;
    pub const CONNECT_TO_NAMED_PORT: u16 = 0x1F;
    pub const SEND_SYNC_REQUEST: u16 = 0x21;
    pub const OUTPUT_DEBUG_STRING: u16 = 0x27;
    pub const GET_INFO: u16 = 0x29;
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServiceKind {
    Sm,
    NvDrv,
    ViUser,
    Hid,
    AppletOe,
    FspSrv,
    AudRen,
}

pub struct HleKernel {
    pub tls_buffer: Box<[u8; 0x200]>,
    pub hbl_config: Box<[HomebrewConfigEntry; 4]>,
    handles: BTreeMap<u32, ServiceKind>,
    next_handle: u32,
    pub exited: bool,
    pub heap_size: u64,
    pub nvdrv: NvDrvState,
    pub vi: ViDisplayState,
    pub hid: HidState,
    pub applet: AppletManagerState,
    pub fsp: FspSrvState,
    pub audren: AudRenState,
}

impl HleKernel {
    pub fn new() -> Self {
        let hbl_config = Box::new(build_default_hbl_config(
            0xFFFF_8000,
            0x2_0000_0000,
            64 * 1024 * 1024,
        ));
        Self {
            tls_buffer: Box::new([0u8; 0x200]),
            hbl_config,
            handles: BTreeMap::new(),
            next_handle: 0x100,
            exited: false,
            heap_size: 0,
            nvdrv: NvDrvState::new(),
            vi: ViDisplayState::new(),
            hid: HidState::new(),
            applet: AppletManagerState::new(),
            fsp: FspSrvState,
            audren: AudRenState::new(),
        }
    }

    pub fn set_gpu_submit_callback(
        &mut self,
        cb: Option<GpuSubmitCallback>,
        user_data: *mut core::ffi::c_void,
    ) {
        self.nvdrv.submit_cb = cb;
        self.nvdrv.submit_user_data = user_data;
    }

    fn alloc_handle(&mut self, kind: ServiceKind) -> u32 {
        let h = self.next_handle;
        self.next_handle += 1;
        self.handles.insert(h, kind);
        h
    }

    pub fn dispatch_svc(&mut self, svc_id: u16, regs: &mut [u64; 8]) {
        match svc_id {
            svc::SET_HEAP_SIZE => {
                self.heap_size = regs[1];
                regs[0] = RESULT_SUCCESS as u64;
                regs[1] = 0x2_0000_0000;
            }
            svc::EXIT_PROCESS => {
                self.exited = true;
                regs[0] = RESULT_SUCCESS as u64;
            }
            svc::SLEEP_THREAD => {
                let ns = regs[0] as i64;
                if ns > 0 {
                    std::thread::sleep(std::time::Duration::from_nanos(ns as u64));
                } else {
                    std::thread::yield_now();
                }
                regs[0] = RESULT_SUCCESS as u64;
            }
            svc::CLOSE_HANDLE => {
                let h = regs[0] as u32;
                regs[0] = if self.handles.remove(&h).is_some() {
                    RESULT_SUCCESS
                } else {
                    RESULT_INVALID_HANDLE
                } as u64;
            }
            svc::CONNECT_TO_NAMED_PORT => {
                let ptr = regs[1] as *const u8;
                if ptr.is_null() {
                    regs[0] = RESULT_INVALID_ADDRESS as u64;
                    return;
                }
                let name = unsafe { read_cstr_bounded(ptr, 16) };
                if name == "sm:" {
                    let h = self.alloc_handle(ServiceKind::Sm);
                    regs[0] = RESULT_SUCCESS as u64;
                    regs[1] = h as u64;
                } else {
                    regs[0] = RESULT_NOT_FOUND as u64;
                }
            }
            svc::SEND_SYNC_REQUEST => {
                let h = regs[0] as u32;
                let Some(&kind) = self.handles.get(&h) else {
                    regs[0] = RESULT_INVALID_HANDLE as u64;
                    return;
                };
                let resp = match parse_request(self.tls_buffer.as_slice()) {
                    Err(e) => CmifResponse::err(e),
                    Ok(req) => match kind {
                        ServiceKind::Sm => match req.command_id {
                            0 => CmifResponse::ok(),
                            1 => {
                                let end = req
                                    .payload
                                    .iter()
                                    .position(|&b| b == 0)
                                    .unwrap_or(req.payload.len());
                                let svc_name =
                                    core::str::from_utf8(&req.payload[..end]).unwrap_or("");
                                let target = match svc_name {
                                    "nvdrv" | "nvdrv:a" | "nvdrv:s" | "nvdrv:t" => Some(ServiceKind::NvDrv),
                                    "vi:u" | "vi:m" | "vi:s" => Some(ServiceKind::ViUser),
                                    "hid" => Some(ServiceKind::Hid),
                                    "appletOE" | "appletAE" => Some(ServiceKind::AppletOe),
                                    "fsp-srv" => Some(ServiceKind::FspSrv),
                                    "audren:u" => Some(ServiceKind::AudRen),
                                    _ => None,
                                };
                                match target {
                                    Some(k) => CmifResponse::with_handle(self.alloc_handle(k)),
                                    None => CmifResponse::err(RESULT_NOT_FOUND),
                                }
                            }
                            _ => CmifResponse::err(RESULT_UNIMPLEMENTED),
                        },
                        ServiceKind::NvDrv => self.nvdrv.handle_cmif(&req),
                        ServiceKind::ViUser => self.vi.handle_cmif(&req),
                        ServiceKind::Hid => self.hid.handle_cmif(&req),
                        ServiceKind::AppletOe => self.applet.handle_cmif(&req),
                        ServiceKind::FspSrv => self.fsp.handle_cmif(&req),
                        ServiceKind::AudRen => self.audren.handle_cmif(&req),
                    },
                };
                write_response(self.tls_buffer.as_mut_slice(), &resp);
                regs[0] = RESULT_SUCCESS as u64;
            }
            svc::OUTPUT_DEBUG_STRING => {
                regs[0] = RESULT_SUCCESS as u64;
            }
            svc::GET_INFO => {
                regs[0] = RESULT_SUCCESS as u64;
                regs[1] = if regs[1] == 6 {
                    3u64 * 1024 * 1024 * 1024
                } else {
                    0
                };
            }
            _ => {
                regs[0] = RESULT_UNIMPLEMENTED as u64;
            }
        }
    }
}

unsafe fn read_cstr_bounded<'a>(ptr: *const u8, max_len: usize) -> &'a str {
    let mut len = 0;
    while len < max_len && *ptr.add(len) != 0 {
        len += 1;
    }
    let slice = core::slice::from_raw_parts(ptr, len);
    core::str::from_utf8(slice).unwrap_or("")
}
