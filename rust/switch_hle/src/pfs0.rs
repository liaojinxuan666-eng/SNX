//! Zero-copy Switch PFS0 (.nsp / ExeFS) container parser.

pub const PFS0_MAGIC: u32 = 0x3053_4650; // "PFS0"

#[derive(Debug, Clone, Copy)]
pub struct Pfs0FileEntry<'a> {
    pub name: &'a str,
    pub data_offset: usize,
    pub size: usize,
}

#[inline]
fn read_u32_le(b: &[u8], off: usize) -> u32 {
    u32::from_le_bytes([b[off], b[off + 1], b[off + 2], b[off + 3]])
}

#[inline]
fn read_u64_le(b: &[u8], off: usize) -> u64 {
    u64::from_le_bytes([
        b[off], b[off + 1], b[off + 2], b[off + 3],
        b[off + 4], b[off + 5], b[off + 6], b[off + 7],
    ])
}

pub fn is_pfs0(data: &[u8]) -> bool {
    data.len() >= 16 && read_u32_le(data, 0) == PFS0_MAGIC
}

pub fn parse_pfs0(data: &[u8]) -> Result<Vec<Pfs0FileEntry<'_>>, &'static str> {
    if !is_pfs0(data) {
        return Err("Invalid PFS0 magic");
    }
    let file_count = read_u32_le(data, 4) as usize;
    let str_table_size = read_u32_le(data, 8) as usize;
    let entry_table_start = 16usize;
    let str_table_start = entry_table_start.saturating_add(file_count.saturating_mul(24));
    let data_start = str_table_start.saturating_add(str_table_size);

    if data_start > data.len() {
        return Err("PFS0 header exceeds buffer size");
    }

    let mut entries = Vec::with_capacity(file_count);
    for i in 0..file_count {
        let base = entry_table_start + i * 24;
        let rel_offset = read_u64_le(data, base) as usize;
        let size = read_u64_le(data, base + 8) as usize;
        let name_off = read_u32_le(data, base + 16) as usize;

        if name_off >= str_table_size {
            return Err("PFS0 string offset out of bounds");
        }
        let name_slice = &data[str_table_start + name_off..str_table_start + str_table_size];
        let name_end = name_slice.iter().position(|&c| c == 0).unwrap_or(name_slice.len());
        let name = core::str::from_utf8(&name_slice[..name_end]).unwrap_or("");

        let abs_offset = data_start.saturating_add(rel_offset);
        if abs_offset.saturating_add(size) > data.len() {
            return Err("PFS0 file entry out of bounds");
        }
        entries.push(Pfs0FileEntry {
            name,
            data_offset: abs_offset,
            size,
        });
    }
    Ok(entries)
}
