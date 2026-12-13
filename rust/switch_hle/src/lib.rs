//! C FFI surface exposing the low-memory Rust HLE core (NSO0 + NRO0 + HID + Kernel) to iOS.

pub mod cmif;
pub mod hid_shm;
pub mod kernel;
pub mod nro;
pub mod nso;
pub mod services;

use core::ffi::c_void;
use kernel::HleKernel;
use services::GpuSubmitCallback;

#[repr(C)]
pub struct BinaryLayoutFfi {
    pub is_nro: u32,
    pub _pad: u32,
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
pub unsafe extern "C" fn switch_hle_hbl_config_ptr(kernel: *mut HleKernel) -> *const c_void {
    if kernel.is_null() {
        return core::ptr::null();
    }
    (*kernel).hbl_config.as_ptr() as *const c_void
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
pub unsafe extern "C" fn switch_hle_set_hid_buttons(kernel: *mut HleKernel, buttons_mask: u64) {
    if !kernel.is_null() {
        (*kernel).hid.set_buttons(buttons_mask);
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
pub unsafe extern "C" fn switch_hle_has_exited(kernel: *const HleKernel) -> u32 {
    if kernel.is_null() {
        return 1;
    }
    if (*kernel).exited { 1 } else { 0 }
}

/// Probes either a Switch NSO0 or Homebrew NRO0 binary.
#[no_mangle]
pub unsafe extern "C" fn switch_hle_probe_binary(
    file_data: *const u8,
    file_size: usize,
    out_layout: *mut BinaryLayoutFfi,
) -> i32 {
    if file_data.is_null() || out_layout.is_null() {
        return -1;
    }
    let slice = core::slice::from_raw_parts(file_data, file_size);
    if nro::is_nro(slice) {
        if let Ok(meta) = nro::parse_header(slice) {
            (*out_layout) = BinaryLayoutFfi {
                is_nro: 1,
                _pad: 0,
                text_offset: meta.text.offset as usize,
                text_size: meta.text.size as usize,
                ro_offset: meta.ro.offset as usize,
                ro_size: meta.ro.size as usize,
                data_offset: meta.data.offset as usize,
                data_size: meta.data.size as usize,
                bss_size: meta.bss_size as usize,
                image_span: nro::compute_image_span(&meta),
            };
            return 0;
        }
        return -2;
    }

    if let Ok(meta) = nso::parse_header(slice) {
        (*out_layout) = BinaryLayoutFfi {
            is_nro: 0,
            _pad: 0,
            text_offset: meta.text.memory_offset as usize,
            text_size: meta.text.decompressed_size as usize,
            ro_offset: meta.ro.memory_offset as usize,
            ro_size: meta.ro.decompressed_size as usize,
            data_offset: meta.data.memory_offset as usize,
            data_size: meta.data.decompressed_size as usize,
            bss_size: meta.bss_size as usize,
            image_span: nso::compute_image_span(&meta),
        };
        return 0;
    }
    -2
}

#[no_mangle]
pub unsafe extern "C" fn switch_hle_load_binary_into(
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
    let res = if nro::is_nro(src) {
        nro::load_into_buffer(src, dst).map(|_| ())
    } else {
        nso::load_into_buffer(src, dst).map(|_| ())
    };
    if res.is_ok() { 0 } else { -3 }
}
