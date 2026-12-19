// SPDX-License-Identifier: GPL-2.0-only
//! PLOAM wire formats for GPON (G.984.3, 13 bytes) and XG(S)-PON
//! (G.987.3, 48 bytes).  Key rotation itself is requested through
//! `AIROHA_XPON_CMD_PLOAM_KEY_ROTATE`; these framing helpers are used by the
//! daemon and by diagnostics that need to inspect a PLOAM payload.

use crate::error::Error;

/// GPON PLOAM: ONU-ID (1), message ID (1), ten data octets and CRC-8.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct GponPloam {
    pub onu_id: u8,
    pub message_id: u8,
    pub data: [u8; 10],
}

impl GponPloam {
    pub fn encode(&self) -> [u8; 13] {
        let mut out = [0u8; 13];
        out[0] = self.onu_id;
        out[1] = self.message_id;
        out[2..12].copy_from_slice(&self.data);
        out[12] = crc8_07(&out[..12]);
        out
    }

    pub fn decode(frame: &[u8]) -> Result<Self, Error> {
        if frame.len() != 13 {
            return Err(Error::Protocol(format!("GPON PLOAM frame must be 13 bytes, got {}", frame.len())));
        }
        if crc8_07(&frame[..12]) != frame[12] {
            return Err(Error::Protocol("GPON PLOAM CRC-8 mismatch".into()));
        }
        let mut data = [0u8; 10];
        data.copy_from_slice(&frame[2..12]);
        Ok(Self { onu_id: frame[0], message_id: frame[1], data })
    }
}

/// XG-PON / XGS-PON PLOAM: 10-bit ONU-ID in a 16-bit field, message type,
/// sequence number, 36 content octets and an 8-octet keyed MIC.  The MIC is
/// carried verbatim because its calculation belongs to the PON TC layer.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct XgponPloam {
    pub onu_id: u16,
    pub message_type: u8,
    pub seq_no: u8,
    pub content: [u8; 36],
    pub mic: [u8; 8],
}

impl XgponPloam {
    pub fn encode(&self) -> [u8; 48] {
        let mut out = [0u8; 48];
        out[0..2].copy_from_slice(&(self.onu_id & 0x03ff).to_be_bytes());
        out[2] = self.message_type;
        out[3] = self.seq_no;
        out[4..40].copy_from_slice(&self.content);
        out[40..48].copy_from_slice(&self.mic);
        out
    }

    pub fn decode(frame: &[u8]) -> Result<Self, Error> {
        if frame.len() != 48 {
            return Err(Error::Protocol(format!("XG-PON PLOAM frame must be 48 bytes, got {}", frame.len())));
        }
        let onu_id = u16::from_be_bytes([frame[0], frame[1]]) & 0x03ff;
        let mut content = [0u8; 36];
        content.copy_from_slice(&frame[4..40]);
        let mut mic = [0u8; 8];
        mic.copy_from_slice(&frame[40..48]);
        Ok(Self { onu_id, message_type: frame[2], seq_no: frame[3], content, mic })
    }
}

/// CRC-8 with generator x^8 + x^2 + x + 1 (0x07), initial value 0, used by
/// the G.984.3 PLOAM message field.
pub fn crc8_07(data: &[u8]) -> u8 {
    let mut crc = 0u8;
    for byte in data {
        crc ^= *byte;
        for _ in 0..8 {
            crc = if crc & 0x80 != 0 { (crc << 1) ^ 0x07 } else { crc << 1 };
        }
    }
    crc
}

/// Key slots understood by `AIROHA_XPON_A_KEY_SLOT`.  Values are passed
/// through unchanged to the driver; this helper only validates the range of
/// the two active-key slots defined by G.984.3/G.987.3.
pub fn key_slot_valid(slot: u32) -> bool {
    slot <= 1
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn crc8_known_vector() {
        assert_eq!(crc8_07(b"123456789"), 0xf4);
    }

    #[test]
    fn gpon_ploam_roundtrip_and_crc_rejection() {
        let p = GponPloam { onu_id: 5, message_id: 0x0d, data: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10] };
        let wire = p.encode();
        assert_eq!(wire.len(), 13);
        assert_eq!(GponPloam::decode(&wire).unwrap(), p);
        let mut corrupt = wire;
        corrupt[4] ^= 0x80;
        assert!(GponPloam::decode(&corrupt).is_err());
        assert!(GponPloam::decode(&wire[..12]).is_err());
    }

    #[test]
    fn xgpon_ploam_roundtrip_preserves_mic() {
        let p = XgponPloam {
            onu_id: 0x3ff,
            message_type: 0x09,
            seq_no: 7,
            content: [0x5a; 36],
            mic: [0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88],
        };
        let wire = p.encode();
        assert_eq!(wire.len(), 48);
        assert_eq!(&wire[0..2], &[0x03, 0xff]);
        assert_eq!(XgponPloam::decode(&wire).unwrap(), p);
        assert!(key_slot_valid(0));
        assert!(key_slot_valid(1));
        assert!(!key_slot_valid(2));
    }
}
