//! Switch NSO0 binary parser + zero-dependency LZ4 block decompressor.

pub const NSO_MAGIC: u32 = 0x304F_534E; // "NSO0"
pub const NSO_HEADER_SIZE: usize = 0x100;
pub const IOS_PAGE_SIZE: usize = 16384;

#[derive(Debug, Clone, Copy)]
pub struct SegmentHeader {
    pub file_offset: u32,
    pub memory_offset: u32,
    pub decompressed_size: u32,
}

#[derive(Debug, Clone)]
pub struct NsoMetadata {
    pub flags: u32,
    pub text: SegmentHeader,
    pub ro: SegmentHeader,
    pub data: SegmentHeader,
    pub bss_size: u32,
    pub text_compressed_size: u32,
    pub ro_compressed_size: u32,
    pub data_compressed_size: u32,
    pub build_id: [u8; 32],
}

#[inline]
fn read_u32_le(buf: &[u8], off: usize) -> u32 {
    u32::from_le_bytes([buf[off], buf[off + 1], buf[off + 2], buf[off + 3]])
}

#[inline]
pub const fn align_up(value: usize, alignment: usize) -> usize {
    (value + alignment - 1) & !(alignment - 1)
}

pub fn parse_header(data: &[u8]) -> Result<NsoMetadata, &'static str> {
    if data.len() < NSO_HEADER_SIZE {
        return Err("NSO0 buffer smaller than 0x100 header");
    }
    if read_u32_le(data, 0x00) != NSO_MAGIC {
        return Err("Invalid NSO0 magic");
    }
    let flags = read_u32_le(data, 0x0C);
    let text = SegmentHeader {
        file_offset: read_u32_le(data, 0x10),
        memory_offset: read_u32_le(data, 0x14),
        decompressed_size: read_u32_le(data, 0x18),
    };
    let ro = SegmentHeader {
        file_offset: read_u32_le(data, 0x20),
        memory_offset: read_u32_le(data, 0x24),
        decompressed_size: read_u32_le(data, 0x28),
    };
    let data_seg = SegmentHeader {
        file_offset: read_u32_le(data, 0x30),
        memory_offset: read_u32_le(data, 0x34),
        decompressed_size: read_u32_le(data, 0x38),
    };
    let bss_size = read_u32_le(data, 0x3C);

    let mut build_id = [0u8; 32];
    build_id.copy_from_slice(&data[0x40..0x60]);

    Ok(NsoMetadata {
        flags,
        text,
        ro,
        data: data_seg,
        bss_size,
        text_compressed_size: read_u32_le(data, 0x60),
        ro_compressed_size: read_u32_le(data, 0x64),
        data_compressed_size: read_u32_le(data, 0x68),
        build_id,
    })
}

pub fn decompress_lz4_block(src: &[u8], dst: &mut [u8]) -> Result<(), &'static str> {
    let mut i = 0usize;
    let mut o = 0usize;

    while i < src.len() {
        let token = src[i];
        i += 1;

        let mut lit_len = (token >> 4) as usize;
        if lit_len == 15 {
            while i < src.len() {
                let extra = src[i];
                i += 1;
                lit_len += extra as usize;
                if extra != 255 {
                    break;
                }
            }
        }
        if i + lit_len > src.len() || o + lit_len > dst.len() {
            return Err("LZ4 literal out of bounds");
        }
        dst[o..o + lit_len].copy_from_slice(&src[i..i + lit_len]);
        i += lit_len;
        o += lit_len;

        if i >= src.len() {
            break;
        }
        if i + 2 > src.len() {
            return Err("LZ4 match offset truncated");
        }
        let offset = u16::from_le_bytes([src[i], src[i + 1]]) as usize;
        i += 2;
        if offset == 0 || offset > o {
            return Err("LZ4 invalid match offset");
        }

        let mut match_len = (token & 0x0F) as usize + 4;
        if (token & 0x0F) == 15 {
            while i < src.len() {
                let extra = src[i];
                i += 1;
                match_len += extra as usize;
                if extra != 255 {
                    break;
                }
            }
        }
        if o + match_len > dst.len() {
            return Err("LZ4 match exceeds output buffer");
        }
        for _ in 0..match_len {
            dst[o] = dst[o - offset];
            o += 1;
        }
    }

    if o == dst.len() {
        Ok(())
    } else {
        Err("LZ4 decompressed size mismatch")
    }
}

/// Computes the 16KB-aligned image footprint needed in the iOS dual-mapped JIT region.
pub fn compute_image_span(meta: &NsoMetadata) -> usize {
    let t_end = meta.text.memory_offset as usize + meta.text.decompressed_size as usize;
    let r_end = meta.ro.memory_offset as usize + meta.ro.decompressed_size as usize;
    let d_end = meta.data.memory_offset as usize
        + meta.data.decompressed_size as usize
        + meta.bss_size as usize;
    align_up(t_end.max(r_end).max(d_end), IOS_PAGE_SIZE)
}

/// Unpacks NSO0 segments directly into a caller-provided RW JIT slice (zero intermediate Vec).
pub fn load_into_buffer(file_data: &[u8], dst_rw: &mut [u8]) -> Result<NsoMetadata, &'static str> {
    let meta = parse_header(file_data)?;
    let span = compute_image_span(&meta);
    if dst_rw.len() < span {
        return Err("Destination JIT buffer too small for NSO0 image");
    }
    dst_rw[..span].fill(0);

    let segments = [
        (meta.text, meta.text_compressed_size, (meta.flags & 0x1) != 0),
        (meta.ro, meta.ro_compressed_size, (meta.flags & 0x2) != 0),
        (meta.data, meta.data_compressed_size, (meta.flags & 0x4) != 0),
    ];

    for (seg, comp_size, compressed) in segments {
        if seg.decompressed_size == 0 {
            continue;
        }
        let src_off = seg.file_offset as usize;
        let src_len = if compressed {
            comp_size as usize
        } else {
            seg.decompressed_size as usize
        };
        if src_off + src_len > file_data.len() {
            return Err("NSO0 segment out of file bounds");
        }
        let dst_off = seg.memory_offset as usize;
        let dst_len = seg.decompressed_size as usize;
        let src = &file_data[src_off..src_off + src_len];
        let dst = &mut dst_rw[dst_off..dst_off + dst_len];
        if compressed {
            decompress_lz4_block(src, dst)?;
        } else {
            dst.copy_from_slice(src);
        }
    }

    Ok(meta)
}
