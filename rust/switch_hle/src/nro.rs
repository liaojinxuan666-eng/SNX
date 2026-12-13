//! Switch Homebrew NRO0 binary parser + libnx Homebrew ABI ConfigEntry builder.

use crate::nso::{align_up, IOS_PAGE_SIZE};

pub const NRO_MAGIC: u32 = 0x304F_524E; // "NRO0" at offset 0x10
pub const NRO_HEADER_SIZE: usize = 0x80;

#[derive(Debug, Clone, Copy)]
pub struct NroSegment {
    pub offset: u32,
    pub size: u32,
}

#[derive(Debug, Clone)]
pub struct NroMetadata {
    pub total_size: u32,
    pub text: NroSegment,
    pub ro: NroSegment,
    pub data: NroSegment,
    pub bss_size: u32,
    pub build_id: [u8; 32],
}

/// Standard libnx Homebrew ABI ConfigEntry passed in X0 on NRO entry.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct HomebrewConfigEntry {
    pub key: u32,
    pub flags: u32,
    pub value: [u64; 2],
}

pub mod hbl_key {
    pub const END_OF_LIST: u32        = 0;
    pub const MAIN_THREAD_HANDLE: u32 = 1;
    pub const OVERRIDE_HEAP: u32      = 4;
    pub const APPLET_TYPE: u32        = 7;
}

#[inline]
fn read_u32_le(buf: &[u8], off: usize) -> u32 {
    u32::from_le_bytes([buf[off], buf[off + 1], buf[off + 2], buf[off + 3]])
}

pub fn is_nro(data: &[u8]) -> bool {
    data.len() >= NRO_HEADER_SIZE && read_u32_le(data, 0x10) == NRO_MAGIC
}

pub fn parse_header(data: &[u8]) -> Result<NroMetadata, &'static str> {
    if !is_nro(data) {
        return Err("Invalid NRO0 magic or truncated header");
    }
    let total_size = read_u32_le(data, 0x18);
    let text = NroSegment {
        offset: read_u32_le(data, 0x20),
        size: read_u32_le(data, 0x24),
    };
    let ro = NroSegment {
        offset: read_u32_le(data, 0x28),
        size: read_u32_le(data, 0x2C),
    };
    let data_seg = NroSegment {
        offset: read_u32_le(data, 0x30),
        size: read_u32_le(data, 0x34),
    };
    let bss_size = read_u32_le(data, 0x38);

    let mut build_id = [0u8; 32];
    build_id.copy_from_slice(&data[0x40..0x60]);

    Ok(NroMetadata {
        total_size,
        text,
        ro,
        data: data_seg,
        bss_size,
        build_id,
    })
}

pub fn compute_image_span(meta: &NroMetadata) -> usize {
    let end = (meta.data.offset as usize)
        .saturating_add(meta.data.size as usize)
        .saturating_add(meta.bss_size as usize)
        .max(meta.total_size as usize);
    align_up(end, IOS_PAGE_SIZE)
}

/// Copies the entire NRO0 image into the caller-provided RW JIT slice and zeros BSS.
pub fn load_into_buffer(file_data: &[u8], dst_rw: &mut [u8]) -> Result<NroMetadata, &'static str> {
    let meta = parse_header(file_data)?;
    let span = compute_image_span(&meta);
    if dst_rw.len() < span {
        return Err("Destination JIT buffer too small for NRO0 image");
    }
    dst_rw[..span].fill(0);
    let copy_len = (meta.total_size as usize).min(file_data.len()).min(span);
    dst_rw[..copy_len].copy_from_slice(&file_data[..copy_len]);
    Ok(meta)
}

/// Builds a minimal valid libnx Homebrew ABI ConfigEntry list (main thread + heap + applet type).
pub fn build_default_hbl_config(
    main_thread_handle: u32,
    heap_base: u64,
    heap_size: u64,
) -> [HomebrewConfigEntry; 4] {
    [
        HomebrewConfigEntry {
            key: hbl_key::MAIN_THREAD_HANDLE,
            flags: 0,
            value: [main_thread_handle as u64, 0],
        },
        HomebrewConfigEntry {
            key: hbl_key::OVERRIDE_HEAP,
            flags: 0,
            value: [heap_base, heap_size],
        },
        HomebrewConfigEntry {
            key: hbl_key::APPLET_TYPE,
            flags: 0,
            value: [0 /* Application */, 0],
        },
        HomebrewConfigEntry {
            key: hbl_key::END_OF_LIST,
            flags: 0,
            value: [0, 0],
        },
    ]
}
