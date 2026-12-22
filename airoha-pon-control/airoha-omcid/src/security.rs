// SPDX-License-Identifier: GPL-2.0-only
//! Pure-Rust FIPS-197 AES-128, RFC 4493 AES-128-CMAC, and ITU-T G.988
//! Clause 9.13.11 (Class 332 Enhanced Security Control) key derivation.
//!
//! Zero external crate dependencies so `airoha-omcid` stays self-contained
//! for OpenWrt `aarch64-unknown-linux-musl` builds.

use std::collections::BTreeMap;
use std::fs::File;
use std::io::Read;
use std::time::{SystemTime, UNIX_EPOCH};

/// ITU-T G.988 Clause 9.13.11 default Pre-Shared Key when no operator PSK
/// is explicitly configured (matches field behavior of OEM ONUs on Huawei/ZTE
/// XG(S)-PON OLTs that execute Class 332 without a custom PSK).
pub const DEFAULT_PSK: [u8; 16] = [0u8; 16];

/// ITU-T G.988 Clause 9.13.11 domain separation constant for MSK name
/// (`0x3141 5926 5358 9793 3141 5926 5358 9793`).
pub const MSK_NAME_IDENTITY: [u8; 16] = [
    0x31, 0x41, 0x59, 0x26, 0x53, 0x58, 0x97, 0x93,
    0x31, 0x41, 0x59, 0x26, 0x53, 0x58, 0x97, 0x93,
];

/// ITU-T G.988 Clause 9.13.11 `Peer_1_identity` (OLT identity = 8 zero octets).
pub const PEER_1_IDENTITY: [u8; 8] = [0u8; 8];

/// Selected crypto capability code for AES-CMAC-128 (G.988 Clause 9.13.11).
pub const CRYPTO_CAP_AES_CMAC_128: u8 = 1;

/// G.988 Clause 9.13.11 `ONU authentication status` (attribute 9) values.
pub const AUTH_STATUS_INDETERMINATE: u8 = 0;
pub const AUTH_STATUS_SUCCESS: u8 = 3;
pub const AUTH_STATUS_FAILURE: u8 = 4;

// Standard FIPS-197 AES forward S-box.
const SBOX: [u8; 256] = [
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
];

const RCON: [u8; 10] = [0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36];

#[inline]
fn xtime(x: u8) -> u8 {
    (x << 1) ^ (((x >> 7) & 1).wrapping_mul(0x1b))
}

fn aes128_expand_key(key: &[u8; 16]) -> [[u8; 16]; 11] {
    let mut rk = [[0u8; 16]; 11];
    rk[0] = *key;
    for r in 1..=10 {
        let prev = rk[r - 1];
        let mut cur = [0u8; 16];
        // RotWord + SubWord + Rcon on last word of previous round key.
        cur[0] = prev[0] ^ SBOX[prev[13] as usize] ^ RCON[r - 1];
        cur[1] = prev[1] ^ SBOX[prev[14] as usize];
        cur[2] = prev[2] ^ SBOX[prev[15] as usize];
        cur[3] = prev[3] ^ SBOX[prev[12] as usize];
        for i in 4..16 {
            cur[i] = prev[i] ^ cur[i - 4];
        }
        rk[r] = cur;
    }
    rk
}

/// Encrypt a single 16-byte block with AES-128 (FIPS-197).
pub fn aes128_encrypt_block(key: &[u8; 16], block: &[u8; 16]) -> [u8; 16] {
    let rk = aes128_expand_key(key);
    let mut s = *block;
    for i in 0..16 {
        s[i] ^= rk[0][i];
    }
    for round in 1..=10 {
        // SubBytes
        for b in &mut s {
            *b = SBOX[*b as usize];
        }
        // ShiftRows (column-major state layout)
        let t1 = s[1];
        s[1] = s[5];
        s[5] = s[9];
        s[9] = s[13];
        s[13] = t1;

        s.swap(2, 10);
        s.swap(6, 14);

        let t3 = s[15];
        s[15] = s[11];
        s[11] = s[7];
        s[7] = s[3];
        s[3] = t3;

        // MixColumns (omitted in final round 10)
        if round < 10 {
            for col in 0..4 {
                let i = col * 4;
                let a0 = s[i];
                let a1 = s[i + 1];
                let a2 = s[i + 2];
                let a3 = s[i + 3];
                let t = a0 ^ a1 ^ a2 ^ a3;
                s[i] ^= t ^ xtime(a0 ^ a1);
                s[i + 1] ^= t ^ xtime(a1 ^ a2);
                s[i + 2] ^= t ^ xtime(a2 ^ a3);
                s[i + 3] ^= t ^ xtime(a3 ^ a0);
            }
        }
        // AddRoundKey
        for i in 0..16 {
            s[i] ^= rk[round][i];
        }
    }
    s
}

fn cmac_double_subkey(input: &[u8; 16]) -> [u8; 16] {
    let mut out = [0u8; 16];
    let mut carry = 0u8;
    for i in (0..16).rev() {
        out[i] = (input[i] << 1) | carry;
        carry = input[i] >> 7;
    }
    if (input[0] & 0x80) != 0 {
        out[15] ^= 0x87;
    }
    out
}

/// RFC 4493 / NIST SP 800-38B AES-128-CMAC.
pub fn aes128_cmac(key: &[u8; 16], message: &[u8]) -> [u8; 16] {
    let l = aes128_encrypt_block(key, &[0u8; 16]);
    let k1 = cmac_double_subkey(&l);
    let k2 = cmac_double_subkey(&k1);

    let n_blocks = if message.is_empty() {
        1
    } else {
        (message.len() + 15) / 16
    };
    let complete_last = !message.is_empty() && (message.len() % 16 == 0);

    let mut x = [0u8; 16];
    for block_idx in 0..(n_blocks - 1) {
        let slice = &message[block_idx * 16..(block_idx + 1) * 16];
        let mut y = [0u8; 16];
        for i in 0..16 {
            y[i] = x[i] ^ slice[i];
        }
        x = aes128_encrypt_block(key, &y);
    }

    let last_offset = (n_blocks - 1) * 16;
    let rem = &message[last_offset..];
    let mut m_last = [0u8; 16];
    if complete_last {
        for i in 0..16 {
            m_last[i] = rem[i] ^ k1[i];
        }
    } else {
        m_last[..rem.len()].copy_from_slice(rem);
        m_last[rem.len()] = 0x80;
        for i in 0..16 {
            m_last[i] ^= k2[i];
        }
    }
    for i in 0..16 {
        m_last[i] ^= x[i];
    }
    aes128_encrypt_block(key, &m_last)
}

/// Constant-time slice equality for MAC/authentication verification.
pub fn constant_time_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (&x, &y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

/// Select a mutually supported algorithm from Class 332 attr 1 (OLT crypto capabilities).
///
/// ITU-T G.988 Clause 9.13.11 encodes capabilities as a 16-octet bit map where
/// bit 1 (AES-CMAC-128) is mandatory. Some OLTs place bit 1 in byte 15 (LSB of
/// the 128-bit word) and some in byte 0; accept both and an all-zero default.
pub fn select_crypto_capability(olt_caps: &[u8]) -> Option<u8> {
    if olt_caps.len() != 16 {
        return None;
    }
    if (olt_caps[15] & 0x01) != 0
        || (olt_caps[0] & 0x01) != 0
        || olt_caps.iter().all(|b| *b == 0)
    {
        Some(CRYPTO_CAP_AES_CMAC_128)
    } else {
        None
    }
}

/// Generate 16 random challenge bytes from `/dev/urandom` (with time fallback).
pub fn random_challenge_16() -> [u8; 16] {
    let mut out = [0u8; 16];
    if let Ok(mut f) = File::open("/dev/urandom") {
        if f.read_exact(&mut out).is_ok() {
            return out;
        }
    }
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0x1234_5678_9abc_def0);
    let seed = nanos.to_be_bytes();
    aes128_cmac(&MSK_NAME_IDENTITY, &seed)
}

/// ITU-T G.988 Clause 9.13.11 Step 2:
/// `ONU_result = AES-CMAC(PSK, crypto_cap || OLT_challenge || ONU_challenge || 0x00*8)`.
pub fn onu_authentication_result(
    psk: &[u8; 16],
    crypto_cap: u8,
    olt_challenge: &[u8],
    onu_challenge: &[u8],
) -> [u8; 16] {
    let mut msg = Vec::with_capacity(1 + olt_challenge.len() + onu_challenge.len() + 8);
    msg.push(crypto_cap);
    msg.extend_from_slice(olt_challenge);
    msg.extend_from_slice(onu_challenge);
    msg.extend_from_slice(&PEER_1_IDENTITY);
    aes128_cmac(psk, &msg)
}

/// ITU-T G.988 Clause 9.13.11 Step 3:
/// `OLT_result = AES-CMAC(PSK, crypto_cap || ONU_challenge || OLT_challenge || ONU_serial_number)`.
pub fn olt_authentication_result(
    psk: &[u8; 16],
    crypto_cap: u8,
    onu_challenge: &[u8],
    olt_challenge: &[u8],
    onu_serial: &[u8; 8],
) -> [u8; 16] {
    let mut msg = Vec::with_capacity(1 + onu_challenge.len() + olt_challenge.len() + 8);
    msg.push(crypto_cap);
    msg.extend_from_slice(onu_challenge);
    msg.extend_from_slice(olt_challenge);
    msg.extend_from_slice(onu_serial);
    aes128_cmac(psk, &msg)
}

/// ITU-T G.988 Clause 9.13.11 Master Session Key:
/// `MSK = AES-CMAC(PSK, OLT_challenge || ONU_challenge)`.
pub fn master_session_key(
    psk: &[u8; 16],
    olt_challenge: &[u8],
    onu_challenge: &[u8],
) -> [u8; 16] {
    let mut msg = Vec::with_capacity(olt_challenge.len() + onu_challenge.len());
    msg.extend_from_slice(olt_challenge);
    msg.extend_from_slice(onu_challenge);
    aes128_cmac(psk, &msg)
}

/// ITU-T G.988 Clause 9.13.11 Master Session Key Name:
/// `MSKname = AES-CMAC(PSK, ONU_challenge || OLT_challenge || 0x31415926535897933141592653589793)`.
///
/// Note: unlike MSK, MSKname places `ONU_challenge` BEFORE `OLT_challenge`.
pub fn master_session_key_name(
    psk: &[u8; 16],
    onu_challenge: &[u8],
    olt_challenge: &[u8],
) -> [u8; 16] {
    let mut msg = Vec::with_capacity(onu_challenge.len() + olt_challenge.len() + 16);
    msg.extend_from_slice(onu_challenge);
    msg.extend_from_slice(olt_challenge);
    msg.extend_from_slice(&MSK_NAME_IDENTITY);
    aes128_cmac(psk, &msg)
}

/// Update a Class 332 17-byte row-indexed table (attr 2 OLT challenge / attr 7 OLT result).
/// Row byte 0 is the 1-based row number; row number 0 clears the entire table.
pub fn update_indexed_table(table: &mut BTreeMap<u8, [u8; 16]>, data: &[u8]) -> bool {
    if data.is_empty() || data.len() % 17 != 0 {
        return false;
    }
    for row in data.chunks_exact(17) {
        let row_num = row[0];
        if row_num == 0 {
            table.clear();
        } else {
            let mut block = [0u8; 16];
            block.copy_from_slice(&row[1..17]);
            table.insert(row_num, block);
        }
    }
    true
}

/// Concatenate ordered 16-byte rows from an indexed Class 332 table.
pub fn flatten_indexed_table(table: &BTreeMap<u8, [u8; 16]>) -> Vec<u8> {
    let mut out = Vec::with_capacity(table.len() * 16);
    for block in table.values() {
        out.extend_from_slice(block);
    }
    out
}

/// Encode indexed rows in wire format (`[row_num, data[16]]`) for GET/GET_NEXT.
pub fn encode_indexed_table_wire(table: &BTreeMap<u8, [u8; 16]>) -> Vec<u8> {
    let mut out = Vec::with_capacity(table.len() * 17);
    for (&row_num, block) in table {
        out.push(row_num);
        out.extend_from_slice(block);
    }
    out
}

/// Update Class 332 attr 11 (`Broadcast key table`, 18-byte rows):
/// - byte 0 bits `1..0` = row control (`1`=set row, `2`=clear row, `3`=clear table)
/// - byte 1 = row identifier (key index + fragment index)
/// - bytes `2..18` = 16-byte key fragment
pub fn update_broadcast_key_table(table: &mut BTreeMap<u8, [u8; 18]>, data: &[u8]) -> bool {
    if data.is_empty() || data.len() % 18 != 0 {
        return false;
    }
    for row in data.chunks_exact(18) {
        let ctrl = row[0] & 0x03;
        let row_id = row[1];
        match ctrl {
            0x01 => {
                let mut entry = [0u8; 18];
                entry.copy_from_slice(row);
                entry[0] &= !0x03; // stored rows clear write-control bits
                table.insert(row_id, entry);
            }
            0x02 => {
                table.remove(&row_id);
            }
            0x03 => {
                table.clear();
            }
            _ => {
                // Some OLTs write control bits in the upper nibble (bits 7..6).
                let hi_ctrl = (row[0] >> 6) & 0x03;
                match hi_ctrl {
                    0x00 => {
                        let mut entry = [0u8; 18];
                        entry.copy_from_slice(row);
                        table.insert(row_id, entry);
                    }
                    0x01 => {
                        table.remove(&row_id);
                    }
                    0x02 | 0x03 => {
                        table.clear();
                    }
                    _ => {}
                }
            }
        }
    }
    true
}

pub fn encode_broadcast_key_table(table: &BTreeMap<u8, [u8; 18]>) -> Vec<u8> {
    let mut out = Vec::with_capacity(table.len() * 18);
    for row in table.values() {
        out.extend_from_slice(row);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn aes128_matches_fips197_appendix_b() {
        let key: [u8; 16] = [
            0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
            0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
        ];
        let pt: [u8; 16] = [
            0x32, 0x43, 0xf6, 0xa8, 0x88, 0x5a, 0x30, 0x8d,
            0x31, 0x31, 0x98, 0xa2, 0xe0, 0x37, 0x07, 0x34,
        ];
        let expected: [u8; 16] = [
            0x39, 0x25, 0x84, 0x1d, 0x02, 0xdc, 0x09, 0xfb,
            0xdc, 0x11, 0x85, 0x97, 0x19, 0x6a, 0x0b, 0x32,
        ];
        assert_eq!(aes128_encrypt_block(&key, &pt), expected);
    }

    #[test]
    fn aes128_cmac_matches_rfc4493_vectors() {
        let key: [u8; 16] = [
            0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
            0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
        ];
        // Example 1: 0 bytes
        assert_eq!(
            aes128_cmac(&key, &[]),
            [
                0xbb, 0x1d, 0x69, 0x29, 0xe9, 0x59, 0x37, 0x28,
                0x7f, 0xa3, 0x7d, 0x12, 0x9b, 0x75, 0x67, 0x46,
            ]
        );
        // Example 2: 16 bytes
        let m16: [u8; 16] = [
            0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
            0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
        ];
        assert_eq!(
            aes128_cmac(&key, &m16),
            [
                0x07, 0x0a, 0x16, 0xb4, 0x6b, 0x4d, 0x41, 0x44,
                0xf7, 0x9b, 0xdd, 0x9d, 0xd0, 0x4a, 0x28, 0x7c,
            ]
        );
        // Example 3: 40 bytes
        let m40: [u8; 40] = [
            0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
            0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
            0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c,
            0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
            0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11,
        ];
        assert_eq!(
            aes128_cmac(&key, &m40),
            [
                0xdf, 0xa6, 0x67, 0x47, 0xde, 0x9a, 0xe6, 0x30,
                0x30, 0xca, 0x32, 0x61, 0x14, 0x97, 0xc8, 0x27,
            ]
        );
        // Example 4: 64 bytes
        let m64: [u8; 64] = [
            0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
            0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
            0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c,
            0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
            0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11,
            0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef,
            0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17,
            0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10,
        ];
        assert_eq!(
            aes128_cmac(&key, &m64),
            [
                0x51, 0xf0, 0xbe, 0xbf, 0x7e, 0x3b, 0x9d, 0x92,
                0xfc, 0x49, 0x74, 0x17, 0x79, 0x36, 0x3c, 0xfe,
            ]
        );
    }

    #[test]
    fn g988_msk_and_msk_name_match_openssl_vectors() {
        let olt: [u8; 16] = std::array::from_fn(|i| i as u8);
        let onu: [u8; 16] = std::array::from_fn(|i| (i + 16) as u8);
        // Independently verified with OpenSSL `dgst -mac cmac -macopt cipher:aes-128-cbc`:
        // MSK = AES-CMAC(0x00*16, OLT || ONU)
        assert_eq!(
            master_session_key(&DEFAULT_PSK, &olt, &onu),
            [
                0x66, 0x43, 0x12, 0x04, 0xb3, 0xe9, 0xed, 0x37,
                0x80, 0x19, 0xa8, 0xf6, 0x44, 0xdd, 0x9c, 0xab,
            ]
        );
        // MSKname = AES-CMAC(0x00*16, ONU || OLT || 0x31415926535897933141592653589793)
        assert_eq!(
            master_session_key_name(&DEFAULT_PSK, &onu, &olt),
            [
                0xd1, 0xf9, 0x6e, 0x79, 0x85, 0xbc, 0x3e, 0xc3,
                0x71, 0xb1, 0xcc, 0xc2, 0x71, 0xe2, 0x4f, 0x7f,
            ]
        );
        // Must differ if OLT/ONU order were accidentally swapped.
        assert_ne!(
            master_session_key_name(&DEFAULT_PSK, &onu, &olt),
            master_session_key_name(&DEFAULT_PSK, &olt, &onu)
        );
    }

    #[test]
    fn broadcast_key_table_set_clear_and_clear_all() {
        let mut tbl = BTreeMap::new();
        let mut row1 = [0u8; 18];
        row1[0] = 0x01; // set
        row1[1] = 0x10; // key 1 frag 0
        row1[2..18].copy_from_slice(&[0xaa; 16]);
        assert!(update_broadcast_key_table(&mut tbl, &row1));
        assert_eq!(tbl.len(), 1);
        assert_eq!(&tbl[&0x10][2..18], &[0xaa; 16]);

        let mut row2 = [0u8; 18];
        row2[0] = 0x02; // clear row
        row2[1] = 0x10;
        assert!(update_broadcast_key_table(&mut tbl, &row2));
        assert!(tbl.is_empty());

        assert!(update_broadcast_key_table(&mut tbl, &row1));
        let mut clear_all = [0u8; 18];
        clear_all[0] = 0x03;
        assert!(update_broadcast_key_table(&mut tbl, &clear_all));
        assert!(tbl.is_empty());
    }
}
