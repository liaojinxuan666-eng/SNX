//! C FFI surface exposing the low-memory Rust HLE core to the C++20/ObjC++ hot path.

pub mod cmif;
pub mod kernel;
pub mod nso;
pub mod services;

use core::ffi::c_void;
use kernel::HleKernel;
use services::GpuSubmitCallback;

#[repr(C)]
pub struct NsoLayoutFfi {
    pub text_offset: usize,
    pub text_size: usize,
    pub ro_offset: usize,
    pub ro_size: usize,
    pub data_offset: usize,
    pub data_size: usize,
    pub bss_size: usize,
    pub image_span: usize,
}

#[no_mangle]
pub extern "C" fn switch_hle_create() -> *mut HleKernel {
    Box::into_raw(Box::new(HleKernel::new()))
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_destroy(kernel: *mut HleKernel) {
    if !kernel.is_null() {
        drop(Box::from_raw(kernel));
    }
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_tls_ptr(kernel: *mut HleKernel) -> *mut u8 {
    if kernel.is_null() {
        return core::ptr::null_mut();
    }
    (*kernel).tls_buffer.as_mut_ptr()
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_set_gpu_submit_cb(
    kernel: *mut HleKernel,
    cb: Option<GpuSubmitCallback>,
    user_data: *mut c_void,
) {
    if !kernel.is_null() {
        (*kernel).set_gpu_submit_callback(cb, user_data);
    }
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_dispatch_svc(
    kernel: *mut HleKernel,
    svc_id: u16,
    regs_x0_x7: *mut u64,
) {
    if kernel.is_null() || regs_x0_x7.is_null() {
        return;
    }
    let regs = &mut *(regs_x0_x7 as *mut [u64; 8]);
    (*kernel).dispatch_svc(svc_id, regs);
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_probe_nso_span(
    file_data: *const u8,
    file_size: usize,
    out_layout: *mut NsoLayoutFfi,
) -> i32 {
    if file_data.is_null() || out_layout.is_null() {
        return -1;
    }
    let slice = core::slice::from_raw_parts(file_data, file_size);
    match nso::parse_header(slice) {
        Ok(meta) => {
            (*out_layout) = NsoLayoutFfi {
                text_offset: meta.text.memory_offset as usize,
                text_size: meta.text.decompressed_size as usize,
                ro_offset: meta.ro.memory_offset as usize,
                ro_size: meta.ro.decompressed_size as usize,
                data_offset: meta.data.memory_offset as usize,
                data_size: meta.data.decompressed_size as usize,
                bss_size: meta.bss_size as usize,
                image_span: nso::compute_image_span(&meta),
            };
            0
        }
        Err(_) => -2,
    }
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_load_nso_into(
    file_data: *const u8,
    file_size: usize,
    dst_rw: *mut u8,
    dst_size: usize,
) -> i32 {
    if file_data.is_null() || dst_rw.is_null() {
        return -1;
    }
    let src = core::slice::from_raw_parts(file_data, file_size);
    let dst = core::slice::from_raw_parts_mut(dst_rw, dst_size);
    match nso::load_into_buffer(src, dst) {
        Ok(_) => 0,
        Err(_) => -3,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_sm_to_nvdrv_ipc() {
        let mut k = HleKernel::new();
        let port = b"sm:\0";
        let mut regs = [0u64; 8];
        regs[1] = port.as_ptr() as u64;
        k.dispatch_svc(kernel::svc::CONNECT_TO_NAMED_PORT, &mut regs);
        assert_eq!(regs[0], 0);
        let sm_handle = regs[1];

        // Request "nvdrv" via CMIF GetService (cmd 1)
        let tls = k.tls_buffer.as_mut_slice();
        tls[0x04..0x08].copy_from_slice(&6u32.to_le_bytes());
        tls[0x10..0x14].copy_from_slice(&cmif::SFCI_MAGIC.to_le_bytes());
        tls[0x18..0x1C].copy_from_slice(&1u32.to_le_bytes());
        tls[0x20..0x26].copy_from_slice(b"nvdrv\0");

        let mut req_regs = [0u64; 8];
        req_regs[0] = sm_handle;
        k.dispatch_svc(kernel::svc::SEND_SYNC_REQUEST, &mut req_regs);
        assert_eq!(req_regs[0], 0);
        let nv_handle = u32::from_le_bytes(k.tls_buffer[0x08..0x0C].try_into().unwrap());
        assert!(nv_handle >= 0x100);
    }
}
