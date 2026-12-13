//! Real Switch HID SharedMemory (0x40000 bytes) layout for libnx / Horizon OS games.
//! Writes NpadHandheld (index 8) and NpadPlayer1 (index 0) ring entries on button updates.

pub const HID_SHMEM_SIZE: usize = 0x40000;
const NPAD_SECTION_OFFSET: usize = 0x09A00;
const NPAD_ENTRY_STRIDE: usize   = 0x5000;
const HANDHELD_LIFO_OFFSET: usize = 0x350; // NpadInternalState::handheld_lifo

pub struct HidSharedMemory {
    buf: Box<[u8; HID_SHMEM_SIZE]>,
    sampling_number: u64,
}

impl HidSharedMemory {
    pub fn new() -> Self {
        let mut s = Self {
            buf: Box::new([0u8; HID_SHMEM_SIZE]),
            sampling_number: 0,
        };
        s.write_buttons(0);
        s
    }

    pub fn as_ptr(&self) -> *const u8 {
        self.buf.as_ptr()
    }

    pub fn as_mut_ptr(&mut self) -> *mut u8 {
        self.buf.as_mut_ptr()
    }

    /// Updates both Player 1 (slot 0) and Handheld (slot 8) LIFO rings with the latest button mask.
    pub fn write_buttons(&mut self, buttons_mask: u64) {
        self.sampling_number = self.sampling_number.wrapping_add(1);
        let sample = self.sampling_number;
        let ring_idx = (sample as usize) % 17;

        for npad_slot in [0usize, 8usize] {
            let base = NPAD_SECTION_OFFSET + npad_slot * NPAD_ENTRY_STRIDE;
            if base + 0x800 > HID_SHMEM_SIZE {
                continue;
            }
            // style_set = FullKey | Handheld (0x3)
            self.buf[base..base + 4].copy_from_slice(&0x3u32.to_le_bytes());

            let lifo = base + HANDHELD_LIFO_OFFSET;
            // LifoHeader: timestamp(8), max_entries=17(8), tail(8), count(8)
            self.buf[lifo + 8..lifo + 16].copy_from_slice(&17u64.to_le_bytes());
            self.buf[lifo + 16..lifo + 24].copy_from_slice(&(ring_idx as u64).to_le_bytes());
            self.buf[lifo + 24..lifo + 32].copy_from_slice(&17u64.to_le_bytes());

            // NpadCommonState entry (0x38 bytes each) starting at lifo + 0x20
            let entry = lifo + 0x20 + ring_idx * 0x38;
            if entry + 0x38 <= HID_SHMEM_SIZE {
                self.buf[entry..entry + 8].copy_from_slice(&sample.to_le_bytes());
                self.buf[entry + 8..entry + 16].copy_from_slice(&sample.to_le_bytes());
                self.buf[entry + 16..entry + 24].copy_from_slice(&buttons_mask.to_le_bytes());
                // attributes = IsConnected (1) | IsWired (2)
                self.buf[entry + 40..entry + 44].copy_from_slice(&3u32.to_le_bytes());
            }
        }
    }
}
