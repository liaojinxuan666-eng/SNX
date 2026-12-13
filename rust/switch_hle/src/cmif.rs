//! Horizon OS CMIF (SFCI / SFCO) IPC packet parser and serializer.

pub const SFCI_MAGIC: u32 = 0x4943_4653; // "SFCI"
pub const SFCO_MAGIC: u32 = 0x4F43_4653; // "SFCO"

pub const RESULT_SUCCESS: u32 = 0;
pub const RESULT_INVALID_ADDRESS: u32 = 1 | (102 << 9);
pub const RESULT_INVALID_HANDLE: u32 = 1 | (114 << 9);
pub const RESULT_UNIMPLEMENTED: u32 = 1 | (120 << 9);
pub const RESULT_NOT_FOUND: u32 = 1 | (121 << 9);

pub struct CmifRequest<'a> {
    pub command_id: u32,
    pub payload: &'a [u8],
}

pub struct CmifResponse {
    pub result: u32,
    pub move_handle: Option<u32>,
    pub payload: [u8; 64],
    pub payload_len: usize,
}

impl CmifResponse {
    pub fn ok() -> Self {
        Self {
            result: RESULT_SUCCESS,
            move_handle: None,
            payload: [0u8; 64],
            payload_len: 0,
        }
    }

    pub fn err(code: u32) -> Self {
        Self {
            result: code,
            move_handle: None,
            payload: [0u8; 64],
            payload_len: 0,
        }
    }

    pub fn with_handle(handle: u32) -> Self {
        let mut r = Self::ok();
        r.move_handle = Some(handle);
        r
    }

    pub fn push_bytes(&mut self, bytes: &[u8]) {
        let n = bytes.len().min(self.payload.len() - self.payload_len);
        self.payload[self.payload_len..self.payload_len + n].copy_from_slice(&bytes[..n]);
        self.payload_len += n;
    }
}

pub fn parse_request(tls_cmd_buf: &[u8]) -> Result<CmifRequest<'_>, u32> {
    if tls_cmd_buf.len() < 0x20 {
        return Err(RESULT_INVALID_ADDRESS);
    }
    let raw_words = u32::from_le_bytes(tls_cmd_buf[0x04..0x08].try_into().unwrap()) as usize;
    let magic = u32::from_le_bytes(tls_cmd_buf[0x10..0x14].try_into().unwrap());
    if magic != SFCI_MAGIC {
        return Err(RESULT_INVALID_ADDRESS);
    }
    let command_id = u32::from_le_bytes(tls_cmd_buf[0x18..0x1C].try_into().unwrap());
    let payload_bytes = raw_words.saturating_sub(4).saturating_mul(4).min(0xC0);
    let end = (0x20 + payload_bytes).min(tls_cmd_buf.len());
    Ok(CmifRequest {
        command_id,
        payload: &tls_cmd_buf[0x20..end],
    })
}

pub fn write_response(tls_cmd_buf: &mut [u8], resp: &CmifResponse) {
    let clear_len = tls_cmd_buf.len().min(0x100);
    tls_cmd_buf[..clear_len].fill(0);
    if let Some(h) = resp.move_handle {
        tls_cmd_buf[0x08..0x0C].copy_from_slice(&h.to_le_bytes());
    }
    tls_cmd_buf[0x10..0x14].copy_from_slice(&SFCO_MAGIC.to_le_bytes());
    tls_cmd_buf[0x18..0x1C].copy_from_slice(&resp.result.to_le_bytes());
    tls_cmd_buf[0x1C..0x20].copy_from_slice(&(resp.payload_len as u32).to_le_bytes());
    if resp.payload_len > 0 {
        tls_cmd_buf[0x20..0x20 + resp.payload_len]
            .copy_from_slice(&resp.payload[..resp.payload_len]);
    }
}
