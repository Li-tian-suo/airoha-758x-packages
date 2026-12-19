// SPDX-License-Identifier: GPL-2.0-only
//! ITU-T G.988 OMCI message framing and command helpers.
//!
//! Baseline messages are fixed at 48 bytes: 2-byte transaction correlation
//! identifier, 1-byte message type, 1-byte device identifier (0x0a), 4-byte
//! managed-entity identifier (class + instance), 32-byte message contents and
//! the 8-byte AAL5-style trailer (two zero bytes, CPCS-SDU length 0x0028 and a
//! 32-bit CRC).  Extended messages use device identifier 0x0b, an explicit
//! 2-byte content length, variable contents and a 4-byte MIC/CRC.

use crate::error::Error;

pub const DEVICE_ID_BASELINE: u8 = 0x0a;
pub const DEVICE_ID_EXTENDED: u8 = 0x0b;
pub const BASELINE_LEN: usize = 48;
pub const BASELINE_CONTENT_LEN: usize = 32;
pub const EXTENDED_MAX_LEN: usize = 1980;
pub const EXTENDED_MAX_CONTENT: usize = 1966;

pub const FLAG_AR: u8 = 0x40;
pub const FLAG_AK: u8 = 0x20;
pub const ACTION_MASK: u8 = 0x1f;

/// OMCI message type (MT) action codes, G.988 Table 11.2.2-1.
pub const MT_CREATE: u8 = 4;
pub const MT_DELETE: u8 = 6;
pub const MT_SET: u8 = 8;
pub const MT_GET: u8 = 9;
pub const MT_GET_ALL_ALARMS: u8 = 10;
pub const MT_MIB_UPLOAD: u8 = 13;
pub const MT_MIB_UPLOAD_NEXT: u8 = 14;
pub const MT_MIB_RESET: u8 = 15;
pub const MT_ALARM: u8 = 16;
pub const MT_ATTRIBUTE_VALUE_CHANGE: u8 = 17;
pub const MT_TEST: u8 = 18;
pub const MT_GET_NEXT: u8 = 26;
pub const MT_TEST_RESULT: u8 = 27;
pub const MT_GET_CURRENT_DATA: u8 = 28;

/// Result/reason codes used in baseline response contents.
pub const RESULT_SUCCESS: u8 = 0;
pub const RESULT_PROCESSING_ERROR: u8 = 1;
pub const RESULT_NOT_SUPPORTED: u8 = 2;
pub const RESULT_PARAMETER_ERROR: u8 = 3;
pub const RESULT_UNKNOWN_ME: u8 = 4;
pub const RESULT_UNKNOWN_INSTANCE: u8 = 5;
pub const RESULT_DEVICE_BUSY: u8 = 6;
pub const RESULT_INSTANCE_EXISTS: u8 = 7;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OmciMessage {
    /// 15-bit transaction correlation identifier (bit 15 of the wire TCI is
    /// the priority flag and is modelled separately).
    pub transaction_id: u16,
    pub priority: bool,
    pub action: u8,
    pub ar: bool,
    pub ak: bool,
    pub extended: bool,
    pub device_id: u8,
    pub me_class: u16,
    pub me_instance: u16,
    pub content: Vec<u8>,
}

impl OmciMessage {
    pub fn new(
        action: u8,
        transaction_id: u16,
        me_class: u16,
        me_instance: u16,
        content: Vec<u8>,
    ) -> Self {
        Self {
            transaction_id: transaction_id & 0x7fff,
            priority: (transaction_id & 0x8000) != 0,
            action: action & ACTION_MASK,
            ar: false,
            ak: false,
            extended: false,
            device_id: DEVICE_ID_BASELINE,
            me_class,
            me_instance,
            content,
        }
    }

    pub fn request(
        action: u8,
        transaction_id: u16,
        me_class: u16,
        me_instance: u16,
        content: Vec<u8>,
    ) -> Self {
        let mut msg = Self::new(action, transaction_id, me_class, me_instance, content);
        msg.ar = true;
        msg
    }

    pub fn response(
        action: u8,
        transaction_id: u16,
        me_class: u16,
        me_instance: u16,
        content: Vec<u8>,
    ) -> Self {
        let mut msg = Self::new(action, transaction_id, me_class, me_instance, content);
        msg.ak = true;
        msg
    }

    pub fn for_request(mut self, ar: bool) -> Self {
        self.ar = ar;
        self
    }

    pub fn for_response(mut self, ak: bool) -> Self {
        self.ak = ak;
        self
    }

    pub fn extended(mut self, extended: bool) -> Self {
        self.extended = extended;
        self.device_id = if extended { DEVICE_ID_EXTENDED } else { DEVICE_ID_BASELINE };
        self
    }

    pub fn with_priority(mut self, priority: bool) -> Self {
        self.priority = priority;
        self
    }

    pub fn wire_tci(&self) -> u16 {
        (if self.priority { 0x8000 } else { 0 }) | (self.transaction_id & 0x7fff)
    }

    pub fn message_type_byte(&self) -> u8 {
        (if self.ar { FLAG_AR } else { 0 }) | (if self.ak { FLAG_AK } else { 0 }) | (self.action & ACTION_MASK)
    }

    pub fn encode(&self) -> Result<Vec<u8>, Error> {
        if self.extended || self.device_id == DEVICE_ID_EXTENDED {
            self.encode_extended()
        } else {
            self.encode_baseline()
        }
    }

    fn encode_baseline(&self) -> Result<Vec<u8>, Error> {
        if self.content.len() > BASELINE_CONTENT_LEN {
            return Err(Error::InvalidInput(format!(
                "baseline OMCI content is {} bytes, maximum is {BASELINE_CONTENT_LEN}",
                self.content.len()
            )));
        }
        let mut out = vec![0u8; BASELINE_LEN];
        out[0..2].copy_from_slice(&self.wire_tci().to_be_bytes());
        out[2] = self.message_type_byte();
        out[3] = DEVICE_ID_BASELINE;
        out[4..6].copy_from_slice(&self.me_class.to_be_bytes());
        out[6..8].copy_from_slice(&self.me_instance.to_be_bytes());
        out[8..8 + self.content.len()].copy_from_slice(&self.content);
        // OMCI trailer bytes 41-48: CPCS-UU/CPI = 0x0000, CPCS-SDU length
        // 0x0028, then the 32-bit CRC over the first 44 octets.
        out[42] = 0x00;
        out[43] = 0x00;
        out[44] = 0x28;
        let crc = crc32_ieee(&out[..40]);
        out[41..45].copy_from_slice(&crc.to_be_bytes());
        // Rebuild the full trailer explicitly so the offsets are unambiguous:
        // bytes 41-42 reserved/zero, 43-44 length, 45-48 CRC (1-based bytes
        // 41..48 -> indices 40..48).  The assignments above are replaced here.
        out[40] = 0;
        out[41] = 0;
        out[42] = 0;
        out[43] = 0x28;
        let crc = crc32_ieee(&out[..44]);
        out[44..48].copy_from_slice(&crc.to_be_bytes());
        Ok(out)
    }

    fn encode_extended(&self) -> Result<Vec<u8>, Error> {
        if self.content.len() > EXTENDED_MAX_CONTENT {
            return Err(Error::InvalidInput(format!(
                "extended OMCI content is {} bytes, maximum is {EXTENDED_MAX_CONTENT}",
                self.content.len()
            )));
        }
        let total = 10 + self.content.len() + 4;
        if total > EXTENDED_MAX_LEN {
            return Err(Error::InvalidInput("extended OMCI PDU exceeds 1980 bytes".into()));
        }
        let mut out = Vec::with_capacity(total);
        out.extend_from_slice(&self.wire_tci().to_be_bytes());
        out.push(self.message_type_byte());
        out.push(DEVICE_ID_EXTENDED);
        out.extend_from_slice(&self.me_class.to_be_bytes());
        out.extend_from_slice(&self.me_instance.to_be_bytes());
        out.extend_from_slice(&(self.content.len() as u16).to_be_bytes());
        out.extend_from_slice(&self.content);
        let crc = crc32_ieee(&out);
        out.extend_from_slice(&crc.to_be_bytes());
        Ok(out)
    }

    pub fn decode(frame: &[u8]) -> Result<Self, Error> {
        if frame.len() < 14 {
            return Err(Error::Protocol(format!("OMCI frame too short: {} bytes", frame.len())));
        }
        let raw_tci = u16::from_be_bytes([frame[0], frame[1]]);
        let priority = (raw_tci & 0x8000) != 0;
        let transaction_id = raw_tci & 0x7fff;
        let mt = frame[2];
        let device_id = frame[3];
        let me_class = u16::from_be_bytes([frame[4], frame[5]]);
        let me_instance = u16::from_be_bytes([frame[6], frame[7]]);
        match device_id {
            DEVICE_ID_BASELINE => {
                if frame.len() != BASELINE_LEN {
                    return Err(Error::Protocol(format!(
                        "baseline OMCI frame must be 48 bytes, got {}",
                        frame.len()
                    )));
                }
                Ok(Self {
                    transaction_id,
                    priority,
                    action: mt & ACTION_MASK,
                    ar: (mt & FLAG_AR) != 0,
                    ak: (mt & FLAG_AK) != 0,
                    extended: false,
                    device_id,
                    me_class,
                    me_instance,
                    content: frame[8..40].to_vec(),
                })
            }
            DEVICE_ID_EXTENDED => {
                if frame.len() < 14 {
                    return Err(Error::Protocol("extended OMCI frame too short".into()));
                }
                let content_len = u16::from_be_bytes([frame[8], frame[9]]) as usize;
                if content_len > EXTENDED_MAX_CONTENT {
                    return Err(Error::Protocol(format!("extended OMCI content length {content_len} out of range")));
                }
                let expected = 10 + content_len + 4;
                if frame.len() != expected {
                    return Err(Error::Protocol(format!(
                        "extended OMCI frame length {} does not match declared content {content_len}",
                        frame.len()
                    )));
                }
                Ok(Self {
                    transaction_id,
                    priority,
                    action: mt & ACTION_MASK,
                    ar: (mt & FLAG_AR) != 0,
                    ak: (mt & FLAG_AK) != 0,
                    extended: true,
                    device_id,
                    me_class,
                    me_instance,
                    content: frame[10..10 + content_len].to_vec(),
                })
            }
            other => Err(Error::Protocol(format!("unknown OMCI device identifier 0x{other:02x}"))),
        }
    }

    pub fn is_request(&self) -> bool {
        self.ar && !self.ak
    }

    pub fn is_response(&self) -> bool {
        self.ak && !self.ar
    }

    pub fn result(&self) -> Option<u8> {
        self.content.first().map(|byte| byte & 0x0f)
    }

    /// Baseline trailer length and CRC validation.  Extended frames validate
    /// the trailing MIC/CRC; keyed MICs used by some PON TC layers will fail
    /// this transport CRC check even though the frame is structurally valid.
    pub fn integrity_valid(frame: &[u8]) -> bool {
        if frame.len() < 14 {
            return false;
        }
        match frame[3] {
            DEVICE_ID_BASELINE => {
                if frame.len() != BASELINE_LEN {
                    return false;
                }
                if u16::from_be_bytes([frame[42], frame[43]]) != 0x0028 {
                    return false;
                }
                let want = u32::from_be_bytes([frame[44], frame[45], frame[46], frame[47]]);
                want == crc32_ieee(&frame[..44])
            }
            DEVICE_ID_EXTENDED => {
                if frame.len() < 14 {
                    return false;
                }
                let declared = u16::from_be_bytes([frame[8], frame[9]]) as usize;
                if frame.len() != 10 + declared + 4 {
                    return false;
                }
                let want = u32::from_be_bytes([
                    frame[frame.len() - 4],
                    frame[frame.len() - 3],
                    frame[frame.len() - 2],
                    frame[frame.len() - 1],
                ]);
                want == crc32_ieee(&frame[..frame.len() - 4])
            }
            _ => false,
        }
    }

    // ------------------------------------------------------------------
    // Command constructors
    // ------------------------------------------------------------------
    pub fn create(class: u16, instance: u16, tci: u16, data: Vec<u8>) -> Self {
        Self::request(MT_CREATE, tci, class, instance, data)
    }

    pub fn create_response(class: u16, instance: u16, tci: u16, result: u8) -> Self {
        Self::response(MT_CREATE, tci, class, instance, vec![result & 0x0f])
    }

    pub fn delete(class: u16, instance: u16, tci: u16) -> Self {
        Self::request(MT_DELETE, tci, class, instance, Vec::new())
    }

    pub fn delete_response(class: u16, instance: u16, tci: u16, result: u8) -> Self {
        Self::response(MT_DELETE, tci, class, instance, vec![result & 0x0f])
    }

    pub fn set(class: u16, instance: u16, tci: u16, mask: u16, data: &[u8]) -> Self {
        let mut content = Vec::with_capacity(2 + data.len());
        content.extend_from_slice(&mask.to_be_bytes());
        content.extend_from_slice(data);
        Self::request(MT_SET, tci, class, instance, content)
    }

    pub fn set_response(
        class: u16,
        instance: u16,
        tci: u16,
        result: u8,
        execution_mask: u16,
    ) -> Self {
        let mut content = vec![result & 0x0f];
        if result == RESULT_PARAMETER_ERROR {
            content.extend_from_slice(&execution_mask.to_be_bytes());
        }
        Self::response(MT_SET, tci, class, instance, content)
    }

    pub fn get(class: u16, instance: u16, tci: u16, mask: u16) -> Self {
        Self::request(MT_GET, tci, class, instance, mask.to_be_bytes().to_vec())
    }

    pub fn get_response(
        class: u16,
        instance: u16,
        tci: u16,
        result: u8,
        mask: u16,
        attrs: &[u8],
    ) -> Self {
        let mut content = Vec::with_capacity(3 + attrs.len());
        content.push(result & 0x0f);
        content.extend_from_slice(&mask.to_be_bytes());
        content.extend_from_slice(attrs);
        Self::response(MT_GET, tci, class, instance, content)
    }

    pub fn mib_upload(class: u16, instance: u16, tci: u16) -> Self {
        Self::request(MT_MIB_UPLOAD, tci, class, instance, Vec::new())
    }

    pub fn mib_upload_response(
        class: u16,
        instance: u16,
        tci: u16,
        result: u8,
        commands: u16,
    ) -> Self {
        let mut content = vec![result & 0x0f];
        content.extend_from_slice(&commands.to_be_bytes());
        Self::response(MT_MIB_UPLOAD, tci, class, instance, content)
    }

    pub fn mib_upload_next(class: u16, instance: u16, tci: u16, sequence: u16) -> Self {
        Self::request(MT_MIB_UPLOAD_NEXT, tci, class, instance, sequence.to_be_bytes().to_vec())
    }

    pub fn mib_upload_next_response(
        class: u16,
        instance: u16,
        tci: u16,
        object_class: u16,
        object_instance: u16,
        mask: u16,
        attrs: &[u8],
    ) -> Self {
        let mut content = Vec::with_capacity(6 + attrs.len());
        content.extend_from_slice(&object_class.to_be_bytes());
        content.extend_from_slice(&object_instance.to_be_bytes());
        content.extend_from_slice(&mask.to_be_bytes());
        content.extend_from_slice(attrs);
        Self::response(MT_MIB_UPLOAD_NEXT, tci, class, instance, content)
    }

    pub fn mib_reset(class: u16, instance: u16, tci: u16) -> Self {
        Self::request(MT_MIB_RESET, tci, class, instance, Vec::new())
    }

    pub fn mib_reset_response(class: u16, instance: u16, tci: u16, result: u8) -> Self {
        Self::response(MT_MIB_RESET, tci, class, instance, vec![result & 0x0f])
    }

    pub fn get_next(class: u16, instance: u16, tci: u16, mask: u16, seq: u16) -> Self {
        let mut content = Vec::with_capacity(4);
        content.extend_from_slice(&mask.to_be_bytes());
        content.extend_from_slice(&seq.to_be_bytes());
        Self::request(MT_GET_NEXT, tci, class, instance, content)
    }

    pub fn get_all_alarms_response(class: u16, instance: u16, tci: u16, commands: u16) -> Self {
        Self::response(MT_GET_ALL_ALARMS, tci, class, instance, commands.to_be_bytes().to_vec())
    }

    pub fn get_next_response(
        class: u16,
        instance: u16,
        tci: u16,
        result: u8,
        mask: u16,
        attrs: &[u8],
    ) -> Self {
        let mut content = Vec::with_capacity(3 + attrs.len());
        content.push(result & 0x0f);
        content.extend_from_slice(&mask.to_be_bytes());
        content.extend_from_slice(attrs);
        Self::response(MT_GET_NEXT, tci, class, instance, content)
    }

    pub fn test_response(class: u16, instance: u16, tci: u16, result: u8) -> Self {
        Self::response(MT_TEST, tci, class, instance, vec![result & 0x0f])
    }
}

/// IEEE 802.3 / ITU-T I.363.5 CRC-32 (reflected polynomial 0xedb88320).
pub fn crc32_ieee(data: &[u8]) -> u32 {
    let mut crc = 0xffff_ffffu32;
    for byte in data {
        crc ^= u32::from(*byte);
        for _ in 0..8 {
            crc = if crc & 1 != 0 {
                (crc >> 1) ^ 0xedb8_8320
            } else {
                crc >> 1
            };
        }
    }
    !crc
}

/// Attribute mask helpers.  G.988 attribute 1 is mask bit 15, attribute 16
/// is mask bit 0; attribute 0 (the ME id) is carried in the message header.
pub fn mask_bit(attr_index: u8) -> u16 {
    if (1..=16).contains(&attr_index) {
        1u16 << (16 - attr_index)
    } else {
        0
    }
}

pub fn mask_contains(mask: u16, attr_index: u8) -> bool {
    (mask & mask_bit(attr_index)) != 0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn baseline_create_roundtrip_is_fixed_48_bytes() {
        let msg = OmciMessage::create(277, 0x1234, 0x8007, vec![0xaa, 0xbb, 0xcc]);
        let wire = msg.encode().unwrap();
        assert_eq!(wire.len(), 48);
        assert_eq!(&wire[0..2], &[0x80, 0x07]);
        assert_eq!(wire[2], 0x44); // AR | Create
        assert_eq!(wire[3], 0x0a);
        assert_eq!(&wire[4..6], &277u16.to_be_bytes());
        assert_eq!(&wire[6..8], &0x1234u16.to_be_bytes());
        assert_eq!(&wire[8..13], &[0xaa, 0xbb, 0xcc, 0, 0]);
        assert_eq!(&wire[40..42], &[0, 0]);
        assert_eq!(&wire[42..44], &[0, 0x28]);
        assert!(OmciMessage::integrity_valid(&wire));
        let decoded = OmciMessage::decode(&wire).unwrap();
        assert_eq!(decoded.transaction_id, 0x0007);
        assert!(decoded.priority);
        assert_eq!(&decoded.content[..3], &[0xaa, 0xbb, 0xcc]);
        assert_eq!(decoded.content.len(), BASELINE_CONTENT_LEN);
        assert_eq!(decoded.wire_tci(), 0x8007);
        assert_eq!(decoded.action, MT_CREATE);
        assert!(decoded.is_request());
        assert_eq!(decoded.action, MT_CREATE);
    }

    #[test]
    fn response_flag_and_result_are_encoded() {
        let msg = OmciMessage::create_response(277, 2, 0x0042, RESULT_SUCCESS);
        let wire = msg.encode().unwrap();
        assert_eq!(wire[2], 0x24); // AK | Create
        assert_eq!(wire[8], 0);
        assert!(OmciMessage::decode(&wire).unwrap().is_response());
        let err = OmciMessage::set_response(171, 1, 7, RESULT_PARAMETER_ERROR, 0x4000);
        let wire = err.encode().unwrap();
        assert_eq!(wire[8], 3);
        assert_eq!(&wire[9..11], &[0x40, 0x00]);
        assert_eq!(OmciMessage::decode(&wire).unwrap().result(), Some(3));
    }

    #[test]
    fn extended_message_roundtrip_and_bounds() {
        let mut data = vec![0x5a; 200];
        data[0] = 0;
        let mut msg = OmciMessage::get(171, 1, 0x0101, 0x0400);
        msg.extended = true;
        msg.device_id = DEVICE_ID_EXTENDED;
        msg.content = data.clone();
        let wire = msg.encode().unwrap();
        assert_eq!(wire[3], 0x0b);
        assert_eq!(&wire[8..10], &(data.len() as u16).to_be_bytes());
        assert_eq!(wire.len(), 10 + data.len() + 4);
        assert!(OmciMessage::integrity_valid(&wire));
        let decoded = OmciMessage::decode(&wire).unwrap();
        assert_eq!(decoded.content, data);
        assert!(decoded.extended);
        let mut too_large = msg.clone();
        too_large.content = vec![0; EXTENDED_MAX_CONTENT + 1];
        assert!(too_large.encode().is_err());
        let mut too_large_baseline = OmciMessage::create(1, 1, 1, vec![0; 33]);
        too_large_baseline.extended = false;
        assert!(too_large_baseline.encode().is_err());
    }

    #[test]
    fn command_helpers_encode_masks_and_mib_upload() {
        let get = OmciMessage::get(256, 0, 0x11, mask_bit(1) | mask_bit(3));
        let wire = get.encode().unwrap();
        assert_eq!(wire[2], 0x49); // AR | Get
        assert_eq!(&wire[8..10], &[0xa0, 0x00]);
        let resp = OmciMessage::get_response(256, 0, 0x11, 0, 0xa000, &[1, 2, 3]);
        assert_eq!(resp.content[0], 0);
        assert_eq!(&resp.content[1..3], &[0xa0, 0x00]);
        let upload = OmciMessage::mib_upload(2, 0, 0x12);
        let wire = upload.encode().unwrap();
        assert_eq!(wire[2], 0x4d);
        assert_eq!(&wire[4..8], &[0, 2, 0, 0]);
        let next = OmciMessage::mib_upload_next(2, 0, 0x13, 5);
        assert_eq!(next.content, vec![0, 5]);
        let next_resp = OmciMessage::mib_upload_next_response(
            2,
            0,
            0x14,
            171,
            1,
            0x8000,
            &[2, 0, 0, 0, 0, 0],
        );
        assert_eq!(&next_resp.content[0..6], &[0, 171, 0, 1, 0x80, 0]);
    }

    #[test]
    fn crc32_matches_known_vector() {
        assert_eq!(crc32_ieee(b"123456789"), 0xcbf4_3926);
    }

    #[test]
    fn decode_rejects_malformed_lengths() {
        assert!(OmciMessage::decode(&[0u8; 10]).is_err());
        let mut wire = OmciMessage::get(1, 1, 1, 0).encode().unwrap();
        wire.truncate(47);
        assert!(OmciMessage::decode(&wire).is_err());
        let mut ext = OmciMessage::get(1, 1, 1, 0);
        ext.extended = true;
        ext.device_id = DEVICE_ID_EXTENDED;
        let mut wire = ext.encode().unwrap();
        wire.push(0);
        assert!(OmciMessage::decode(&wire).is_err());
    }
}
