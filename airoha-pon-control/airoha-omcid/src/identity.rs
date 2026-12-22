// SPDX-License-Identifier: GPL-2.0-only
//! NVMEM (sysfs) identity reader, `/etc/board.json` field decoder, explicit
//! runtime override file and opt-in writeback.
//!
//! No raw MMIO is used and factory partitions are opened read-only.  The
//! standard Airoha/OpenWrt NVMEM cells are `ri`, `factory` and `bosa`.  The
//! reader understands:
//!
//! * text key=value cells (including `0xFF`-padded UBI factory volumes,
//!   comments and NUL-separated records),
//! * `/etc/board.json` `identity.targets.<name>.fields` offset/encoding maps,
//! * the Nokia XG-040G RI layout (12-byte ASCII PON serial at offset 26,
//!   board MAC at offset 62, raw VSSN copy at offset 88),
//! * the compact H3C and FiberHome factory serial offsets used by OpenWrt
//!   board data,
//! * read-only BOSA calibration header tags at offset `0x12000`, and
//! * a conservative binary scan for known four-character OMCI vendor IDs
//!   followed by eight printable serial characters.
//!
//! Security: factory passwords (`admin_password`, `password`, `root_password`,
//! `wifi_password`, `wpa_psk`) are never parsed, stored, printed, logged or
//! exported when reading raw NVMEM cells.

use std::collections::BTreeMap;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::os::unix::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use crate::error::Error;
use crate::vendor::{self, CarrierKind};

const MAX_NVMEM_BYTES: u64 = 4 * 1024 * 1024;
const MAX_BOARD_JSON_BYTES: u64 = 256 * 1024;
const BOSA_HEADER_OFFSET: usize = 0x12000;
const BOSA_HEADER_MIN_LEN: usize = 0x12100;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Identity {
    /// Four-character OMCI vendor ID (e.g. HWTC, ZTEG, ALCL, AXON).
    pub vendor_id: Option<[u8; 4]>,
    /// Display vendor name from a key=value override.
    pub vendor_name: Option<String>,
    /// Eight-octet ONU serial number used by ONU-G/ONU2-G attribute 3.
    pub serial_number: Option<[u8; 8]>,
    /// 12-character FSAN/PON serial (e.g. AXON10502603) when known.
    pub fsan: Option<String>,
    /// Chassis serial number when distinct from the 8-byte PON SN.
    pub chassis_serial: Option<String>,
    pub clei_code: Option<String>,
    pub manufacturer: Option<String>,
    pub loid: Option<String>,
    pub password: Option<String>,
    pub reg_id: Option<u32>,
    pub equipment_id: Option<String>,
    /// Generic version fallback used when hardware/software version is unset.
    pub version: Option<String>,
    pub hardware_version: Option<String>,
    pub software_version: Option<String>,
    pub operator_id: Option<String>,
    pub auth_mode: Option<String>,
    pub carrier: Option<String>,
    pub onu_type: Option<u8>,
    pub omcc_version: Option<u8>,
    pub disable_enhanced_security: Option<bool>,
    pub omci_psk: Option<[u8; 16]>,
    pub alloc_id_timeout: Option<u32>,
    /// Enable ALCL/Nokia HGU integrated port layout (VEIP 0xff01, CP 0xffff, ANI-G 0x8001 SR=1).
    pub alcl_hgu: Option<bool>,
    /// Enable verbose OMCI per-frame logging (class/instance/mask/result).
    pub log_verbose: Option<bool>,
    /// WAN/PON MAC address.
    pub mac: Option<[u8; 6]>,
    /// LAN base MAC address.
    pub lan_base_mac: Option<[u8; 6]>,
    pub bosa_vendor: Option<String>,
    /// Read-only calibration header tag detected at offset 0x12000.
    pub bosa_header: Option<String>,
    /// Filesystem path of the factory cell actually read.
    pub factory_source: Option<String>,
    /// True when an override file or CLI argument supplied identity fields.
    pub override_active: bool,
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

    pub fn fsan_string(&self) -> String {
        if let Some(fsan) = &self.fsan {
            return fsan.clone();
        }
        if let (Some(vendor), Some(serial)) = (self.vendor_id, self.serial_number) {
            if serial[..4] == vendor && vendor.iter().all(|b| b.is_ascii_graphic()) {
                let tail: String = serial[4..].iter().map(|b| format!("{b:02X}")).collect();
                return format!("{}{}", String::from_utf8_lossy(&vendor), tail);
            }
            if serial.iter().all(|b| b.is_ascii_graphic()) {
                return format!(
                    "{}{}",
                    String::from_utf8_lossy(&vendor),
                    String::from_utf8_lossy(&serial)
                );
            }
        }
        String::new()
    }

    pub fn serial_ascii(&self) -> String {
        if let Some(fsan) = &self.fsan {
            return fsan.clone();
        }
        if let (Some(vendor), Some(serial)) = (self.vendor_id, self.serial_number) {
            if serial[..4] == vendor && vendor.iter().all(|b| b.is_ascii_graphic()) {
                let tail: String = serial[4..].iter().map(|b| format!("{b:02X}")).collect();
                return format!("{}{}", String::from_utf8_lossy(&vendor), tail);
            }
        }
        self.serial_display()
    }

    pub fn mac_string(&self) -> String {
        self.mac.map(mac_string).unwrap_or_default()
    }

    pub fn wan_mac_string(&self) -> String {
        self.mac_string()
    }

    pub fn lan_base_mac_string(&self) -> String {
        self.lan_base_mac.map(mac_string).unwrap_or_default()
    }

    pub fn effective_hardware_version(&self) -> Option<&str> {
        self.hardware_version
            .as_deref()
            .filter(|s| !s.is_empty())
            .or_else(|| self.version.as_deref().filter(|s| !s.is_empty()))
    }

    pub fn effective_software_version(&self) -> Option<&str> {
        self.software_version
            .as_deref()
            .filter(|s| !s.is_empty())
            .or_else(|| self.version.as_deref().filter(|s| !s.is_empty()))
    }

    pub fn effective_carrier(&self) -> CarrierKind {
        self.carrier
            .as_deref()
            .and_then(CarrierKind::parse)
            .unwrap_or(CarrierKind::Auto)
    }

    pub fn effective_operator_id(&self) -> String {
        if let Some(op) = self.operator_id.as_deref().filter(|s| !s.is_empty()) {
            return op.to_string();
        }
        self.effective_carrier()
            .default_operator_id()
            .unwrap_or("")
            .to_string()
    }

    pub fn effective_auth_mode(&self) -> &'static str {
        if self
            .auth_mode
            .as_deref()
            .is_some_and(|m| m.eq_ignore_ascii_case("password"))
        {
            "password"
        } else {
            "loid"
        }
    }

    pub fn effective_onu_type(&self) -> u8 {
        self.onu_type.unwrap_or(0)
    }

    pub fn effective_omcc_version(&self) -> u8 {
        self.omcc_version.unwrap_or(0xa0)
    }

    pub fn enhanced_security_enabled(&self) -> bool {
        !self.disable_enhanced_security.unwrap_or(false)
    }

    pub fn alcl_hgu_enabled(&self) -> bool {
        self.alcl_hgu.unwrap_or(false)
    }

    pub fn verbose_logging(&self) -> bool {
        self.log_verbose.unwrap_or(false)
    }

    /// Return the 4-byte OMCI Vendor ID, dynamically following the first 4 bytes
    /// of the active 8-byte PON serial number when no explicit override was set.
    pub fn effective_vendor_id(&self) -> [u8; 4] {
        if let Some(vendor) = self.vendor_id {
            if vendor.iter().any(|&b| b != 0) {
                return vendor;
            }
        }
        if let Some(serial) = self.serial_number {
            if serial[..4].iter().all(|b| b.is_ascii_graphic()) {
                return [serial[0], serial[1], serial[2], serial[3]];
            }
        }
        [0u8; 4]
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
        if other.fsan.is_some() {
            self.fsan = other.fsan.clone();
        }
        if other.chassis_serial.is_some() {
            self.chassis_serial = other.chassis_serial.clone();
        }
        if other.clei_code.is_some() {
            self.clei_code = other.clei_code.clone();
        }
        if other.manufacturer.is_some() {
            self.manufacturer = other.manufacturer.clone();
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
        if other.hardware_version.is_some() {
            self.hardware_version = other.hardware_version.clone();
        }
        if other.software_version.is_some() {
            self.software_version = other.software_version.clone();
        }
        if other.operator_id.is_some() {
            self.operator_id = other.operator_id.clone();
        }
        if other.auth_mode.is_some() {
            self.auth_mode = other.auth_mode.clone();
        }
        if other.carrier.is_some() {
            self.carrier = other.carrier.clone();
        }
        if other.onu_type.is_some() {
            self.onu_type = other.onu_type;
        }
        if other.omcc_version.is_some() {
            self.omcc_version = other.omcc_version;
        }
        if other.disable_enhanced_security.is_some() {
            self.disable_enhanced_security = other.disable_enhanced_security;
        }
        if other.omci_psk.is_some() {
            self.omci_psk = other.omci_psk;
        }
        if other.alloc_id_timeout.is_some() {
            self.alloc_id_timeout = other.alloc_id_timeout;
        }
        if other.alcl_hgu.is_some() {
            self.alcl_hgu = other.alcl_hgu;
        }
        if other.log_verbose.is_some() {
            self.log_verbose = other.log_verbose;
        }
        if other.mac.is_some() {
            self.mac = other.mac;
        }
        if other.lan_base_mac.is_some() {
            self.lan_base_mac = other.lan_base_mac;
        }
        if other.bosa_vendor.is_some() {
            self.bosa_vendor = other.bosa_vendor.clone();
        }
        if other.bosa_header.is_some() {
            self.bosa_header = other.bosa_header.clone();
        }
        if other.factory_source.is_some() {
            self.factory_source = other.factory_source.clone();
        }
        if other.override_active {
            self.override_active = true;
        }
    }

    fn merge_missing_from(&mut self, other: &Identity) {
        if self.vendor_id.is_none() && other.vendor_id.is_some() {
            self.vendor_id = other.vendor_id;
        }
        if self.vendor_name.is_none() && other.vendor_name.is_some() {
            self.vendor_name = other.vendor_name.clone();
        }
        if self.serial_number.is_none() && other.serial_number.is_some() {
            self.serial_number = other.serial_number;
        }
        if self.fsan.is_none() && other.fsan.is_some() {
            self.fsan = other.fsan.clone();
        }
        if self.chassis_serial.is_none() && other.chassis_serial.is_some() {
            self.chassis_serial = other.chassis_serial.clone();
        }
        if self.mac.is_none() && other.mac.is_some() {
            self.mac = other.mac;
        }
        if self.lan_base_mac.is_none() && other.lan_base_mac.is_some() {
            self.lan_base_mac = other.lan_base_mac;
        }
    }

    /// Parse `key=value` (or whitespace-separated key/value) text from an
    /// explicit override file.  Unknown keys are ignored.  NUL bytes are
    /// treated as line separators.
    pub fn from_text(data: &str) -> Result<Identity, Error> {
        Self::from_text_inner(data, false)
    }

    /// Parse raw factory/NVMEM text, strictly skipping all factory secrets.
    pub fn from_factory_text(data: &str) -> Result<Identity, Error> {
        Self::from_text_inner(data, true)
    }

    fn from_text_inner(data: &str, is_factory: bool) -> Result<Identity, Error> {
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
                if key
                    .chars()
                    .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-')
                {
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
            let norm_key = normalize_key(key);
            if should_skip_key(&norm_key, is_factory) {
                continue;
            }
            // Preserve '#' inside password values, LOIDs, and quoted literals.
            let unquoted = strip_quotes(raw_value);
            let value = if raw_value.starts_with('"')
                || raw_value.starts_with('\'')
                || matches!(
                    norm_key.as_str(),
                    "password" | "loid" | "loidpassword" | "logicalpassword" | "logicalpasswd"
                )
            {
                unquoted
            } else {
                unquoted.split('#').next().unwrap_or(unquoted).trim()
            };
            identity.apply_kv_inner(key, value, is_factory)?;
        }
        Ok(identity)
    }

    pub fn apply_kv(&mut self, key: &str, value: &str) -> Result<(), Error> {
        self.apply_kv_inner(key, value, false)
    }

    fn apply_kv_inner(&mut self, key: &str, value: &str, is_factory: bool) -> Result<(), Error> {
        let normalized = normalize_key(key);
        if should_skip_key(&normalized, is_factory) {
            return Ok(());
        }
        let value = value.trim();
        match normalized.as_str() {
            "vendor" | "vendorid" | "onuvendor" | "onuvendorid" => {
                if value.is_empty() {
                    return Ok(());
                }
                let parsed = parse_vendor_id(value)?;
                self.vendor_id = Some(parsed);
                self.vendor_name = Some(value.to_string());
            }
            "vendorname" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.vendor_name = Some(value.to_string());
                if let Ok(parsed) = parse_vendor_id(value) {
                    self.vendor_id = Some(parsed);
                }
            }
            "fsan" | "ponsn" => {
                if value.is_empty() {
                    return Ok(());
                }
                let (vendor, serial, fsan) = parse_fsan_value(value)?;
                if let Some(vendor) = vendor {
                    self.vendor_id = Some(vendor);
                    self.vendor_name = Some(String::from_utf8_lossy(&vendor).into_owned());
                }
                self.serial_number = Some(serial);
                if let Some(fsan) = fsan {
                    self.fsan = Some(fsan);
                }
            }
            "serial" | "sn" | "serialnumber" | "pon" => {
                if value.is_empty() {
                    return Ok(());
                }
                match parse_serial_value(value) {
                    Ok((vendor, serial)) => {
                        if let Some(vendor) = vendor {
                            self.vendor_id = Some(vendor);
                            self.vendor_name = Some(String::from_utf8_lossy(&vendor).into_owned());
                        }
                        self.serial_number = Some(serial);
                    }
                    Err(err) => {
                        if normalized == "serialnumber" {
                            // Chassis serial numbers (e.g. 17-char XG2010G...) are not 8B PON SNs.
                            self.chassis_serial = Some(value.to_string());
                        } else {
                            return Err(err);
                        }
                    }
                }
            }
            "chassisserial" => {
                if !value.is_empty() {
                    self.chassis_serial = Some(value.to_string());
                }
            }
            "cleicode" => {
                if !value.is_empty() {
                    self.clei_code = Some(value.to_string());
                }
            }
            "manufacturer" => {
                if !value.is_empty() {
                    self.manufacturer = Some(value.to_string());
                }
            }
            "loid" | "logicalonuid" | "logicalid" => {
                if value.len() > 64 {
                    return Err(Error::InvalidInput("LOID exceeds 64 bytes".into()));
                }
                self.loid = Some(value.to_string());
            }
            "password" | "loidpassword" | "logicalpassword" | "logicalpasswd" => {
                if value.len() > 64 {
                    return Err(Error::InvalidInput("password exceeds 64 bytes".into()));
                }
                self.password = Some(value.to_string());
            }
            "regid" | "registrationid" | "registerid" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.reg_id = Some(parse_u32(value)?);
            }
            "equipmentid" | "equipid" | "boardid" | "productname" => {
                if value.is_empty() {
                    return Ok(());
                }
                if !is_factory && value.len() > 20 {
                    return Err(Error::InvalidInput("equipment_id exceeds 20 chars".into()));
                }
                self.equipment_id = Some(value.to_string());
            }
            "version" => {
                if !value.is_empty() {
                    self.version = Some(value.to_string());
                }
            }
            "hardwareversion" | "hwversion" => {
                if value.is_empty() {
                    return Ok(());
                }
                if !is_factory && value.len() > 14 {
                    return Err(Error::InvalidInput("hardware_version exceeds 14 chars".into()));
                }
                self.hardware_version = Some(value.to_string());
            }
            "softwareversion" | "swversion" | "firmwareversion" => {
                if value.is_empty() {
                    return Ok(());
                }
                if !is_factory && value.len() > 14 {
                    return Err(Error::InvalidInput("software_version exceeds 14 chars".into()));
                }
                self.software_version = Some(value.to_string());
            }
            "operatorid" => {
                if value.is_empty() {
                    return Ok(());
                }
                if value.len() > 4 || !value.bytes().all(|b| (0x20..=0x7e).contains(&b)) {
                    return Err(Error::InvalidInput(
                        "operator_id must be up to 4 printable ASCII chars".into(),
                    ));
                }
                self.operator_id = Some(value.to_string());
            }
            "authmode" => {
                if value.is_empty() {
                    return Ok(());
                }
                let lower = value.to_ascii_lowercase();
                if lower != "loid" && lower != "password" {
                    return Err(Error::InvalidInput(format!(
                        "auth_mode must be 'loid' or 'password', got {value:?}"
                    )));
                }
                self.auth_mode = Some(lower);
            }
            "carrier" => {
                if value.is_empty() {
                    return Ok(());
                }
                let kind = CarrierKind::parse(value).ok_or_else(|| {
                    Error::InvalidInput(format!(
                        "carrier must be auto, ctc, cuc or cmcc, got {value:?}"
                    ))
                })?;
                self.carrier = Some(kind.as_str().to_string());
            }
            "onutype" => {
                if value.is_empty() {
                    return Ok(());
                }
                let ty = match value.to_ascii_lowercase().as_str() {
                    "0" | "sfu" => 0,
                    "1" | "hgu" => 1,
                    "2" | "sbu" => 2,
                    _ => {
                        return Err(Error::InvalidInput(format!(
                            "onu_type must be 0/sfu, 1/hgu or 2/sbu, got {value:?}"
                        )));
                    }
                };
                self.onu_type = Some(ty);
            }
            "omccversion" => {
                if value.is_empty() {
                    return Ok(());
                }
                let v = parse_u32(value)?;
                if !(0x80..=0xb4).contains(&v) {
                    return Err(Error::InvalidInput(format!(
                        "omcc_version must be in 0x80..=0xb4, got {value:?}"
                    )));
                }
                self.omcc_version = Some(v as u8);
            }
            "disableenhancedsecurity" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.disable_enhanced_security = Some(parse_bool_value(value)?);
            }
            "omcipsk" => {
                if value.is_empty() {
                    return Ok(());
                }
                let bytes = parse_hex_flexible(value)
                    .map_err(|_| Error::InvalidInput("omci_psk must be 32 hex digits (16 bytes)".into()))?;
                if bytes.len() != 16 {
                    return Err(Error::InvalidInput("omci_psk must be 16 bytes (32 hex digits)".into()));
                }
                let mut psk = [0u8; 16];
                psk.copy_from_slice(&bytes);
                self.omci_psk = Some(psk);
            }
            "allocidtimeout" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.alloc_id_timeout = Some(parse_u32(value)?);
            }
            "alclhgu" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.alcl_hgu = Some(parse_bool_value(value)?);
            }
            "logverbose" | "verbose" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.log_verbose = Some(parse_bool_value(value)?);
            }
            "mac" | "wanmac" | "ponmac" | "boardmac" | "macaddress" | "basemac" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.mac = Some(parse_mac(value)?);
            }
            "lanmac" | "lanbasemac" => {
                if value.is_empty() {
                    return Ok(());
                }
                self.lan_base_mac = Some(parse_mac(value)?);
            }
            "bosavendor" | "bosamodulevendor" | "modulevendor" => {
                if !value.is_empty() {
                    self.bosa_vendor = Some(value.to_string());
                }
            }
            "bosaheader" => {
                if !value.is_empty() {
                    self.bosa_header = Some(value.to_string());
                }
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
    /// Nokia RI decoder first; `factory` strips `0xFF`/`0x00` padding from the
    /// first 4 KiB and checks offset `0x12000` for read-only BOSA calibration
    /// tags.  Raw NVMEM cell text always skips password keys.
    pub fn from_cell(cell: &str, data: &[u8]) -> Result<Identity, Error> {
        let mut identity = if cell == "ri" {
            parse_nokia_ri(data).unwrap_or_default()
        } else {
            Identity::default()
        };
        if cell == "bosa" {
            if let Some(vendor) = detect_bosa_vendor(data) {
                identity.bosa_vendor = Some(vendor);
                return Ok(identity);
            }
        }
        if identity.is_empty() {
            if let Some(text) = extract_text_prefix(data) {
                if let Ok(parsed) = Identity::from_factory_text(text) {
                    if !parsed.is_empty() {
                        identity.merge_from(&parsed);
                    }
                }
            }
        }
        if identity.serial_number.is_none() && identity.vendor_id.is_none() {
            let binary = parse_binary_identity(data);
            identity.merge_missing_from(&binary);
        }
        if cell == "bosa" && identity.bosa_vendor.is_none() {
            if let Some(vendor) = detect_bosa_vendor(data) {
                identity.bosa_vendor = Some(vendor);
            }
        }
        if cell == "factory" {
            if let Some(header) = detect_bosa_header(data) {
                identity.bosa_header = Some(header);
            }
        }
        Ok(identity)
    }

    pub fn is_empty(&self) -> bool {
        self.vendor_id.is_none()
            && self.vendor_name.is_none()
            && self.serial_number.is_none()
            && self.fsan.is_none()
            && self.chassis_serial.is_none()
            && self.clei_code.is_none()
            && self.manufacturer.is_none()
            && self.loid.is_none()
            && self.password.is_none()
            && self.reg_id.is_none()
            && self.equipment_id.is_none()
            && self.version.is_none()
            && self.hardware_version.is_none()
            && self.software_version.is_none()
            && self.operator_id.is_none()
            && self.auth_mode.is_none()
            && self.carrier.is_none()
            && self.onu_type.is_none()
            && self.omcc_version.is_none()
            && self.disable_enhanced_security.is_none()
            && self.omci_psk.is_none()
            && self.alloc_id_timeout.is_none()
            && self.mac.is_none()
            && self.lan_base_mac.is_none()
            && self.bosa_vendor.is_none()
            && self.bosa_header.is_none()
    }

    pub fn to_json(&self) -> String {
        let vendor_id = self.vendor_id_string();
        let serial_hex = self.serial_hex();
        let serial_ascii = self.serial_ascii();
        let fsan = self.fsan_string();
        let chassis_serial = self.chassis_serial.as_deref().unwrap_or("");
        let clei_code = self.clei_code.as_deref().unwrap_or("");
        let manufacturer = self.manufacturer.as_deref().unwrap_or("");
        let wan_mac = self.wan_mac_string();
        let lan_base_mac = self.lan_base_mac_string();
        let equipment_id = self.equipment_id.as_deref().unwrap_or("");
        let hardware_version = self.effective_hardware_version().unwrap_or("");
        let software_version = self.effective_software_version().unwrap_or("");
        let operator_id = self.effective_operator_id();
        let bosa_header = self.bosa_header.as_deref().unwrap_or("");
        let factory_source = self.factory_source.as_deref().unwrap_or("");
        format!(
            "{{\"vendor_id\":\"{}\",\"serial_hex\":\"{}\",\"serial_ascii\":\"{}\",\"fsan\":\"{}\",\"chassis_serial\":\"{}\",\"clei_code\":\"{}\",\"manufacturer\":\"{}\",\"wan_mac\":\"{}\",\"lan_base_mac\":\"{}\",\"equipment_id\":\"{}\",\"hardware_version\":\"{}\",\"software_version\":\"{}\",\"operator_id\":\"{}\",\"bosa_header\":\"{}\",\"factory_source\":\"{}\",\"override_active\":{}}}",
            json_escape(&vendor_id),
            json_escape(&serial_hex),
            json_escape(&serial_ascii),
            json_escape(&fsan),
            json_escape(chassis_serial),
            json_escape(clei_code),
            json_escape(manufacturer),
            json_escape(&wan_mac),
            json_escape(&lan_base_mac),
            json_escape(equipment_id),
            json_escape(hardware_version),
            json_escape(software_version),
            json_escape(&operator_id),
            json_escape(bosa_header),
            json_escape(factory_source),
            if self.override_active { "true" } else { "false" },
        )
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
        if let Some(fsan) = &self.fsan {
            validate_line_value(fsan)?;
            out.push_str(&format!("fsan={fsan}\n"));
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
        if let Some(hw) = &self.hardware_version {
            validate_line_value(hw)?;
            out.push_str(&format!("hardware_version={hw}\n"));
        }
        if let Some(sw) = &self.software_version {
            validate_line_value(sw)?;
            out.push_str(&format!("software_version={sw}\n"));
        }
        if let Some(op) = &self.operator_id {
            validate_line_value(op)?;
            out.push_str(&format!("operator_id={op}\n"));
        }
        if let Some(auth_mode) = &self.auth_mode {
            validate_line_value(auth_mode)?;
            out.push_str(&format!("auth_mode={auth_mode}\n"));
        }
        if let Some(carrier) = &self.carrier {
            validate_line_value(carrier)?;
            out.push_str(&format!("carrier={carrier}\n"));
        }
        if let Some(onu_type) = self.onu_type {
            out.push_str(&format!("onu_type={onu_type}\n"));
        }
        if let Some(omcc_version) = self.omcc_version {
            out.push_str(&format!("omcc_version=0x{omcc_version:02x}\n"));
        }
        if let Some(disabled) = self.disable_enhanced_security {
            out.push_str(&format!("disable_enhanced_security={}\n", u8::from(disabled)));
        }
        if let Some(psk) = self.omci_psk {
            out.push_str(&format!(
                "omci_psk={}\n",
                psk.iter().map(|b| format!("{b:02x}")).collect::<String>()
            ));
        }
        if let Some(timeout) = self.alloc_id_timeout {
            out.push_str(&format!("alloc_id_timeout={timeout}\n"));
        }
        if let Some(mac) = self.mac {
            out.push_str(&format!("mac={}\n", mac_string(mac)));
        }
        if let Some(lan_mac) = self.lan_base_mac {
            out.push_str(&format!("lan_base_mac={}\n", mac_string(lan_mac)));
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
        let parent = path
            .parent()
            .filter(|p| !p.as_os_str().is_empty())
            .unwrap_or(Path::new("."));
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
            .map_err(Error::Io)?;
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

pub fn json_escape(input: &str) -> String {
    let mut out = String::with_capacity(input.len());
    for ch in input.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out
}

fn normalize_key(key: &str) -> String {
    key.chars()
        .filter(|c| c.is_ascii_alphanumeric())
        .map(|c| c.to_ascii_lowercase())
        .collect()
}

fn should_skip_key(normalized: &str, is_factory: bool) -> bool {
    if matches!(
        normalized,
        "adminpassword"
            | "adminpasswd"
            | "rootpassword"
            | "rootpasswd"
            | "wifipassword"
            | "wifipasswd"
            | "wpapsk"
            | "adminusername"
            | "adminuser"
    ) {
        return true;
    }
    is_factory
        && matches!(
            normalized,
            "password" | "passwd" | "loidpassword" | "logicalpassword" | "logicalpasswd" | "omcipsk"
        )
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
        return Err(Error::InvalidInput(
            "identity field contains a line control character".into(),
        ));
    }
    Ok(())
}

fn parse_bool_value(value: &str) -> Result<bool, Error> {
    match value.trim().to_ascii_lowercase().as_str() {
        "1" | "true" | "yes" | "on" => Ok(true),
        "0" | "false" | "no" | "off" => Ok(false),
        _ => Err(Error::InvalidInput(format!("invalid boolean {value:?}"))),
    }
}

fn parse_hex(value: &str) -> Result<Vec<u8>, Error> {
    let hex = value
        .trim()
        .trim_start_matches("0x")
        .trim_start_matches("0X");
    if hex.len() % 2 != 0 || hex.is_empty() {
        return Err(Error::InvalidInput(format!("invalid hex value {value:?}")));
    }
    let mut out = Vec::with_capacity(hex.len() / 2);
    for pair in hex.as_bytes().chunks_exact(2) {
        let text =
            std::str::from_utf8(pair).map_err(|_| Error::InvalidInput("invalid hex".into()))?;
        let byte = u8::from_str_radix(text, 16)
            .map_err(|_| Error::InvalidInput(format!("invalid hex byte {text:?}")))?;
        out.push(byte);
    }
    Ok(out)
}

fn parse_hex_flexible(value: &str) -> Result<Vec<u8>, Error> {
    let trimmed = value
        .trim()
        .trim_start_matches("0x")
        .trim_start_matches("0X");
    let compact: String = trimmed
        .chars()
        .filter(|c| !c.is_whitespace() && *c != ':' && *c != '-')
        .collect();
    parse_hex(&compact)
}

fn parse_u32(value: &str) -> Result<u32, Error> {
    let trimmed = value.trim();
    if let Some(hex) = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
    {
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
        return Err(Error::InvalidInput(format!(
            "MAC address must have 12 hex digits: {value:?}"
        )));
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

/// Parse an FSAN/PON serial (`VENDxxxxxxxx` where `xxxxxxxx` is 8 hex digits)
/// into ITU-T G.984.3/G.988 wire order (`[v0, v1, v2, v3, h0, h1, h2, h3]`).
/// Falls back to `parse_serial_value` for 16-hex or non-hex ASCII forms.
pub fn parse_fsan_value(value: &str) -> Result<(Option<[u8; 4]>, [u8; 8], Option<String>), Error> {
    let trimmed = value.trim();
    if trimmed.len() == 12
        && trimmed.as_bytes()[..4].iter().all(|b| b.is_ascii_graphic())
        && trimmed[4..].chars().all(|c| c.is_ascii_hexdigit())
    {
        let mut vendor = [0u8; 4];
        vendor.copy_from_slice(&trimmed.as_bytes()[..4]);
        let tail = parse_hex(&trimmed[4..])?;
        let mut serial = [0u8; 8];
        serial[..4].copy_from_slice(&vendor);
        serial[4..].copy_from_slice(&tail);
        return Ok((Some(vendor), serial, Some(trimmed.to_string())));
    }
    let (vendor, serial) = parse_serial_value(trimmed)?;
    let fsan = if trimmed.len() == 12 && trimmed.as_bytes().iter().all(|b| b.is_ascii_graphic()) {
        Some(trimmed.to_string())
    } else {
        None
    };
    Ok((vendor, serial, fsan))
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

fn trim_padding_bytes(sample: &[u8]) -> &[u8] {
    let prefix = match sample.iter().position(|b| *b == 0xff) {
        Some(pos) => &sample[..pos],
        None => sample,
    };
    let end = prefix
        .iter()
        .rposition(|b| *b != 0xff && *b != 0x00)
        .map(|i| i + 1)
        .unwrap_or(0);
    &prefix[..end]
}

fn looks_like_text(data: &[u8]) -> bool {
    let sample = trim_padding_bytes(&data[..data.len().min(4096)]);
    if sample.is_empty() {
        return false;
    }
    let printable = sample
        .iter()
        .filter(|byte| {
            **byte == b'\0'
                || **byte == b'\n'
                || **byte == b'\r'
                || **byte == b'\t'
                || (0x20..=0x7e).contains(*byte)
        })
        .count();
    printable * 100 >= sample.len() * 85
}

fn extract_text_prefix(data: &[u8]) -> Option<&str> {
    let sample = trim_padding_bytes(&data[..data.len().min(4096)]);
    if sample.is_empty() || !looks_like_text(sample) {
        return None;
    }
    std::str::from_utf8(sample).ok()
}

fn is_printable_serial(bytes: &[u8]) -> bool {
    bytes.len() == 8
        && bytes
            .iter()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(*byte, b'-' | b'_'))
}

fn parse_nokia_ri(data: &[u8]) -> Option<Identity> {
    if data.len() < 100 {
        return None;
    }
    let ascii_field = |offset: usize, len: usize| -> Option<&[u8]> {
        let field = data.get(offset..offset + len)?;
        if field
            .iter()
            .all(|byte| *byte == 0 || (0x20..=0x7e).contains(byte))
        {
            Some(field)
        } else {
            None
        }
    };
    let mut identity = Identity::default();
    if let Some(field) = ascii_field(26, 12) {
        let trimmed: Vec<u8> = field
            .iter()
            .copied()
            .skip_while(|b| *b == 0)
            .take_while(|b| *b != 0)
            .collect();
        if trimmed.len() == 12 && trimmed.iter().all(|byte| byte.is_ascii_graphic()) {
            if let Ok((vendor, serial)) = parse_serial_value(std::str::from_utf8(&trimmed).ok()?) {
                identity.vendor_id = vendor;
                identity.serial_number = Some(serial);
            }
        }
    }
    if identity.serial_number.is_none() {
        if let Some(field) = ascii_field(88, 12) {
            let trimmed: Vec<u8> = field
                .iter()
                .copied()
                .skip_while(|b| *b == 0)
                .take_while(|b| *b != 0)
                .collect();
            if trimmed.len() == 12 && trimmed.iter().all(|byte| byte.is_ascii_graphic()) {
                if let Ok((vendor, serial)) =
                    parse_serial_value(std::str::from_utf8(&trimmed).ok()?)
                {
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
            b"HWTC", b"ZTEG", b"ALCL", b"FHTT", b"H3CT", b"BELL", b"BLTC", b"BLLC", b"SCOM",
            b"GDOC", b"AXON", b"GMTK",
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
                && vendor::all_profiles().iter().any(|profile| {
                    profile
                        .vendor_ids
                        .iter()
                        .any(|id| id.as_bytes() == &window[..4])
                })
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
        if data
            .windows(vendor.len())
            .any(|window| window.eq_ignore_ascii_case(vendor.as_bytes()))
        {
            return Some((*vendor).to_string());
        }
    }
    if let Ok(text) = std::str::from_utf8(data) {
        let normalized = text.replace('\0', "\n");
        for line in normalized.lines() {
            if let Some((key, value)) = line.trim().split_once('=') {
                let key = normalize_key(key);
                if key == "bosavendor" || key == "bosamodulevendor" {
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

fn detect_bosa_header(data: &[u8]) -> Option<String> {
    if data.len() < BOSA_HEADER_MIN_LEN {
        return None;
    }
    let slice = &data[BOSA_HEADER_OFFSET..BOSA_HEADER_MIN_LEN];
    const TAGS: &[&str] = &[
        "ECONET", "EN7572", "EN7571", "EN7570", "AIROHA", "UX3363", "UX3320", "GN28L95",
    ];
    let mut found: Vec<&str> = Vec::new();
    for tag in TAGS {
        if slice
            .windows(tag.len())
            .any(|window| window.eq_ignore_ascii_case(tag.as_bytes()))
            && !found.contains(tag)
        {
            found.push(tag);
        }
    }
    if found.is_empty() {
        None
    } else {
        Some(found.join(" / "))
    }
}

// ----------------------------------------------------------------------
// Lightweight pure-std JSON parser for `/etc/board.json`
// ----------------------------------------------------------------------

#[derive(Clone, Debug, PartialEq, Eq)]
enum JsonValue {
    Null,
    Bool(bool),
    Number(u64),
    String(String),
    Array(Vec<JsonValue>),
    Object(BTreeMap<String, JsonValue>),
}

impl JsonValue {
    fn get(&self, key: &str) -> Option<&JsonValue> {
        match self {
            JsonValue::Object(map) => map.get(key),
            _ => None,
        }
    }

    fn as_str(&self) -> Option<&str> {
        match self {
            JsonValue::String(s) => Some(s.as_str()),
            _ => None,
        }
    }

    fn as_u64(&self) -> Option<u64> {
        match self {
            JsonValue::Number(n) => Some(*n),
            _ => None,
        }
    }
}

struct JsonParser<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> JsonParser<'a> {
    fn new(input: &'a str) -> Self {
        Self { bytes: input.as_bytes(), pos: 0 }
    }

    fn skip_ws(&mut self) {
        while self.pos < self.bytes.len() {
            match self.bytes[self.pos] {
                b' ' | b'\t' | b'\r' | b'\n' => self.pos += 1,
                _ => break,
            }
        }
    }

    fn peek(&self) -> Option<u8> {
        self.bytes.get(self.pos).copied()
    }

    fn parse_value(&mut self) -> Option<JsonValue> {
        self.skip_ws();
        match self.peek()? {
            b'{' => self.parse_object().map(JsonValue::Object),
            b'[' => self.parse_array().map(JsonValue::Array),
            b'"' => self.parse_string().map(JsonValue::String),
            b't' => self.consume_lit(b"true").map(|()| JsonValue::Bool(true)),
            b'f' => self.consume_lit(b"false").map(|()| JsonValue::Bool(false)),
            b'n' => self.consume_lit(b"null").map(|()| JsonValue::Null),
            b'0'..=b'9' => self.parse_number().map(JsonValue::Number),
            b'-' => {
                // Consume negative number gracefully without failing the whole file.
                self.pos += 1;
                let _ = self.parse_number()?;
                Some(JsonValue::Null)
            }
            _ => None,
        }
    }

    fn consume_lit(&mut self, lit: &[u8]) -> Option<()> {
        if self.bytes.get(self.pos..self.pos + lit.len()) == Some(lit) {
            self.pos += lit.len();
            Some(())
        } else {
            None
        }
    }

    fn parse_number(&mut self) -> Option<u64> {
        let start = self.pos;
        while let Some(b'0'..=b'9') = self.peek() {
            self.pos += 1;
        }
        if self.pos == start {
            return None;
        }
        let int_str = std::str::from_utf8(&self.bytes[start..self.pos]).ok()?;
        let val = int_str.parse::<u64>().ok()?;
        // Skip optional fraction/exponent for unrelated board.json fields.
        if self.peek() == Some(b'.') {
            self.pos += 1;
            while let Some(b'0'..=b'9') = self.peek() {
                self.pos += 1;
            }
        }
        if matches!(self.peek(), Some(b'e' | b'E')) {
            self.pos += 1;
            if matches!(self.peek(), Some(b'+' | b'-')) {
                self.pos += 1;
            }
            while let Some(b'0'..=b'9') = self.peek() {
                self.pos += 1;
            }
        }
        Some(val)
    }

    fn parse_string(&mut self) -> Option<String> {
        if self.peek() != Some(b'"') {
            return None;
        }
        self.pos += 1;
        let mut out = String::new();
        while self.pos < self.bytes.len() {
            let b = self.bytes[self.pos];
            self.pos += 1;
            match b {
                b'"' => return Some(out),
                b'\\' => {
                    let esc = *self.bytes.get(self.pos)?;
                    self.pos += 1;
                    match esc {
                        b'"' => out.push('"'),
                        b'\\' => out.push('\\'),
                        b'/' => out.push('/'),
                        b'b' => out.push('\x08'),
                        b'f' => out.push('\x0c'),
                        b'n' => out.push('\n'),
                        b'r' => out.push('\r'),
                        b't' => out.push('\t'),
                        b'u' => {
                            let hex = self.bytes.get(self.pos..self.pos + 4)?;
                            let hex_s = std::str::from_utf8(hex).ok()?;
                            let code = u32::from_str_radix(hex_s, 16).ok()?;
                            if let Some(ch) = char::from_u32(code) {
                                out.push(ch);
                            }
                            self.pos += 4;
                        }
                        _ => return None,
                    }
                }
                _ => {
                    // Preserve UTF-8 multi-byte sequences by advancing on char boundary.
                    let start = self.pos - 1;
                    let mut end = self.pos;
                    while end < self.bytes.len() && (self.bytes[end] & 0xc0) == 0x80 {
                        end += 1;
                    }
                    let slice = std::str::from_utf8(&self.bytes[start..end]).ok()?;
                    out.push_str(slice);
                    self.pos = end;
                }
            }
        }
        None
    }

    fn parse_array(&mut self) -> Option<Vec<JsonValue>> {
        self.pos += 1;
        let mut items = Vec::new();
        self.skip_ws();
        if self.peek() == Some(b']') {
            self.pos += 1;
            return Some(items);
        }
        loop {
            items.push(self.parse_value()?);
            self.skip_ws();
            match self.peek()? {
                b',' => self.pos += 1,
                b']' => {
                    self.pos += 1;
                    return Some(items);
                }
                _ => return None,
            }
        }
    }

    fn parse_object(&mut self) -> Option<BTreeMap<String, JsonValue>> {
        self.pos += 1;
        let mut map = BTreeMap::new();
        self.skip_ws();
        if self.peek() == Some(b'}') {
            self.pos += 1;
            return Some(map);
        }
        loop {
            self.skip_ws();
            let key = self.parse_string()?;
            self.skip_ws();
            if self.peek() != Some(b':') {
                return None;
            }
            self.pos += 1;
            let value = self.parse_value()?;
            map.insert(key, value);
            self.skip_ws();
            match self.peek()? {
                b',' => self.pos += 1,
                b'}' => {
                    self.pos += 1;
                    return Some(map);
                }
                _ => return None,
            }
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct BoardFieldSpec {
    pub offset: usize,
    pub size: usize,
    pub encoding: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct BoardTargetFields {
    pub pon_sn: Option<BoardFieldSpec>,
    pub pon_mac: Option<BoardFieldSpec>,
    pub lan_base_mac: Option<BoardFieldSpec>,
}

fn parse_field_spec(val: &JsonValue) -> Option<BoardFieldSpec> {
    let offset = usize::try_from(val.get("offset")?.as_u64()?).ok()?;
    let size = usize::try_from(val.get("size")?.as_u64()?).ok()?;
    let encoding = val.get("encoding")?.as_str()?.to_string();
    Some(BoardFieldSpec { offset, size, encoding })
}

pub fn parse_board_json_target(json_text: &str, target: &str) -> Option<BoardTargetFields> {
    let root = JsonParser::new(json_text).parse_value()?;
    let fields = root
        .get("identity")?
        .get("targets")?
        .get(target)?
        .get("fields")?;
    let parsed = BoardTargetFields {
        pon_sn: fields.get("pon_sn").and_then(parse_field_spec),
        pon_mac: fields.get("pon_mac").and_then(parse_field_spec),
        lan_base_mac: fields.get("lan_base_mac").and_then(parse_field_spec),
    };
    if parsed.pon_sn.is_none() && parsed.pon_mac.is_none() && parsed.lan_base_mac.is_none() {
        None
    } else {
        Some(parsed)
    }
}

pub fn decode_board_fields(data: &[u8], fields: &BoardTargetFields) -> Identity {
    let mut id = Identity::default();
    if let Some(spec) = &fields.pon_sn {
        if let Some(raw) = data.get(spec.offset..spec.offset.saturating_add(spec.size)) {
            match spec.encoding.as_str() {
                "pon-ascii12" => {
                    if let Ok(text) = std::str::from_utf8(raw) {
                        if let Ok((vendor, serial, fsan)) = parse_fsan_value(text) {
                            if let Some(v) = vendor {
                                id.vendor_id = Some(v);
                                id.vendor_name = Some(String::from_utf8_lossy(&v).into_owned());
                            }
                            id.serial_number = Some(serial);
                            id.fsan = fsan;
                        }
                    }
                }
                "pon-binary8" => {
                    if raw.len() == 8 && raw.iter().any(|b| *b != 0 && *b != 0xff) {
                        let mut serial = [0u8; 8];
                        serial.copy_from_slice(raw);
                        id.serial_number = Some(serial);
                        if raw[..4].iter().all(|b| b.is_ascii_graphic()) {
                            let mut vendor = [0u8; 4];
                            vendor.copy_from_slice(&raw[..4]);
                            id.vendor_id = Some(vendor);
                        }
                    }
                }
                "serial-text" => {
                    let trimmed = trim_padding_bytes(raw);
                    if let Ok(text) = std::str::from_utf8(trimmed) {
                        let text = text.trim();
                        if !text.is_empty() {
                            if let Ok((vendor, serial, fsan)) = parse_fsan_value(text) {
                                if let Some(v) = vendor {
                                    id.vendor_id = Some(v);
                                    id.vendor_name = Some(String::from_utf8_lossy(&v).into_owned());
                                }
                                id.serial_number = Some(serial);
                                id.fsan = fsan;
                            } else {
                                id.chassis_serial = Some(text.to_string());
                            }
                        }
                    }
                }
                _ => {}
            }
        }
    }
    if let Some(spec) = &fields.pon_mac {
        if let Some(mac) = decode_mac_field(data, spec) {
            id.mac = Some(mac);
        }
    }
    if let Some(spec) = &fields.lan_base_mac {
        if let Some(mac) = decode_mac_field(data, spec) {
            id.lan_base_mac = Some(mac);
        }
    }
    id
}

fn decode_mac_field(data: &[u8], spec: &BoardFieldSpec) -> Option<[u8; 6]> {
    let raw = data.get(spec.offset..spec.offset.saturating_add(spec.size))?;
    match spec.encoding.as_str() {
        "mac-colon17" | "mac-hex12" => {
            let text = std::str::from_utf8(raw).ok()?;
            parse_mac(text).ok()
        }
        "mac-binary6" => {
            if raw.len() == 6 && raw.iter().any(|b| *b != 0 && *b != 0xff) {
                let mut mac = [0u8; 6];
                mac.copy_from_slice(raw);
                Some(mac)
            } else {
                None
            }
        }
        _ => None,
    }
}

#[derive(Clone, Debug)]
pub struct NvmemPaths {
    pub ri: PathBuf,
    pub factory: PathBuf,
    pub bosa: PathBuf,
    pub override_file: Option<PathBuf>,
    pub board_json: Option<PathBuf>,
}

impl NvmemPaths {
    pub fn discover(
        ri: Option<&Path>,
        factory: Option<&Path>,
        bosa: Option<&Path>,
        override_file: Option<&Path>,
    ) -> Self {
        Self::discover_with_board_json(ri, factory, bosa, override_file, Some(Path::new("/etc/board.json")))
    }

    pub fn discover_with_board_json(
        ri: Option<&Path>,
        factory: Option<&Path>,
        bosa: Option<&Path>,
        override_file: Option<&Path>,
        board_json: Option<&Path>,
    ) -> Self {
        Self {
            ri: ri.map(Path::to_path_buf).unwrap_or_else(|| find_cell("ri")),
            factory: factory.map(Path::to_path_buf).unwrap_or_else(|| find_cell("factory")),
            bosa: bosa.map(Path::to_path_buf).unwrap_or_else(|| find_cell("bosa")),
            override_file: override_file.map(Path::to_path_buf),
            board_json: board_json.map(Path::to_path_buf),
        }
    }
}

fn read_trimmed_file(path: &Path) -> Option<String> {
    let bytes = fs::read(path).ok()?;
    let end = bytes.iter().position(|b| *b == 0).unwrap_or(bytes.len());
    let text = std::str::from_utf8(&bytes[..end]).ok()?.trim().to_string();
    if text.is_empty() {
        None
    } else {
        Some(text)
    }
}

pub fn find_cell(cell: &str) -> PathBuf {
    find_cell_in(cell, Path::new("/"))
}

pub fn find_cell_in(cell: &str, root: &Path) -> PathBuf {
    let exact_candidates = [
        root.join(format!("sys/firmware/airoha/nvmem/{cell}")),
        root.join(format!("sys/firmware/airoha/{cell}")),
        root.join(format!("sys/firmware/airoha/nvmem/cells/{cell}")),
        root.join(format!("sys/bus/nvmem/devices/{cell}/nvmem")),
        root.join(format!("sys/class/nvmem/{cell}/nvmem")),
    ];
    for candidate in &exact_candidates {
        if candidate.exists() {
            return candidate.clone();
        }
    }

    let wanted_of_names: &[&str] = if cell == "factory" {
        &["factory", "ubi-volume-factory", "art", "ri", "calibration"]
    } else {
        std::slice::from_ref(&cell)
    };

    let nvmem_dir = root.join("sys/bus/nvmem/devices");
    if let Ok(entries) = fs::read_dir(&nvmem_dir) {
        let mut names: Vec<PathBuf> = entries.filter_map(|e| e.ok().map(|e| e.path())).collect();
        names.sort();
        // Priority match on of_node/name.
        for wanted in wanted_of_names {
            for entry in &names {
                let of_name = entry.join("of_node/name");
                let nvmem_file = entry.join("nvmem");
                if nvmem_file.exists()
                    && read_trimmed_file(&of_name)
                        .is_some_and(|n| n.eq_ignore_ascii_case(wanted))
                {
                    return nvmem_file;
                }
            }
        }
        // Match UBI volume name via /sys/class/ubi/<dev>/name -> nvmem device.
        for entry in &names {
            if let Some(dev_name) = entry.file_name().and_then(|s| s.to_str()) {
                let ubi_name = root.join(format!("sys/class/ubi/{dev_name}/name"));
                let nvmem_file = entry.join("nvmem");
                if nvmem_file.exists()
                    && read_trimmed_file(&ubi_name)
                        .is_some_and(|n| n.eq_ignore_ascii_case(cell))
                {
                    return nvmem_file;
                }
            }
        }
    }

    // Fallback: scan /sys/class/ubi/*/name for a matching UBI volume and open /dev/<dev> read-only.
    let ubi_dir = root.join("sys/class/ubi");
    if let Ok(entries) = fs::read_dir(&ubi_dir) {
        let mut devs: Vec<PathBuf> = entries.filter_map(|e| e.ok().map(|e| e.path())).collect();
        devs.sort();
        for entry in devs {
            if let Some(dev_name) = entry.file_name().and_then(|s| s.to_str()) {
                if read_trimmed_file(&entry.join("name"))
                    .is_some_and(|n| n.eq_ignore_ascii_case(cell))
                {
                    let dev_nvmem = root.join(format!("sys/bus/nvmem/devices/{dev_name}/nvmem"));
                    if dev_nvmem.exists() {
                        return dev_nvmem;
                    }
                    let dev_node = root.join(format!("dev/{dev_name}"));
                    if dev_node.exists() {
                        return dev_node;
                    }
                }
            }
        }
    }

    exact_candidates[0].clone()
}

fn ubi_data_bytes_limit(path: &Path) -> Option<u64> {
    let dev_name = if path.file_name().and_then(|s| s.to_str()) == Some("nvmem") {
        path.parent()?.file_name()?.to_str()?
    } else {
        path.file_name()?.to_str()?
    };
    if !dev_name.starts_with("ubi") {
        return None;
    }
    let sysfs = PathBuf::from(format!("/sys/class/ubi/{dev_name}/data_bytes"));
    read_trimmed_file(&sysfs)?.parse::<u64>().ok().filter(|&n| n > 0)
}

fn read_cell(path: &Path) -> Result<Option<Vec<u8>>, Error> {
    match File::open(path) {
        Ok(mut file) => {
            let limit = ubi_data_bytes_limit(path)
                .map(|n| n.min(MAX_NVMEM_BYTES))
                .unwrap_or(MAX_NVMEM_BYTES) as usize;
            let mut data = Vec::new();
            let mut buf = [0u8; 4096];
            while data.len() < limit {
                let want = buf.len().min(limit - data.len());
                match file.read(&mut buf[..want]) {
                    Ok(0) => break,
                    Ok(n) => data.extend_from_slice(&buf[..n]),
                    Err(err) if err.kind() == std::io::ErrorKind::Interrupted => continue,
                    // Linux UBI static-volume sysfs nvmem exposes reserved_ebs * usable_eb_size
                    // but returns EINVAL once reads reach data_bytes; treat post-data EINVAL as EOF.
                    Err(err)
                        if err.kind() == std::io::ErrorKind::InvalidInput && !data.is_empty() =>
                    {
                        break;
                    }
                    Err(err) => return Err(Error::Io(err)),
                }
            }
            Ok(Some(data))
        }
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => Ok(None),
        Err(err) if err.kind() == std::io::ErrorKind::PermissionDenied => Err(
            Error::InvalidInput(format!("permission denied reading {}", path.display())),
        ),
        Err(err) => Err(Error::Io(err)),
    }
}

fn read_board_json(path: Option<&Path>) -> Option<String> {
    let path = path?;
    let mut file = File::open(path).ok()?;
    let mut data = String::new();
    let mut limited = (&mut file).take(MAX_BOARD_JSON_BYTES);
    limited.read_to_string(&mut data).ok()?;
    Some(data)
}

impl Identity {
    /// Read `bosa`, `ri`, `factory` (with optional `/etc/board.json` field
    /// offsets), then apply an optional runtime override file.  A missing cell
    /// is not an error; a malformed explicit override is.
    pub fn load(paths: &NvmemPaths) -> Result<Self, Error> {
        let mut identity = Identity::default();
        let board_json_text = read_board_json(paths.board_json.as_deref());
        if let Some(data) = read_cell(&paths.bosa)? {
            let from_bosa = Identity::from_cell("bosa", &data)?;
            identity.merge_from(&from_bosa);
        }
        if let Some(data) = read_cell(&paths.ri)? {
            let mut from_ri = Identity::from_cell("ri", &data)?;
            if let Some(text) = board_json_text.as_deref() {
                if let Some(fields) = parse_board_json_target(text, "ri") {
                    let from_board = decode_board_fields(&data, &fields);
                    from_ri.merge_missing_from(&from_board);
                }
            }
            identity.merge_from(&from_ri);
        }
        if let Some(data) = read_cell(&paths.factory)? {
            let mut from_factory = Identity::from_cell("factory", &data)?;
            if let Some(text) = board_json_text.as_deref() {
                if let Some(fields) = parse_board_json_target(text, "factory") {
                    let from_board = decode_board_fields(&data, &fields);
                    from_factory.merge_missing_from(&from_board);
                }
            }
            from_factory.factory_source = Some(paths.factory.display().to_string());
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
            if !override_identity.is_empty() {
                identity.merge_from(&override_identity);
                identity.override_active = true;
            }
        }
        Ok(identity)
    }

    /// Apply explicit CLI key/value pairs last, giving them highest precedence.
    pub fn apply_pairs(&mut self, pairs: &[(String, String)]) -> Result<(), Error> {
        for (key, value) in pairs {
            self.apply_kv(key, value)?;
            if !value.trim().is_empty() {
                self.override_active = true;
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> PathBuf {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "airoha-identity-{tag}-{}-{nanos}",
            std::process::id()
        ));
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
    fn parses_xg2010g_ff_padded_factory_and_skips_secrets() {
        let mut factory = vec![0xffu8; 0x12200];
        let kv = concat!(
            "admin_password=TOP_SECRET_NEVER_LEAK\n",
            "admin_username=admin\n",
            "password=FACTORY_PASS_SKIP\n",
            "root_password=ROOT_SKIP\n",
            "wifi_password=WIFI_SKIP\n",
            "wpa_psk=WPA_SKIP\n",
            "wan_mac=1C:E5:04:06:55:E7\n",
            "lan_mac=00:58:28:B8:5C:DC\n",
            "serial_number=XG2010G2412004533\n",
            "clei_code=BVMN500GRA\n",
            "fsan=AXON10502603\n",
            "manufacturer=Gemtek\n",
            "acDisable=0\n",
            "dcDisable=1\n",
        );
        factory[..kv.len()].copy_from_slice(kv.as_bytes());
        factory[0x12000..0x12006].copy_from_slice(b"ECONET");
        factory[0x12020..0x12026].copy_from_slice(b"EN7572");

        let id = Identity::from_cell("factory", &factory).unwrap();
        assert_eq!(id.vendor_id.unwrap(), *b"AXON");
        assert_eq!(id.vendor_id_string(), "AXON");
        assert_eq!(id.serial_hex(), "41584f4e10502603");
        assert_eq!(id.fsan.as_deref(), Some("AXON10502603"));
        assert_eq!(id.serial_ascii(), "AXON10502603");
        assert_eq!(id.chassis_serial.as_deref(), Some("XG2010G2412004533"));
        assert_eq!(id.clei_code.as_deref(), Some("BVMN500GRA"));
        assert_eq!(id.manufacturer.as_deref(), Some("Gemtek"));
        assert_eq!(id.wan_mac_string(), "1c:e5:04:06:55:e7");
        assert_eq!(id.lan_base_mac_string(), "00:58:28:b8:5c:dc");
        assert_eq!(id.bosa_header.as_deref(), Some("ECONET / EN7572"));
        assert!(id.password.is_none());

        let json = id.to_json();
        assert!(!json.contains("TOP_SECRET_NEVER_LEAK"));
        assert!(!json.contains("FACTORY_PASS_SKIP"));
        assert!(!json.contains("ROOT_SKIP"));
        assert!(!json.contains("WIFI_SKIP"));
        assert!(!json.contains("WPA_SKIP"));
        assert!(!json.contains("admin_password"));
        assert!(json.contains("\"vendor_id\":\"AXON\""));
        assert!(json.contains("\"serial_hex\":\"41584f4e10502603\""));
        assert!(json.contains("\"fsan\":\"AXON10502603\""));
        assert!(json.contains("\"chassis_serial\":\"XG2010G2412004533\""));
        assert!(json.contains("\"clei_code\":\"BVMN500GRA\""));
        assert!(json.contains("\"manufacturer\":\"Gemtek\""));
        assert!(json.contains("\"wan_mac\":\"1c:e5:04:06:55:e7\""));
        assert!(json.contains("\"lan_base_mac\":\"00:58:28:b8:5c:dc\""));
        assert!(json.contains("\"bosa_header\":\"ECONET / EN7572\""));
        assert!(json.contains("\"override_active\":false"));

        // Explicit override text must still skip admin/root/wifi/wpa passwords.
        let ov = Identity::from_text(
            "admin_password=NOPE\nroot_password=NOPE\nwifi_password=NOPE\nwpa_psk=NOPE\n",
        )
        .unwrap();
        assert!(ov.is_empty());
    }

    #[test]
    fn parses_board_json_offsets_and_sysfs_ubi_factory() {
        let board_json = r#"{
            "identity": {
                "targets": {
                    "factory": {
                        "fields": {
                            "pon_sn": { "offset": 210, "size": 12, "encoding": "pon-ascii12" },
                            "pon_mac": { "offset": 108, "size": 17, "encoding": "mac-colon17" },
                            "lan_base_mac": { "offset": 134, "size": 17, "encoding": "mac-colon17" }
                        }
                    }
                }
            }
        }"#;
        let fields = parse_board_json_target(board_json, "factory").unwrap();
        let mut blob = vec![0x00u8; 256];
        blob[108..125].copy_from_slice(b"1C:E5:04:06:55:E7");
        blob[134..151].copy_from_slice(b"00:58:28:B8:5C:DC");
        blob[210..222].copy_from_slice(b"AXON10502603");
        let id = decode_board_fields(&blob, &fields);
        assert_eq!(id.vendor_id.unwrap(), *b"AXON");
        assert_eq!(id.serial_hex(), "41584f4e10502603");
        assert_eq!(id.wan_mac_string(), "1c:e5:04:06:55:e7");
        assert_eq!(id.lan_base_mac_string(), "00:58:28:b8:5c:dc");

        // Test UBI volume factory discovery under a fake sysfs root.
        let dir = temp_dir("sysfs");
        let nvmem_dev = dir.join("sys/bus/nvmem/devices/ubi0_3");
        fs::create_dir_all(nvmem_dev.join("of_node")).unwrap();
        fs::write(nvmem_dev.join("of_node/name"), b"ubi-volume-factory\0").unwrap();
        fs::write(nvmem_dev.join("nvmem"), b"fsan=AXON10502603\n").unwrap();
        let found = find_cell_in("factory", &dir);
        assert_eq!(found, nvmem_dev.join("nvmem"));
        fs::remove_dir_all(&dir).unwrap();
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
        fs::write(
            &override_file,
            b"loid=from-override\nreg_id=7\nomcc_version=0xb0\nomci_psk=00112233445566778899aabbccddeeff\n",
        )
        .unwrap();
        let paths = NvmemPaths {
            ri: ri.clone(),
            factory,
            bosa,
            override_file: Some(override_file.clone()),
            board_json: None,
        };
        let id = Identity::load(&paths).unwrap();
        assert_eq!(id.serial_number.unwrap(), [1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(id.vendor_id.unwrap(), *b"HWTC");
        assert_eq!(id.loid.as_deref(), Some("from-override"));
        assert_eq!(id.reg_id, Some(7));
        assert_eq!(id.omcc_version, Some(0xb0));
        assert_eq!(id.omci_psk.unwrap()[0], 0x00);
        assert_eq!(id.omci_psk.unwrap()[15], 0xff);
        assert_eq!(id.bosa_vendor.as_deref(), Some("UX3320"));
        assert!(id.override_active);

        let target = dir.join("written.conf");
        assert!(id.write_override_file(&target, false).is_err());
        assert!(!target.exists());
        id.write_override_file(&target, true).unwrap();
        let written = Identity::load(&NvmemPaths {
            ri: dir.join("missing-ri"),
            factory: dir.join("missing-factory"),
            bosa: dir.join("missing-bosa"),
            override_file: Some(target.clone()),
            board_json: None,
        })
        .unwrap();
        assert_eq!(written.vendor_id.unwrap(), *b"HWTC");
        assert_eq!(written.serial_number.unwrap(), [1, 2, 3, 4, 5, 6, 7, 8]);
        assert_eq!(written.loid.as_deref(), Some("from-override"));
        assert_eq!(written.reg_id, Some(7));
        assert_eq!(written.omcc_version, Some(0xb0));
        fs::remove_dir_all(&dir).unwrap();
    }
}
