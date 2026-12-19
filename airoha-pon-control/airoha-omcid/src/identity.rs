// SPDX-License-Identifier: GPL-2.0-only
//! NVMEM (sysfs) identity reader, explicit override file and writeback.
//!
//! No raw MMIO is used.  The three standard Airoha/OpenWrt NVMEM cells are
//! `ri`, `factory` and `bosa`.  The reader understands:
//!
//! * text key=value cells (with comments and NUL-separated records),
//! * the Nokia XG-040G RI layout (12-byte ASCII PON serial at offset 26,
//!   board MAC at offset 62, raw VSSN copy at offset 88),
//! * the compact H3C and FiberHome factory serial offsets used by the
//!   OpenWrt `03_pon_data` board data, and
//! * a conservative binary scan for known four-character OMCI vendor IDs
//!   followed by eight printable serial characters.
//!
//! Override files and writeback are plain regular files.  A writeback is
//! refused unless the caller passes `--opt-in` explicitly.

use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use crate::error::Error;
use crate::vendor;

const MAX_NVMEM_BYTES: u64 = 4 * 1024 * 1024;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Identity {
    /// Four-character OMCI vendor ID (e.g. HWTC, ZTEG, ALCL).
    pub vendor_id: Option<[u8; 4]>,
    /// Display vendor name from a key=value override.
    pub vendor_name: Option<String>,
    /// Eight-octet ONU serial number used by ONU-G/ONU2-G attribute 3.
    pub serial_number: Option<[u8; 8]>,
    pub loid: Option<String>,
    pub password: Option<String>,
    pub reg_id: Option<u32>,
    pub equipment_id: Option<String>,
    pub version: Option<String>,
    pub mac: Option<[u8; 6]>,
    pub bosa_vendor: Option<String>,
}

impl Identity {
    pub fn vendor_id_string(&self) -> String {
        self.vendor_id
            .map(|bytes| String::from_utf8_lossy(&bytes).into_owned())
            .unwrap_or_default()
    }

    pub fn serial_hex(&self) -> String {
        self.serial_number
            .map(|bytes| bytes.iter().map(|byte| format!("{byte:02x}")).collect::<String>())
            .unwrap_or_default()
    }

    pub fn serial_display(&self) -> String {
        match self.serial_number {
            Some(bytes) if bytes.iter().all(|byte| byte.is_ascii_graphic() || *byte == b' ') => {
                String::from_utf8_lossy(&bytes).trim_end().to_string()
            }
            Some(bytes) => bytes.iter().map(|byte| format!("{byte:02x}")).collect(),
            None => String::new(),
        }
    }

    pub fn mac_string(&self) -> String {
        self.mac
            .map(|bytes| {
                bytes
                    .iter()
                    .map(|byte| format!("{byte:02x}"))
                    .collect::<Vec<_>>()
                    .join(":")
            })
            .unwrap_or_default()
    }

    pub fn merge_from(&mut self, other: &Identity) {
        if other.vendor_id.is_some() {
            self.vendor_id = other.vendor_id;
        }
        if other.vendor_name.is_some() {
            self.vendor_name = other.vendor_name.clone();
        }
        if other.serial_number.is_some() {
            self.serial_number = other.serial_number;
        }
        if other.loid.is_some() {
            self.loid = other.loid.clone();
        }
        if other.password.is_some() {
            self.password = other.password.clone();
        }
        if other.reg_id.is_some() {
            self.reg_id = other.reg_id;
        }
        if other.equipment_id.is_some() {
            self.equipment_id = other.equipment_id.clone();
        }
        if other.version.is_some() {
            self.version = other.version.clone();
        }
        if other.mac.is_some() {
            self.mac = other.mac;
        }
        if other.bosa_vendor.is_some() {
            self.bosa_vendor = other.bosa_vendor.clone();
        }
    }

    /// Parse `key=value` (or whitespace-separated key/value) text.  Unknown
    /// keys are ignored so that a newer board cell does not break older
    /// userspace.  NUL bytes are treated as line separators.
    pub fn from_text(data: &str) -> Result<Identity, Error> {
        let mut identity = Identity::default();
        let normalized = data.replace('\0', "\n");
        for raw_line in normalized.lines() {
            let line = raw_line.trim();
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }
            let (key, raw_value) = if let Some((key, value)) = line.split_once('=') {
                (key.trim(), value.trim())
            } else if let Some((key, value)) = line.split_once(':') {
                if key.chars().all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-') {
                    (key.trim(), value.trim())
                } else {
                    continue;
                }
            } else {
                let mut parts = line.splitn(2, char::is_whitespace);
                match (parts.next(), parts.next()) {
                    (Some(key), Some(value)) => (key.trim(), value.trim()),
                    _ => continue,
                }
            };
            // Preserve '#' inside password values and quoted literals.
            let unquoted = strip_quotes(raw_value);
            let value = if raw_value.starts_with('"') ||
                raw_value.starts_with('\'') ||
                key.eq_ignore_ascii_case("password") ||
                key.eq_ignore_ascii_case("loid") ||
                key.eq_ignore_ascii_case("logical_password") ||
                key.eq_ignore_ascii_case("logical_passwd")
            {
                unquoted
            } else {
                unquoted.split('#').next().unwrap_or(unquoted).trim()
            };
            identity.apply_kv(key, value)?;
        }
        Ok(identity)
    }

    pub fn apply_kv(&mut self, key: &str, value: &str) -> Result<(), Error> {
        let normalized: String = key
            .chars()
            .filter(|c| c.is_ascii_alphanumeric())
            .map(|c| c.to_ascii_lowercase())
            .collect();
        let value = value.trim();
        match normalized.as_str() {
            "vendor" | "vendorid" | "onuvendor" | "onuvendorid" => {
                let parsed = parse_vendor_id(value)?;
                self.vendor_id = Some(parsed);
                self.vendor_name = Some(value.to_string());
            }
            "vendorname" => {
                self.vendor_name = Some(value.to_string());
                if let Ok(parsed) = parse_vendor_id(value) {
                    self.vendor_id = Some(parsed);
                }
            }
            "serial" | "sn" | "ponsn" | "serialnumber" | "pon" => {
                let (vendor, serial) = parse_serial_value(value)?;
                if let Some(vendor) = vendor {
                    self.vendor_id = Some(vendor);
                    self.vendor_name = Some(String::from_utf8_lossy(&vendor).into_owned());
                }
                self.serial_number = Some(serial);
            }
            "loid" | "logicalonuid" | "logicalid" => {
                if value.len() > 64 {
                    return Err(Error::InvalidInput("LOID exceeds 64 bytes".into()));
                }
                self.loid = Some(value.to_string());
            }
            "password" | "logicalpassword" | "logicalpasswd" => {
                if value.len() > 64 {
                    return Err(Error::InvalidInput("password exceeds 64 bytes".into()));
                }
                self.password = Some(value.to_string());
            }
            "regid" | "registrationid" | "registerid" => {
                self.reg_id = Some(parse_u32(value)?);
            }
            "equipmentid" | "equipid" | "boardid" | "productname" => {
                self.equipment_id = Some(value.to_string());
            }
            "version" | "softwareversion" | "firmwareversion" | "hwversion" => {
                self.version = Some(value.to_string());
            }
            "mac" | "boardmac" | "macaddress" | "basemac" => {
                self.mac = Some(parse_mac(value)?);
            }
            "bosavendor" | "bosamodulevendor" | "modulevendor" => {
                self.bosa_vendor = Some(value.to_string());
            }
            "vendoridhex" => {
                let bytes = parse_hex(value)?;
                if bytes.len() != 4 {
                    return Err(Error::InvalidInput("vendor_id_hex must be 4 bytes".into()));
                }
                let mut vendor = [0u8; 4];
                vendor.copy_from_slice(&bytes);
                self.vendor_id = Some(vendor);
            }
            "serialhex" | "snhex" => {
                let bytes = parse_hex(value)?;
                if bytes.len() != 8 {
                    return Err(Error::InvalidInput("serial_hex must be 8 bytes".into()));
                }
                let mut serial = [0u8; 8];
                serial.copy_from_slice(&bytes);
                self.serial_number = Some(serial);
            }
            _ => {}
        }
        Ok(())
    }

    /// Parse a cell according to its likely format.  The `ri` cell gets the
    /// Nokia RI decoder first; all cells accept text or a conservative binary
    /// scan.
    pub fn from_cell(cell: &str, data: &[u8]) -> Result<Identity, Error> {
        if cell == "ri" {
            if let Some(identity) = parse_nokia_ri(data) {
                return Ok(identity);
            }
        }
        if cell == "bosa" {
            let mut identity = Identity::default();
            if let Some(vendor) = detect_bosa_vendor(data) {
                identity.bosa_vendor = Some(vendor);
                return Ok(identity);
            }
        }
        if looks_like_text(data) {
            if let Ok(text) = std::str::from_utf8(data) {
                if let Ok(identity) = Identity::from_text(text) {
                    if !identity.is_empty() {
                        return Ok(identity);
                    }
                }
            }
        }
        let mut identity = parse_binary_identity(data);
        if cell == "bosa" {
            if let Some(vendor) = detect_bosa_vendor(data) {
                identity.bosa_vendor = Some(vendor);
            }
        }
        Ok(identity)
    }

    pub fn is_empty(&self) -> bool {
        self.vendor_id.is_none()
            && self.vendor_name.is_none()
            && self.serial_number.is_none()
            && self.loid.is_none()
            && self.password.is_none()
            && self.reg_id.is_none()
            && self.equipment_id.is_none()
            && self.version.is_none()
            && self.mac.is_none()
            && self.bosa_vendor.is_none()
    }

    pub fn to_override_text(&self) -> Result<String, Error> {
        let mut out = String::from("# SPDX-License-Identifier: GPL-2.0-only\n");
        out.push_str("# Airoha OMCI identity override. Written with explicit --opt-in.\n");
        if let Some(vendor) = self.vendor_id {
            out.push_str(&format!("vendor_id={}\n", String::from_utf8_lossy(&vendor)));
        }
        if let Some(vendor_name) = &self.vendor_name {
            validate_line_value(vendor_name)?;
            out.push_str(&format!("vendor_name={vendor_name}\n"));
        }
        if let Some(serial) = self.serial_number {
            out.push_str(&format!(
                "serial_hex={}\n",
                serial.iter().map(|byte| format!("{byte:02x}")).collect::<String>()
            ));
        }
        if let Some(loid) = &self.loid {
            validate_line_value(loid)?;
            out.push_str(&format!("loid={loid}\n"));
        }
        if let Some(password) = &self.password {
            validate_line_value(password)?;
            out.push_str(&format!("password={password}\n"));
        }
        if let Some(reg_id) = self.reg_id {
            out.push_str(&format!("reg_id={reg_id}\n"));
        }
        if let Some(equipment) = &self.equipment_id {
            validate_line_value(equipment)?;
            out.push_str(&format!("equipment_id={equipment}\n"));
        }
        if let Some(version) = &self.version {
            validate_line_value(version)?;
            out.push_str(&format!("version={version}\n"));
        }
        if let Some(mac) = self.mac {
            out.push_str(&format!("mac={}\n", mac_string(mac)));
        }
        if let Some(bosa_vendor) = &self.bosa_vendor {
            validate_line_value(bosa_vendor)?;
            out.push_str(&format!("bosa_vendor={bosa_vendor}\n"));
        }
        Ok(out)
    }

    /// Atomic writeback to a caller-selected regular file.  Refuses symlink
    /// targets and requires the explicit `opt_in` flag.
    pub fn write_override_file(&self, path: &Path, opt_in: bool) -> Result<(), Error> {
        if !opt_in {
            return Err(Error::InvalidInput(
                "identity writeback requires explicit --opt-in".into(),
            ));
        }
        if let Ok(metadata) = fs::symlink_metadata(path) {
            if metadata.file_type().is_symlink() {
                return Err(Error::InvalidInput(format!(
                    "refusing to write identity override through symlink {}",
                    path.display()
                )));
            }
            if metadata.is_dir() {
                return Err(Error::InvalidInput(format!(
                    "identity override target {} is a directory",
                    path.display()
                )));
            }
        }
        let text = self.to_override_text()?;
        let parent = path.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."));
        let pid = std::process::id();
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0);
        let temp = parent.join(format!(".airoha-omci-identity-{pid}-{nanos}.tmp"));
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(&temp)
            .map_err(|err| Error::Io(err))?;
        if let Err(err) = file.write_all(text.as_bytes()).and_then(|_| file.sync_all()) {
            let _ = fs::remove_file(&temp);
            return Err(Error::Io(err));
        }
        drop(file);
        if let Err(err) = fs::rename(&temp, path) {
            let _ = fs::remove_file(&temp);
            return Err(Error::Io(err));
        }
        if let Ok(dir) = File::open(parent) {
            let _ = dir.sync_all();
        }
        Ok(())
    }
}

fn strip_quotes(value: &str) -> &str {
    let bytes = value.as_bytes();
    if bytes.len() >= 2
        && ((bytes[0] == b'"' && bytes[bytes.len() - 1] == b'"')
            || (bytes[0] == b'\'' && bytes[bytes.len() - 1] == b'\''))
    {
        &value[1..value.len() - 1]
    } else {
        value
    }
}

fn validate_line_value(value: &str) -> Result<(), Error> {
    if value.contains('\n') || value.contains('\r') || value.contains('\0') {
        return Err(Error::InvalidInput("identity field contains a line control character".into()));
    }
    Ok(())
}

fn parse_hex(value: &str) -> Result<Vec<u8>, Error> {
    let hex = value.trim().trim_start_matches("0x").trim_start_matches("0X");
    if hex.len() % 2 != 0 || hex.is_empty() {
        return Err(Error::InvalidInput(format!("invalid hex value {value:?}")));
    }
    let mut out = Vec::with_capacity(hex.len() / 2);
    for pair in hex.as_bytes().chunks_exact(2) {
        let text = std::str::from_utf8(pair).map_err(|_| Error::InvalidInput("invalid hex".into()))?;
        let byte = u8::from_str_radix(text, 16)
            .map_err(|_| Error::InvalidInput(format!("invalid hex byte {text:?}")))?;
        out.push(byte);
    }
    Ok(out)
}

fn parse_u32(value: &str) -> Result<u32, Error> {
    let trimmed = value.trim();
    if let Some(hex) = trimmed.strip_prefix("0x").or_else(|| trimmed.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16)
            .map_err(|_| Error::InvalidInput(format!("invalid u32 {value:?}")))
    } else {
        trimmed
            .parse::<u32>()
            .map_err(|_| Error::InvalidInput(format!("invalid u32 {value:?}")))
    }
}

fn parse_vendor_id(value: &str) -> Result<[u8; 4], Error> {
    let bytes = value.trim().as_bytes();
    if bytes.len() != 4 || !bytes.iter().all(|byte| byte.is_ascii_graphic()) {
        return Err(Error::InvalidInput(format!(
            "vendor id must be four printable ASCII characters, got {value:?}"
        )));
    }
    let mut vendor = [0u8; 4];
    vendor.copy_from_slice(bytes);
    Ok(vendor)
}

pub fn parse_mac(value: &str) -> Result<[u8; 6], Error> {
    let digits: String = value.chars().filter(|c| c.is_ascii_hexdigit()).collect();
    if digits.len() != 12 {
        return Err(Error::InvalidInput(format!("MAC address must have 12 hex digits: {value:?}")));
    }
    let bytes = parse_hex(&digits)?;
    let mut mac = [0u8; 6];
    mac.copy_from_slice(&bytes);
    Ok(mac)
}

fn mac_string(bytes: [u8; 6]) -> String {
    bytes
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect::<Vec<_>>()
        .join(":")
}

/// Parse a serial specification from CLI or NVMEM text.  Accepted forms:
/// 16 hex digits (eight octets), 12 printable characters (vendor + 8-byte
/// serial), or 8 printable characters (serial without a vendor prefix).
pub fn parse_serial_value(value: &str) -> Result<(Option<[u8; 4]>, [u8; 8]), Error> {
    let trimmed = value.trim();
    let hex_candidate = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
        .unwrap_or(trimmed);
    if hex_candidate.len() == 16 && hex_candidate.chars().all(|c| c.is_ascii_hexdigit()) {
        let bytes = parse_hex(hex_candidate)?;
        let mut serial = [0u8; 8];
        serial.copy_from_slice(&bytes);
        return Ok((None, serial));
    }
    if trimmed.len() == 12 && trimmed.as_bytes().iter().all(|byte| byte.is_ascii_graphic()) {
        let mut vendor = [0u8; 4];
        vendor.copy_from_slice(&trimmed.as_bytes()[..4]);
        let mut serial = [0u8; 8];
        serial.copy_from_slice(&trimmed.as_bytes()[4..]);
        return Ok((Some(vendor), serial));
    }
    if trimmed.len() == 8 && trimmed.as_bytes().iter().all(|byte| byte.is_ascii_graphic()) {
        let mut serial = [0u8; 8];
        serial.copy_from_slice(trimmed.as_bytes());
        return Ok((None, serial));
    }
    Err(Error::InvalidInput(format!(
        "serial must be 16 hex digits, 12 printable chars (vendor+serial) or 8 printable chars: {value:?}"
    )))
}

fn looks_like_text(data: &[u8]) -> bool {
    if data.is_empty() {
        return false;
    }
    let sample = &data[..data.len().min(4096)];
    let printable = sample
        .iter()
        .filter(|byte| **byte == b'\0' || **byte == b'\n' || **byte == b'\r' || **byte == b'\t' || (0x20..=0x7e).contains(*byte))
        .count();
    printable * 100 >= sample.len() * 85
}

fn is_printable_serial(bytes: &[u8]) -> bool {
    bytes.len() == 8 && bytes.iter().all(|byte| byte.is_ascii_alphanumeric() || matches!(*byte, b'-' | b'_'))
}

fn parse_nokia_ri(data: &[u8]) -> Option<Identity> {
    if data.len() < 100 {
        return None;
    }
    let ascii_field = |offset: usize, len: usize| -> Option<&[u8]> {
        let field = data.get(offset..offset + len)?;
        if field.iter().all(|byte| *byte == 0 || (0x20..=0x7e).contains(byte)) {
            Some(field)
        } else {
            None
        }
    };
    let mut identity = Identity::default();
    if let Some(field) = ascii_field(26, 12) {
        let trimmed: Vec<u8> = field.iter().copied().skip_while(|b| *b == 0).take_while(|b| *b != 0).collect();
        if trimmed.len() == 12 && trimmed.iter().all(|byte| byte.is_ascii_graphic()) {
            if let Ok((vendor, serial)) = parse_serial_value(std::str::from_utf8(&trimmed).ok()?) {
                identity.vendor_id = vendor;
                identity.serial_number = Some(serial);
            }
        }
    }
    if identity.serial_number.is_none() {
        if let Some(field) = ascii_field(88, 12) {
            let trimmed: Vec<u8> = field.iter().copied().skip_while(|b| *b == 0).take_while(|b| *b != 0).collect();
            if trimmed.len() == 12 && trimmed.iter().all(|byte| byte.is_ascii_graphic()) {
                if let Ok((vendor, serial)) = parse_serial_value(std::str::from_utf8(&trimmed).ok()?) {
                    identity.vendor_id = vendor;
                    identity.serial_number = Some(serial);
                }
            }
        }
    }
    if data.len() >= 68 {
        let mac = &data[62..68];
        if mac.iter().any(|byte| *byte != 0 && *byte != 0xff) {
            let mut out = [0u8; 6];
            out.copy_from_slice(mac);
            identity.mac = Some(out);
        }
    }
    if identity.is_empty() {
        None
    } else {
        Some(identity)
    }
}

fn parse_binary_identity(data: &[u8]) -> Identity {
    let mut identity = Identity::default();
    // Known compact factory layouts used by OpenWrt board data.
    for offset in [96usize, 162usize] {
        if data.len() >= offset + 12 {
            let field = &data[offset..offset + 12];
            if field.iter().all(|byte| byte.is_ascii_alphanumeric()) {
                if let Ok(text) = std::str::from_utf8(field) {
                    if let Ok((vendor, serial)) = parse_serial_value(text) {
                        if let Some(vendor_id) = vendor {
                            identity.vendor_id = Some(vendor_id);
                            identity.serial_number = Some(serial);
                            break;
                        }
                    }
                }
            }
        }
    }
    if identity.serial_number.is_none() {
        const KNOWN: &[&[u8; 4]] = &[
            b"HWTC", b"ZTEG", b"ALCL", b"FHTT", b"H3CT", b"BELL", b"BLTC", b"BLLC", b"SCOM", b"GDOC",
        ];
        for needle in KNOWN {
            if let Some(pos) = data.windows(4).position(|window| window == *needle) {
                if data.len() >= pos + 12 && is_printable_serial(&data[pos + 4..pos + 12]) {
                    let mut serial = [0u8; 8];
                    serial.copy_from_slice(&data[pos + 4..pos + 12]);
                    let mut vendor = [0u8; 4];
                    vendor.copy_from_slice(*needle);
                    identity.vendor_id = Some(vendor);
                    identity.serial_number = Some(serial);
                    break;
                }
            }
        }
    }
    if identity.vendor_id.is_none() {
        if let Some(pos) = data.windows(8).position(|window| {
            window[..4].iter().all(|byte| byte.is_ascii_graphic())
                && window[4..].iter().all(|byte| byte.is_ascii_alphanumeric())
                && vendor::all_profiles()
                    .iter()
                    .any(|profile| profile.vendor_ids.iter().any(|id| id.as_bytes() == &window[..4]))
        }) {
            if pos + 12 > data.len() {
                return identity;
            }
            let mut vendor = [0u8; 4];
            vendor.copy_from_slice(&data[pos..pos + 4]);
            let mut serial = [0u8; 8];
            serial.copy_from_slice(&data[pos + 4..pos + 12]);
            identity.vendor_id = Some(vendor);
            identity.serial_number = Some(serial);
        }
    }
    identity
}

fn detect_bosa_vendor(data: &[u8]) -> Option<String> {
    const VENDORS: &[&str] = &["UX3363", "UX3320", "GN28L95", "EN7572"];
    for vendor in VENDORS {
        if data.windows(vendor.len()).any(|window| window.eq_ignore_ascii_case(vendor.as_bytes())) {
            return Some((*vendor).to_string());
        }
    }
    if let Ok(text) = std::str::from_utf8(data) {
        let normalized = text.replace('\0', "\n");
        for line in normalized.lines() {
            if let Some((key, value)) = line.trim().split_once('=') {
                let key: String = key.chars().filter(|c| c.is_ascii_alphanumeric()).collect();
                if key.eq_ignore_ascii_case("bosavendor") || key.eq_ignore_ascii_case("bosamodulevendor") {
                    let value = strip_quotes(value.trim());
                    if !value.is_empty() {
                        return Some(value.to_string());
                    }
                }
            }
        }
    }
    None
}

#[derive(Clone, Debug)]
pub struct NvmemPaths {
    pub ri: PathBuf,
    pub factory: PathBuf,
    pub bosa: PathBuf,
    pub override_file: Option<PathBuf>,
}

impl NvmemPaths {
    pub fn discover(
        ri: Option<&Path>,
        factory: Option<&Path>,
        bosa: Option<&Path>,
        override_file: Option<&Path>,
    ) -> Self {
        Self {
            ri: ri.map(Path::to_path_buf).unwrap_or_else(|| find_cell("ri")),
            factory: factory.map(Path::to_path_buf).unwrap_or_else(|| find_cell("factory")),
            bosa: bosa.map(Path::to_path_buf).unwrap_or_else(|| find_cell("bosa")),
            override_file: override_file.map(Path::to_path_buf),
        }
    }
}

pub fn find_cell(cell: &str) -> PathBuf {
    let candidates = [
        format!("/sys/firmware/airoha/nvmem/{cell}"),
        format!("/sys/firmware/airoha/{cell}"),
        format!("/sys/firmware/airoha/nvmem/cells/{cell}"),
        format!("/sys/bus/nvmem/devices/{cell}/nvmem"),
        format!("/sys/class/nvmem/{cell}/nvmem"),
    ];
    for candidate in &candidates {
        if Path::new(candidate).exists() {
            return PathBuf::from(candidate);
        }
    }
    PathBuf::from(&candidates[0])
}

fn read_cell(path: &Path) -> Result<Option<Vec<u8>>, Error> {
    match File::open(path) {
        Ok(mut file) => {
            let mut data = Vec::new();
            let mut limited = (&mut file).take(MAX_NVMEM_BYTES);
            limited.read_to_end(&mut data).map_err(Error::Io)?;
            Ok(Some(data))
        }
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(err) if err.kind() == std::io::ErrorKind::PermissionDenied => {
            Err(Error::InvalidInput(format!("permission denied reading {}", path.display())))
        }
        Err(err) => Err(Error::Io(err)),
    }
}

impl Identity {
    /// Read `ri`, `factory`, `bosa`, then apply an optional override file.
    /// A missing cell is not an error; a malformed explicit override is.
    pub fn load(paths: &NvmemPaths) -> Result<Self, Error> {
        let mut identity = Identity::default();
        if let Some(data) = read_cell(&paths.bosa)? {
            let from_bosa = Identity::from_cell("bosa", &data)?;
            identity.merge_from(&from_bosa);
        }
        if let Some(data) = read_cell(&paths.ri)? {
            let from_ri = Identity::from_cell("ri", &data)?;
            identity.merge_from(&from_ri);
        }
        if let Some(data) = read_cell(&paths.factory)? {
            let from_factory = Identity::from_cell("factory", &data)?;
            identity.merge_from(&from_factory);
        }
        if let Some(path) = &paths.override_file {
            let mut file = File::open(path).map_err(|err| {
                Error::NotFound(format!("identity override {}: {err}", path.display()))
            })?;
            let mut data = Vec::new();
            let mut limited = (&mut file).take(MAX_NVMEM_BYTES);
            limited.read_to_end(&mut data).map_err(Error::Io)?;
            let text = std::str::from_utf8(&data)
                .map_err(|_| Error::InvalidInput("identity override is not UTF-8".into()))?;
            let override_identity = Identity::from_text(text)?;
            identity.merge_from(&override_identity);
        }
        Ok(identity)
    }

    /// Apply explicit CLI key/value pairs last, giving them highest precedence.
    pub fn apply_pairs(&mut self, pairs: &[(String, String)]) -> Result<(), Error> {
        for (key, value) in pairs {
            self.apply_kv(key, value)?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> PathBuf {
        let nanos = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let dir = std::env::temp_dir().join(format!("airoha-identity-{tag}-{}-{nanos}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn parses_text_identity_and_serial_forms() {
        let text = "# board data\nvendor=HWTC\nserial=HWTC12345678\nloid=user@isp\npassword=secret\nreg_id=0x12\nmac=02:11:22:33:44:55\nbosa_vendor=UX3363\n";
        let id = Identity::from_text(text).unwrap();
        assert_eq!(id.vendor_id.as_ref().unwrap(), b"HWTC");
        assert_eq!(id.serial_number.unwrap(), *b"12345678");
        assert_eq!(id.vendor_id_string(), "HWTC");
        assert_eq!(id.loid.as_deref(), Some("user@isp"));
        assert_eq!(id.password.as_deref(), Some("secret"));
        assert_eq!(id.reg_id, Some(18));
        assert_eq!(id.mac, Some([0x02, 0x11, 0x22, 0x33, 0x44, 0x55]));
        assert_eq!(id.bosa_vendor.as_deref(), Some("UX3363"));

        let hex = Identity::from_text("serial=0001020304050607\n").unwrap();
        assert_eq!(hex.serial_number.unwrap(), [0, 1, 2, 3, 4, 5, 6, 7]);
        assert_eq!(hex.serial_hex(), "0001020304050607");

        let only8 = Identity::from_text("sn=ABCDEFGH\n").unwrap();
        assert_eq!(only8.serial_number.unwrap(), *b"ABCDEFGH");
        assert!(only8.vendor_id.is_none());
        assert!(parse_serial_value("bad").is_err());
        assert!(parse_mac("not-a-mac").is_err());
    }

    #[test]
    fn parses_nokia_ri_layout() {
        let mut data = vec![0u8; 128];
        data[26..38].copy_from_slice(b"ALCL12345678");
        data[62..68].copy_from_slice(&[0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee]);
        data[88..100].copy_from_slice(b"ALCL12345678");
        let id = Identity::from_cell("ri", &data).unwrap();
        assert_eq!(id.vendor_id.unwrap(), *b"ALCL");
        assert_eq!(id.serial_number.unwrap(), *b"12345678");
        assert_eq!(id.mac.unwrap(), [0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee]);
    }

    #[test]
    fn parses_binary_factory_and_bosa_cells() {
        let mut factory = vec![0u8; 220];
        factory[96..108].copy_from_slice(b"H3CT0005EBF0");
        let id = Identity::from_cell("factory", &factory).unwrap();
        assert_eq!(id.vendor_id.unwrap(), *b"H3CT");
        assert_eq!(id.serial_number.unwrap(), *b"0005EBF0");

        let mut raw = vec![0x55u8; 32];
        raw[10..22].copy_from_slice(b"HWTC87654321");
        let id = Identity::from_cell("factory", &raw).unwrap();
        assert_eq!(id.vendor_id.unwrap(), *b"HWTC");
        assert_eq!(id.serial_number.unwrap(), *b"87654321");

        let bosa = b"\0\0UX3363 cal\0";
        let id = Identity::from_cell("bosa", bosa).unwrap();
        assert_eq!(id.bosa_vendor.as_deref(), Some("UX3363"));
    }

    #[test]
    fn override_precedence_and_opt_in_writeback() {
        let dir = temp_dir("override");
        let ri = dir.join("ri");
        let factory = dir.join("factory");
        let bosa = dir.join("bosa");
        let override_file = dir.join("identity.conf");
        fs::write(&ri, b"vendor=HWTC\nserial=HWTC11111111\nloid=from-ri\n").unwrap();
        fs::write(&factory, b"serial_hex=0102030405060708\n").unwrap();
        fs::write(&bosa, b"UX3320").unwrap();
        fs::write(&override_file, b"loid=from-override\nreg_id=7\n").unwrap();
        let paths = NvmemPaths {
            ri: ri.clone(),
            factory,
            bosa,
            override_file: Some(override_file.clone()),
        };
        let id = Identity::load(&paths).unwrap();
        // factory serial overrides ri serial; override file sets LOID and reg id.
        assert_eq!(id.serial_number.unwrap(), [1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(id.vendor_id.unwrap(), *b"HWTC");
        assert_eq!(id.loid.as_deref(), Some("from-override"));
        assert_eq!(id.reg_id, Some(7));
        assert_eq!(id.bosa_vendor.as_deref(), Some("UX3320"));

        let target = dir.join("written.conf");
        assert!(id.write_override_file(&target, false).is_err());
        assert!(!target.exists());
        id.write_override_file(&target, true).unwrap();
        let written = Identity::load(&NvmemPaths {
            ri: dir.join("missing-ri"),
            factory: dir.join("missing-factory"),
            bosa: dir.join("missing-bosa"),
            override_file: Some(target.clone()),
        })
        .unwrap();
        assert_eq!(written.vendor_id.unwrap(), *b"HWTC");
        assert_eq!(written.serial_number.unwrap(), [1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(written.loid.as_deref(), Some("from-override"));
        assert_eq!(written.reg_id, Some(7));
        fs::remove_dir_all(&dir).unwrap();
    }
}
