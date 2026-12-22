// SPDX-License-Identifier: GPL-2.0-only
//! ONU-side OMCI daemon, MIB server and OLT-side diagnostic client.

use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use crate::error::Error;
use crate::identity::{json_escape, Identity, NvmemPaths};
use crate::me::{
    is_vendor_extended_class, spec_for_class, Creator, ExtendedVlan, ManagedEntity, MeKind,
    ALL_ME_KINDS, CLASS_ANI_G, CLASS_CARDHOLDER, CLASS_CIRCUIT_PACK, CLASS_CTC_LOID_AUTH,
    CLASS_DOT1P_MAPPER, CLASS_ENHANCED_SECURITY_CTRL, CLASS_EXTENDED_VLAN, CLASS_GEM_IW_TP,
    CLASS_GEM_PORT_NETWORK_CTP, CLASS_MAC_BRIDGE_PORT_CFG, CLASS_MULTICAST_GEM_IW,
    CLASS_MULTICAST_OPS_PROFILE, CLASS_OLT_G, CLASS_OMCI, CLASS_ONU2_G, CLASS_ONU_DATA,
    CLASS_ONU_DYNAMIC_POWER_MGMT, CLASS_ONU_G, CLASS_ONU_POWER_SHEDDING, CLASS_ONU_REMOTE_DEBUG,
    CLASS_PRIORITY_QUEUE, CLASS_SOFTWARE_IMAGE, CLASS_TRAFFIC_SCHEDULER, CLASS_T_CONT,
    CLASS_UNI_G, CLASS_VEIP, CLASS_VENDOR_350, CLASS_VENDOR_CUC_EXT_351,
    CLASS_VLAN_TAGGING_FILTER,
};
use crate::netlink::{open_event_client, wait_readable_fd, Attr, NetlinkClient};
use crate::omci::{
    mask_bit, OmciMessage, EXTENDED_MAX_CONTENT, MT_CREATE, MT_DELETE, MT_GET, MT_GET_ALL_ALARMS,
    MT_GET_CURRENT_DATA, MT_GET_NEXT, MT_MIB_RESET, MT_MIB_UPLOAD, MT_MIB_UPLOAD_NEXT, MT_SET,
    MT_TEST, RESULT_INSTANCE_EXISTS, RESULT_NOT_SUPPORTED, RESULT_PARAMETER_ERROR,
    RESULT_PROCESSING_ERROR, RESULT_SUCCESS, RESULT_UNKNOWN_INSTANCE, RESULT_UNKNOWN_ME,
};
use crate::security;
use crate::transport::{AfPacketTransport, OmciTransport, DEFAULT_DESTINATION_MAC};
use crate::uapi;
use crate::vendor::{select_profile, select_uni, UniObservation, UniSelection, VendorProfile};

const ONU_DATA_CLASS: u16 = 2;
pub const STATUS_FILE_PATH: &str = "/var/run/airoha-omci.json";
pub const MIB_DUMP_PATH: &str = "/var/run/airoha-omci-mib.dump";
pub const KERNEL_OMCI_MSK_PATH: &str = "/sys/devices/platform/soc/1fb60000.ethernet/omci_msk";
pub const ANI_G_INSTANCE: u16 = 0x8001;
const BASELINE_GET_MAX_ATTRS: usize = 25;
const EXTENDED_GET_MAX_ATTRS: usize = EXTENDED_MAX_CONTENT - 7;
const SIGINT: i32 = 2;
const SIGUSR2: i32 = 12;
const SIGTERM: i32 = 15;

static STOP_REQUESTED: AtomicBool = AtomicBool::new(false);
static DUMP_REQUESTED: AtomicBool = AtomicBool::new(false);

extern "C" {
    fn signal(signum: i32, handler: extern "C" fn(i32)) -> usize;
    fn umask(mask: u32) -> u32;
}

extern "C" fn handle_stop_signal(_sig: i32) {
    STOP_REQUESTED.store(true, Ordering::SeqCst);
}

extern "C" fn handle_dump_signal(_sig: i32) {
    DUMP_REQUESTED.store(true, Ordering::SeqCst);
}

/// Convert optical power in 0.1 microwatt units (SFF-8472 native) to ITU-T G.988
/// ANI-G 0.002 dBm signed 16-bit units.
/// Returns `0x8000` (unsupported / no light sentinel) when power is zero.
pub fn power_01uw_to_g988_optical_level(power_01uw: u32) -> [u8; 2] {
    if power_01uw == 0 {
        return [0x80, 0x00];
    }
    let mw = (power_01uw as f64) / 10_000.0;
    let dbm = 10.0 * mw.log10();
    let units = (dbm / 0.002).round().clamp(-32767.0, 32767.0) as i16;
    units.to_be_bytes()
}

/// Convert optical power in microwatts to ITU-T G.988 ANI-G 0.002 dBm signed 16-bit units.
/// Returns `0x8000` (unsupported / no light sentinel) when power is zero.
pub fn uw_to_g988_optical_level(power_uw: u32) -> [u8; 2] {
    power_01uw_to_g988_optical_level(power_uw.saturating_mul(10))
}

#[derive(Clone, Debug, Default)]
pub struct XponState {
    pub mode: u32,
    pub line_state: u32,
    pub ploam_state: u32,
    pub netdev: String,
    pub tx_disable: bool,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct BosaOpticalSample {
    pub rx_power_uw: u32,
    pub tx_power_uw: u32,
    pub rx_power_01uw: u32,
    pub tx_power_01uw: u32,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct KernelTcontEntry {
    pub channel: u32,
    pub alloc_id: u16,
    pub gem_or_llid: u16,
    pub outer_vid: u16,
    pub valid: bool,
}

pub fn xpon_get_bosa(client: &mut NetlinkClient, family: u16) -> Result<BosaOpticalSample, Error> {
    let replies = client.request(family, uapi::XPON_CMD_GET_BOSA, uapi::AIROHA_NL_VERSION, 0, &[])?;
    let reply = replies
        .first()
        .ok_or_else(|| Error::Protocol("empty GET_BOSA reply".into()))?;
    let rx_power_uw = reply.attrs.u32(uapi::XPON_A_RX_POWER_UW).unwrap_or(0);
    let tx_power_uw = reply.attrs.u32(uapi::XPON_A_TX_POWER_UW).unwrap_or(0);
    let rx_power_01uw = reply
        .attrs
        .u32(uapi::XPON_A_RX_POWER_01UW)
        .unwrap_or_else(|_| rx_power_uw.saturating_mul(10));
    let tx_power_01uw = reply
        .attrs
        .u32(uapi::XPON_A_TX_POWER_01UW)
        .unwrap_or_else(|_| tx_power_uw.saturating_mul(10));
    Ok(BosaOpticalSample {
        rx_power_uw,
        tx_power_uw,
        rx_power_01uw,
        tx_power_01uw,
    })
}

pub fn xpon_get_tconts(
    client: &mut NetlinkClient,
    family: u16,
) -> Result<Vec<KernelTcontEntry>, Error> {
    let replies =
        client.request(family, uapi::XPON_CMD_GET_TCONTS, uapi::AIROHA_NL_VERSION, 0, &[])?;
    let mut out = Vec::new();
    for reply in replies {
        let Ok(ch) = reply.attrs.u32(uapi::XPON_A_TCONT) else {
            continue;
        };
        let valid = reply
            .attrs
            .u8(uapi::XPON_A_TCONT_VALID)
            .map(|v| v != 0)
            .unwrap_or(false);
        let alloc_id = reply
            .attrs
            .u32(uapi::XPON_A_ALLOC_ID)
            .unwrap_or(0) as u16;
        let gem_or_llid = reply
            .attrs
            .u32(uapi::XPON_A_GEM_OR_LLID)
            .unwrap_or(0) as u16;
        let outer_vid = reply
            .attrs
            .u32(uapi::XPON_A_OUTER_VID)
            .unwrap_or(0) as u16;
        out.push(KernelTcontEntry {
            channel: ch,
            alloc_id,
            gem_or_llid,
            outer_vid,
            valid,
        });
    }
    Ok(out)
}

pub fn xpon_get_state(client: &mut NetlinkClient, family: u16) -> Result<XponState, Error> {
    let replies = client.request(family, uapi::XPON_CMD_GET_STATE, uapi::AIROHA_NL_VERSION, 0, &[])?;
    let reply = replies
        .first()
        .ok_or_else(|| Error::Protocol("empty GET_STATE reply".into()))?;
    Ok(XponState {
        mode: reply.attrs.u32(uapi::XPON_A_MODE)?,
        line_state: reply.attrs.u32(uapi::XPON_A_LINE_STATE)?,
        ploam_state: reply.attrs.u32(uapi::XPON_A_PLOAM_STATE)?,
        netdev: reply.attrs.string(uapi::XPON_A_NETDEV).unwrap_or_default(),
        tx_disable: reply.attrs.u8(uapi::XPON_A_TX_DISABLE).map(|v| v != 0).unwrap_or(false),
    })
}

pub fn xpon_ploam_key_rotate(
    client: &mut NetlinkClient,
    family: u16,
    requested_slot: u32,
) -> Result<u32, Error> {
    let replies = client.request(
        family,
        uapi::XPON_CMD_PLOAM_KEY_ROTATE,
        uapi::AIROHA_NL_VERSION,
        0,
        &[Attr::u32(uapi::XPON_A_KEY_SLOT, requested_slot & 1)],
    )?;
    let reply = replies
        .first()
        .ok_or_else(|| Error::Protocol("empty PLOAM_KEY_ROTATE reply".into()))?;
    Ok(reply.attrs.u32(uapi::XPON_A_KEY_SLOT).unwrap_or(requested_slot & 1))
}

pub fn xpon_set_tx_disable(
    client: &mut NetlinkClient,
    family: u16,
    disable: bool,
) -> Result<(), Error> {
    client.request(
        family,
        uapi::XPON_CMD_SET_TX_DISABLE,
        uapi::AIROHA_NL_VERSION,
        0,
        &[Attr::u8(uapi::XPON_A_TX_DISABLE, u8::from(disable))],
    )?;
    Ok(())
}

/// Push the effective identity through the xPON SET_AUTH ABI.  Only present
/// fields are sent; at least one auth attribute must be available.
pub fn xpon_set_auth(
    client: &mut NetlinkClient,
    family: u16,
    identity: &Identity,
) -> Result<(), Error> {
    let mut attrs = Vec::new();
    if let Some(loid) = &identity.loid {
        attrs.push(Attr::string(uapi::XPON_A_LOID, loid));
    }
    if let Some(password) = &identity.password {
        attrs.push(Attr::string(uapi::XPON_A_PASSWORD, password));
    }
    if let Some(serial) = identity.serial_number {
        attrs.push(Attr::bytes(uapi::XPON_A_SERIAL_NUMBER, &serial));
    }
    if let Some(reg_id) = identity.reg_id {
        attrs.push(Attr::u32(uapi::XPON_A_REG_ID, reg_id));
    }
    if let Some(vendor_name) = &identity.vendor_name {
        attrs.push(Attr::string(uapi::XPON_A_VENDOR, vendor_name));
    } else if let Some(vendor_id) = identity.vendor_id {
        attrs.push(Attr::string(
            uapi::XPON_A_VENDOR,
            &String::from_utf8_lossy(&vendor_id),
        ));
    }
    if attrs.is_empty() {
        return Err(Error::InvalidInput("identity has no auth fields to send".into()));
    }
    client.request(
        family,
        uapi::XPON_CMD_SET_AUTH,
        uapi::AIROHA_NL_VERSION,
        0,
        &attrs,
    )?;
    Ok(())
}

fn fixed_ascii(text: &str, width: usize) -> Vec<u8> {
    let mut out = vec![0u8; width];
    let bytes = text.as_bytes();
    let count = bytes.len().min(width);
    out[..count].copy_from_slice(&bytes[..count]);
    out
}

#[derive(Clone, Debug)]
pub struct UploadChunk {
    pub class: u16,
    pub instance: u16,
    pub mask: u16,
    pub data: Vec<u8>,
}

#[derive(Clone, Debug, Default)]
pub struct VendorMeRecord {
    pub create_payload: Vec<u8>,
    pub sets: BTreeMap<u16, Vec<u8>>,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ResolvedDataPath {
    pub alloc_id: u16,
    pub gem_id: u16,
    pub outer_vid: u16,
    pub multicast: bool,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ResolvedVlans {
    pub unicast: Vec<u16>,
    pub multicast: Vec<u16>,
    pub igmp: Vec<u16>,
    pub ds_mc_tag_ctrl: Option<(u8, u16)>,
}

#[derive(Clone, Debug, Default)]
pub struct OltGInfo {
    pub vendor: String,
    pub equipment_id: String,
    pub version: String,
}

#[derive(Clone)]
pub struct MibDb {
    identity: Identity,
    profile: &'static VendorProfile,
    prefer_veip: Option<bool>,
    pub entities: BTreeMap<(u16, u16), ManagedEntity>,
    pub vendor_store: BTreeMap<(u16, u16), VendorMeRecord>,
    snapshot: Vec<UploadChunk>,
    table_written: BTreeSet<(u16, u16, u8)>,
    get_next_cache: BTreeMap<(u16, u16, u8), Vec<u8>>,
    esc_olt_challenges: BTreeMap<u8, [u8; 16]>,
    esc_olt_results: BTreeMap<u8, [u8; 16]>,
    esc_broadcast_keys: BTreeMap<u8, [u8; 18]>,
    pub pending_msk: Option<[u8; 16]>,
    pub test_onu_challenge: Option<[u8; 16]>,
    preserved_ctc_loid_status: Option<u8>,
}

impl MibDb {
    pub fn new(
        identity: Identity,
        profile: &'static VendorProfile,
        prefer_veip: Option<bool>,
    ) -> Self {
        let mut mib = Self {
            identity,
            profile,
            prefer_veip,
            entities: BTreeMap::new(),
            vendor_store: BTreeMap::new(),
            snapshot: Vec::new(),
            table_written: BTreeSet::new(),
            get_next_cache: BTreeMap::new(),
            esc_olt_challenges: BTreeMap::new(),
            esc_olt_results: BTreeMap::new(),
            esc_broadcast_keys: BTreeMap::new(),
            pending_msk: None,
            test_onu_challenge: None,
            preserved_ctc_loid_status: None,
        };
        mib.reset_to_defaults();
        mib
    }

    pub fn clear_transient_caches(&mut self) {
        self.get_next_cache.clear();
        self.snapshot.clear();
    }

    pub fn take_pending_msk(&mut self) -> Option<[u8; 16]> {
        self.pending_msk.take()
    }

    fn ctc_loid_me_enabled(&self) -> bool {
        self.identity.effective_auth_mode() == "loid"
            && self
                .identity
                .loid
                .as_deref()
                .is_some_and(|s| !s.is_empty())
    }

    pub fn update_optical_levels(&mut self, rx_uw: u32, tx_uw: u32) {
        self.update_optical_levels_01uw(rx_uw.saturating_mul(10), tx_uw.saturating_mul(10));
    }

    pub fn update_optical_levels_01uw(&mut self, rx_01uw: u32, tx_01uw: u32) {
        if let Some(ani) = self.entities.get_mut(&(CLASS_ANI_G, ANI_G_INSTANCE)) {
            ani.set_attr(10, power_01uw_to_g988_optical_level(rx_01uw).to_vec());
            ani.set_attr(14, power_01uw_to_g988_optical_level(tx_01uw).to_vec());
        }
    }

    pub fn olt_g_info(&self) -> OltGInfo {
        let Some(olt) = self.entities.get(&(CLASS_OLT_G, 0)) else {
            return OltGInfo::default();
        };
        let clean = |idx: u8| -> String {
            olt.get_attr(idx)
                .map(|b| {
                    String::from_utf8_lossy(b)
                        .trim_matches(|c: char| c == '\0' || c.is_whitespace())
                        .to_string()
                })
                .unwrap_or_default()
        };
        OltGInfo {
            vendor: clean(1),
            equipment_id: clean(2),
            version: clean(3),
        }
    }

    fn bump_mib_data_sync(&mut self) {
        if let Some(onu_data) = self.entities.get_mut(&(CLASS_ONU_DATA, 0)) {
            let cur = onu_data.get_attr(1).and_then(|v| v.first()).copied().unwrap_or(0);
            let next = if cur == 255 { 1 } else { cur + 1 };
            onu_data.set_attr(1, vec![next]);
        }
    }

    pub fn reset_to_defaults(&mut self) {
        // Preserve authenticated CTC LOID state across MIB reset/reconcile.
        if let Some(st) = self
            .entities
            .get(&(CLASS_CTC_LOID_AUTH, 0))
            .and_then(|e| e.get_attr(4))
            .and_then(|v| v.first())
            .copied()
        {
            if st != 0 {
                self.preserved_ctc_loid_status = Some(st);
            }
        }
        self.entities.clear();
        self.vendor_store.clear();
        self.snapshot.clear();
        self.table_written.clear();
        self.get_next_cache.clear();
        self.esc_olt_challenges.clear();
        self.esc_olt_results.clear();
        self.esc_broadcast_keys.clear();
        self.pending_msk = None;
        self.build_onu_entities();
        self.build_uni_entity();
        self.build_autonomous_entities();
        self.build_omci_capability_entity();
    }

    fn build_onu_entities(&mut self) {
        let vendor = self.identity.effective_vendor_id();
        let serial = self.identity.serial_number.unwrap_or([0u8; 8]);
        let alcl_hgu = self.identity.alcl_hgu_enabled();
        let hw_version = self
            .identity
            .effective_hardware_version()
            .unwrap_or("AIROHA-OPEN-OMCI")
            .to_string();
        let sw_version = self
            .identity
            .effective_software_version()
            .unwrap_or("AIROHA-OPEN-OMCI")
            .to_string();
        let hw_version_bytes = fixed_ascii(&hw_version, 14);
        let sw_version_bytes = fixed_ascii(&sw_version, 14);
        let equipment = self
            .identity
            .equipment_id
            .clone()
            .unwrap_or_else(|| format!("{} ONU", self.profile.display_name));
        let queue_count = self.profile.priority_queues.min(32);

        let mut onu_data = ManagedEntity::new(CLASS_ONU_DATA, 0);
        onu_data.set_attr(1, vec![0]); // MIB data sync = 0 at MIB reset
        self.entities.insert((CLASS_ONU_DATA, 0), onu_data);

        // Cardholder (ME 5) matching slot 0x0101.
        let mut ch = ManagedEntity::new(CLASS_CARDHOLDER, 0x0101);
        ch.set_attr(1, vec![47]);
        ch.set_attr(2, vec![47]);
        ch.set_attr(3, vec![4]);
        ch.set_attr(4, fixed_ascii(&equipment, 20));
        ch.set_attr(5, fixed_ascii(&equipment, 20));
        ch.set_attr(6, vec![0]);
        ch.set_attr(7, vec![0]);
        ch.set_attr(8, vec![0]);
        ch.set_attr(9, vec![0]);
        self.entities.insert((CLASS_CARDHOLDER, 0x0101), ch);

        let make_cp = |inst: u16| {
            let mut cp = ManagedEntity::new(CLASS_CIRCUIT_PACK, inst);
            cp.set_attr(1, vec![47]); // GPON/XGS optical + Ethernet card type
            cp.set_attr(2, vec![4]);
            cp.set_attr(3, serial.to_vec());
            cp.set_attr(4, hw_version_bytes.clone());
            cp.set_attr(5, vendor.to_vec());
            cp.set_attr(6, vec![0]);
            cp.set_attr(7, vec![0]);
            cp.set_attr(8, vec![0]);
            cp.set_attr(9, fixed_ascii(&equipment, 20));
            cp.set_attr(10, vec![0]);
            cp.set_attr(11, vec![self.profile.tcont_count.min(255) as u8]);
            cp.set_attr(12, vec![queue_count.min(255) as u8]);
            cp.set_attr(13, vec![self.profile.tcont_count.min(255) as u8]);
            cp.set_attr(14, vec![0, 0, 0, 0]);
            cp
        };
        self.entities.insert((CLASS_CIRCUIT_PACK, 0x0101), make_cp(0x0101));
        if alcl_hgu {
            self.entities.insert((CLASS_CIRCUIT_PACK, 0xffff), make_cp(0xffff));
        }

        for slot in 0u16..=1u16 {
            let mut sw = ManagedEntity::new(CLASS_SOFTWARE_IMAGE, slot);
            sw.set_attr(1, sw_version_bytes.clone());
            sw.set_attr(2, vec![u8::from(slot == 0)]);
            sw.set_attr(3, vec![u8::from(slot == 0)]);
            sw.set_attr(4, vec![1]);
            sw.set_attr(5, fixed_ascii(&equipment, 25));
            sw.set_attr(6, vec![0u8; 16]);
            self.entities.insert((CLASS_SOFTWARE_IMAGE, slot), sw);
        }

        // OLT-G (ME 131, singleton 0) so ALCL/Huawei OLTs can SET/GET OLT identity.
        let mut olt_g = ManagedEntity::new(CLASS_OLT_G, 0);
        olt_g.set_attr(1, vec![0u8; 4]);
        olt_g.set_attr(2, vec![0u8; 20]);
        olt_g.set_attr(3, vec![0u8; 14]);
        olt_g.set_attr(4, vec![0u8; 14]);
        self.entities.insert((CLASS_OLT_G, 0), olt_g);

        // ONU power shedding (ME 133, singleton 0).
        let mut ps = ManagedEntity::new(CLASS_ONU_POWER_SHEDDING, 0);
        for idx in 1u8..=11u8 {
            ps.set_attr(idx, vec![0, 0]);
        }
        self.entities.insert((CLASS_ONU_POWER_SHEDDING, 0), ps);

        let mut rdbg = ManagedEntity::new(CLASS_ONU_REMOTE_DEBUG, 0);
        rdbg.set_attr(1, vec![0]);
        self.entities.insert((CLASS_ONU_REMOTE_DEBUG, 0), rdbg);

        let mut onu = ManagedEntity::new(CLASS_ONU_G, 0);
        onu.set_attr(1, vendor.to_vec());
        onu.set_attr(2, hw_version_bytes);
        onu.set_attr(3, serial.to_vec());
        onu.set_attr(4, vec![0]); // priority-controlled traffic management
        onu.set_attr(5, vec![0]); // deprecated
        onu.set_attr(6, vec![0]); // battery backup
        onu.set_attr(7, vec![0]); // administrative state: unlocked
        onu.set_attr(8, vec![0]); // operational state: enabled
        onu.set_attr(9, vec![0]); // ONU survival time
        let loid = if self.identity.effective_auth_mode() == "password" {
            String::new()
        } else {
            self.identity.loid.clone().unwrap_or_default()
        };
        onu.set_attr(10, fixed_ascii(&loid, 24));
        let password = self.identity.password.clone().unwrap_or_default();
        onu.set_attr(11, fixed_ascii(&password, 12));
        onu.set_attr(12, vec![0]); // credentials status not yet validated
        onu.set_attr(13, vec![0, 0]);
        self.entities.insert((CLASS_ONU_G, 0), onu);

        let enhanced_sec = self.identity.enhanced_security_enabled();
        let onu_type = self.identity.effective_onu_type();
        let mut onu2 = ManagedEntity::new(CLASS_ONU2_G, 0);
        onu2.set_attr(1, fixed_ascii(&equipment, 20));
        onu2.set_attr(2, vec![self.identity.effective_omcc_version()]);
        // Attr 3 is Vendor Product Code (not ONU Type; ONU Type belongs in 0xfff9/0xffb1).
        onu2.set_attr(3, vec![0x00, 0x00]);
        onu2.set_attr(4, vec![u8::from(enhanced_sec)]);
        onu2.set_attr(5, vec![u8::from(enhanced_sec)]);
        onu2.set_attr(6, queue_count.to_be_bytes().to_vec());
        onu2.set_attr(7, vec![self.profile.tcont_count.min(255) as u8]);
        onu2.set_attr(8, vec![1]);
        onu2.set_attr(9, self.profile.gem_port_count.to_be_bytes().to_vec());
        onu2.set_attr(10, vec![0, 0, 0, 0]);
        onu2.set_attr(11, vec![0x00, 0x7f]); // G.988 full connectivity capabilities
        onu2.set_attr(12, vec![0]);
        onu2.set_attr(13, vec![0, 0]);
        onu2.set_attr(14, vec![0, 1]);
        self.entities.insert((CLASS_ONU2_G, 0), onu2);

        // ANI-G at standard G.988 slot/port instance 0x8001 with all 16 attributes.
        let mut ani = ManagedEntity::new(CLASS_ANI_G, ANI_G_INSTANCE);
        ani.set_attr(1, vec![u8::from(alcl_hgu)]); // SR indication
        ani.set_attr(2, self.profile.tcont_count.to_be_bytes().to_vec());
        ani.set_attr(3, 48u16.to_be_bytes().to_vec()); // 48B GEM block length
        ani.set_attr(4, vec![0]);
        ani.set_attr(5, vec![0]);
        ani.set_attr(6, vec![5]); // SF threshold 1e-5
        ani.set_attr(7, vec![9]); // SD threshold 1e-9
        ani.set_attr(8, vec![0]);
        ani.set_attr(9, vec![0]);
        ani.set_attr(10, vec![0x80, 0x00]); // Rx optical level sentinel until live BOSA poll
        ani.set_attr(11, vec![0xff]);
        ani.set_attr(12, vec![0xff]);
        ani.set_attr(13, 35000u16.to_be_bytes().to_vec()); // 35 us response time
        ani.set_attr(14, vec![0x80, 0x00]); // Tx optical level sentinel until live BOSA poll
        ani.set_attr(15, vec![0x81]);
        ani.set_attr(16, vec![0x81]);
        self.entities.insert((CLASS_ANI_G, ANI_G_INSTANCE), ani);

        // Enhanced security control (class 332, G.988 9.13.11), omitted when disabled.
        if enhanced_sec {
            let mut esc = ManagedEntity::new(CLASS_ENHANCED_SECURITY_CTRL, 0);
            let mut olt_caps = vec![0u8; 16];
            olt_caps[15] = 0x01; // Bit 1 (LSB): AES-CMAC-128 supported
            esc.set_attr(1, olt_caps);
            esc.set_attr(3, vec![0]); // OLT challenge status
            esc.set_attr(4, vec![security::CRYPTO_CAP_AES_CMAC_128]);
            esc.set_attr(8, vec![0]); // OLT result status
            esc.set_attr(9, vec![security::AUTH_STATUS_INDETERMINATE]);
            esc.set_attr(10, vec![0u8; 16]); // MSK name is all zeros until authenticated
            esc.set_attr(12, vec![0x00, 0x80]); // Effective key length: 128 bits
            self.entities.insert((CLASS_ENHANCED_SECURITY_CTRL, 0), esc);
        }

        // Carrier ONU capability MEs (0xfff9 CTC / 0xffb1 CUC, structured 4-attr shape).
        let carrier = self.identity.effective_carrier();
        let operator_id = self.identity.effective_operator_id();
        if let Some(class_id) = carrier.vendor_ext_class() {
            let op_bytes = fixed_ascii(if operator_id.is_empty() { "CTC " } else { &operator_id }, 4);
            let mut cap = ManagedEntity::new(class_id, 0);
            cap.set_attr(1, op_bytes);
            cap.set_attr(2, vec![1]); // spec version
            cap.set_attr(3, vec![onu_type]); // 0=SFU, 1=HGU, 2=SBU
            cap.set_attr(4, vec![0]); // Tx power supply control
            self.entities.insert((class_id, 0), cap);
        }

        // CTC LOID Auth ME (0xfffa): ONLY present when auth_mode == loid && !loid.is_empty().
        if self.ctc_loid_me_enabled() {
            let mut loid_me = ManagedEntity::new(CLASS_CTC_LOID_AUTH, 0);
            let op_str = if operator_id.is_empty() { "CTC " } else { &operator_id };
            loid_me.set_attr(1, fixed_ascii(op_str, 4));
            loid_me.set_attr(2, fixed_ascii(&loid, 24));
            loid_me.set_attr(3, fixed_ascii(&password, 12));
            loid_me.set_attr(4, vec![self.preserved_ctc_loid_status.unwrap_or(0)]);
            self.entities.insert((CLASS_CTC_LOID_AUTH, 0), loid_me);
        }

        // ONU dynamic power management control (class 336, G.988 9.1.14).
        let mut dpm = ManagedEntity::new(CLASS_ONU_DYNAMIC_POWER_MGMT, 0);
        dpm.set_attr(1, vec![0]); // Power reduction management capability: none
        dpm.set_attr(2, vec![0]); // Power reduction management mode: disabled
        dpm.set_attr(3, vec![0, 0]);
        dpm.set_attr(4, vec![0, 0]);
        dpm.set_attr(5, vec![0, 0, 0, 0]);
        dpm.set_attr(6, vec![0, 0, 0, 0]);
        dpm.set_attr(7, vec![0, 0, 0, 0]);
        dpm.set_attr(8, vec![0, 0, 0, 0]);
        dpm.set_attr(9, vec![0u8; 8]);
        self.entities.insert((CLASS_ONU_DYNAMIC_POWER_MGMT, 0), dpm);

        // Huawei vendor class 350 singleton 0 (ONT Image Mode, excluded from ME 287).
        let mut v350 = ManagedEntity::new(CLASS_VENDOR_350, 0);
        v350.set_attr(1, vec![0]);
        self.entities.insert((CLASS_VENDOR_350, 0), v350);
    }

    fn build_uni_entity(&mut self) {
        if self.identity.alcl_hgu_enabled() {
            let mut veip = ManagedEntity::new(CLASS_VEIP, 0xff01);
            veip.set_attr(1, vec![0]);
            veip.set_attr(2, vec![0]);
            veip.set_attr(3, vec![0u8; 25]);
            veip.set_attr(4, vec![0, 0]);
            veip.set_attr(5, vec![0xff, 0xff]);
            self.entities.insert((CLASS_VEIP, 0xff01), veip);

            let mut uni_g = ManagedEntity::new(CLASS_UNI_G, 0xff01);
            uni_g.set_attr(1, vec![0, 0]);
            uni_g.set_attr(2, vec![0]);
            uni_g.set_attr(3, vec![0]);
            uni_g.set_attr(4, vec![0, 0]);
            uni_g.set_attr(5, vec![0, 0]);
            self.entities.insert((CLASS_UNI_G, 0xff01), uni_g);
            return;
        }
        let selection = select_uni(self.profile, &UniObservation::default(), self.prefer_veip);
        let uni_inst = selection.instance();
        match selection {
            UniSelection::Veip { class, instance } => {
                let mut veip = ManagedEntity::new(class, instance);
                veip.set_attr(1, vec![0]);
                veip.set_attr(2, vec![0]);
                veip.set_attr(3, vec![0u8; 25]);
                veip.set_attr(4, vec![0, 0]);
                veip.set_attr(5, vec![0xff, 0xff]);
                self.entities.insert((class, instance), veip);
            }
            UniSelection::PptpEthernetUni { class, instance } => {
                let mut uni = ManagedEntity::new(class, instance);
                uni.set_attr(1, vec![0]);
                uni.set_attr(2, vec![0]);
                uni.set_attr(3, vec![0]);
                uni.set_attr(4, vec![0]);
                uni.set_attr(5, vec![0]);
                uni.set_attr(6, vec![0]);
                uni.set_attr(7, vec![0]);
                uni.set_attr(8, vec![0x05, 0xee]); // 1518 bytes
                uni.set_attr(9, vec![0]);
                uni.set_attr(10, vec![0, 0]);
                uni.set_attr(11, vec![0]);
                uni.set_attr(12, vec![0]);
                uni.set_attr(13, vec![0]);
                uni.set_attr(14, vec![0]);
                uni.set_attr(15, vec![0]);
                self.entities.insert((class, instance), uni);
            }
        }
        let mut uni_g = ManagedEntity::new(CLASS_UNI_G, uni_inst);
        uni_g.set_attr(1, vec![0, 0]);
        uni_g.set_attr(2, vec![0]);
        uni_g.set_attr(3, vec![0]);
        uni_g.set_attr(4, vec![0, 0]);
        uni_g.set_attr(5, vec![0, 0]);
        self.entities.insert((CLASS_UNI_G, uni_inst), uni_g);
    }

    fn build_autonomous_entities(&mut self) {
        let tcont_count = self.profile.tcont_count.min(64);
        for ordinal in 0..tcont_count {
            let instance = self.profile.instance_id(MeKind::TCont, ordinal);
            let mut tcont = ManagedEntity::new(CLASS_T_CONT, instance);
            tcont.set_attr(1, vec![0x00, 0xff]); // default Alloc-ID before PLOAM assignment
            tcont.set_attr(2, vec![1]);
            tcont.set_attr(3, vec![0]);
            self.entities.insert((CLASS_T_CONT, instance), tcont);

            let sched_inst = 0x8000u16.wrapping_add(ordinal);
            let mut sched = ManagedEntity::new(CLASS_TRAFFIC_SCHEDULER, sched_inst);
            sched.set_attr(1, instance.to_be_bytes().to_vec());
            sched.set_attr(2, vec![0, 0]);
            sched.set_attr(3, vec![1]); // strict priority
            sched.set_attr(4, vec![0]);
            self.entities.insert((CLASS_TRAFFIC_SCHEDULER, sched_inst), sched);
        }
        let queue_count = self.profile.priority_queues.min(32);
        for ordinal in 0..queue_count {
            let instance = self.profile.instance_id(MeKind::PriorityQueue, ordinal);
            let mut queue = ManagedEntity::new(CLASS_PRIORITY_QUEUE, instance);
            queue.set_attr(1, vec![0]);
            queue.set_attr(2, vec![0, 0]);
            queue.set_attr(3, vec![0, 0]);
            queue.set_attr(8, vec![0]);
            self.entities.insert((CLASS_PRIORITY_QUEUE, instance), queue);
        }
    }

    fn build_omci_capability_entity(&mut self) {
        let enhanced_sec = self.identity.enhanced_security_enabled();
        let loid_enabled = self.ctc_loid_me_enabled();
        let mut classes = Vec::new();
        for kind in ALL_ME_KINDS {
            let cid = kind.class_id();
            if cid == CLASS_ENHANCED_SECURITY_CTRL && !enhanced_sec {
                continue;
            }
            if cid == CLASS_CTC_LOID_AUTH && !loid_enabled {
                continue;
            }
            // Classes 350 and 351 lie in Huawei's vendor range; never advertise in ME 287.
            if cid == CLASS_VENDOR_350 || cid == CLASS_VENDOR_CUC_EXT_351 {
                continue;
            }
            classes.push(cid);
        }
        classes.sort_unstable();
        classes.dedup();
        let mut class_table = Vec::with_capacity(classes.len() * 2);
        for cid in classes {
            class_table.extend_from_slice(&cid.to_be_bytes());
        }
        let msg_types = vec![
            MT_CREATE,
            MT_DELETE,
            MT_SET,
            MT_GET,
            MT_GET_ALL_ALARMS,
            MT_MIB_UPLOAD,
            MT_MIB_UPLOAD_NEXT,
            MT_MIB_RESET,
            MT_TEST,
            MT_GET_NEXT,
            MT_GET_CURRENT_DATA,
        ];
        let mut omci = ManagedEntity::new(CLASS_OMCI, 0);
        omci.set_attr(1, class_table);
        omci.set_attr(2, msg_types);
        self.entities.insert((CLASS_OMCI, 0), omci);
    }

    /// Resolve full G.988 data paths (`268 -> 262 / 266 -> 130 / 47 -> 84 / 171`
    /// plus multicast `281 / 309`) with single-GEM fallback when no VLAN rule exists.
    pub fn resolve_provisioning(&self) -> (Vec<ResolvedDataPath>, ResolvedVlans) {
        let mut vlans = ResolvedVlans::default();
        let mut unicast_vids = BTreeSet::new();
        let mut multicast_vids = BTreeSet::new();
        let mut igmp_vids = BTreeSet::new();

        // Collect VLANs from ME 84 (VLAN tagging filter) keyed by bridge port instance.
        let mut port_vids: BTreeMap<u16, Vec<u16>> = BTreeMap::new();
        for ((cls, inst), entity) in &self.entities {
            if *cls == CLASS_VLAN_TAGGING_FILTER {
                let raw = entity.get_attr(1).unwrap_or(&[]);
                let num = entity
                    .get_attr(3)
                    .and_then(|b| b.first())
                    .copied()
                    .unwrap_or(0) as usize;
                let mut list = Vec::new();
                for entry in raw.chunks_exact(2).take(num.min(12)) {
                    let tci = u16::from_be_bytes([entry[0], entry[1]]);
                    let vid = tci & 0x0fff;
                    if vid != 0 && vid < 4095 {
                        list.push(vid);
                        unicast_vids.insert(vid);
                    }
                }
                if !list.is_empty() {
                    port_vids.insert(*inst, list);
                }
            }
        }

        // Collect VLANs from ME 171 (Extended VLAN tagging operation) rules.
        let mut me171_vids: Vec<u16> = Vec::new();
        for ((cls, _), entity) in &self.entities {
            if *cls == CLASS_EXTENDED_VLAN {
                if let Ok(ext) = ExtendedVlan::from_entity(entity) {
                    for rule in &ext.rules {
                        for vid in [
                            rule.treatment_outer_vid,
                            rule.treatment_inner_vid,
                            rule.filter_outer_vid,
                            rule.filter_inner_vid,
                        ] {
                            if (1..4095).contains(&vid) {
                                unicast_vids.insert(vid);
                                if !me171_vids.contains(&vid) {
                                    me171_vids.push(vid);
                                }
                            }
                        }
                    }
                }
            }
        }

        // Parse ME 309 (Multicast operations profile), including attr 16 downstream tag ctrl.
        for ((cls, _), entity) in &self.entities {
            if *cls == CLASS_MULTICAST_OPS_PROFILE {
                if let Some(tci_b) = entity.get_attr(4).filter(|b| b.len() >= 2) {
                    let vid = u16::from_be_bytes([tci_b[0], tci_b[1]]) & 0x0fff;
                    if (1..4095).contains(&vid) {
                        igmp_vids.insert(vid);
                    }
                }
                if let Some(ds_b) = entity.get_attr(16).filter(|b| b.len() >= 3) {
                    let mode = ds_b[0];
                    let tci = u16::from_be_bytes([ds_b[1], ds_b[2]]);
                    vlans.ds_mc_tag_ctrl = Some((mode, tci));
                    let vid = tci & 0x0fff;
                    if (1..4095).contains(&vid) {
                        multicast_vids.insert(vid);
                    }
                }
            }
        }

        // Build map: 802.1p mapper (ME 130) -> associated bridge port VIDs (ME 47 -> ME 84).
        let mut mapper_to_vids: BTreeMap<u16, Vec<u16>> = BTreeMap::new();
        let mut gem_iw_to_vids: BTreeMap<u16, Vec<u16>> = BTreeMap::new();
        for ((cls, inst), entity) in &self.entities {
            if *cls == CLASS_MAC_BRIDGE_PORT_CFG {
                let tp_type = entity.get_attr(3).and_then(|b| b.first()).copied().unwrap_or(0);
                let tp_ptr = entity
                    .get_attr(4)
                    .filter(|b| b.len() >= 2)
                    .map(|b| u16::from_be_bytes([b[0], b[1]]))
                    .unwrap_or(0);
                if let Some(vids) = port_vids.get(inst) {
                    if tp_type == 3 {
                        mapper_to_vids.entry(tp_ptr).or_default().extend(vids.iter().copied());
                    } else if tp_type == 5 {
                        gem_iw_to_vids.entry(tp_ptr).or_default().extend(vids.iter().copied());
                    }
                }
            }
        }

        // Propagate 802.1p mapper (ME 130) pointers (attrs 2..=9) down to ME 266 GEM IW TPs.
        for ((cls, inst), entity) in &self.entities {
            if *cls == CLASS_DOT1P_MAPPER {
                let vids = mapper_to_vids.get(inst).cloned().unwrap_or_default();
                for prio_attr in 2u8..=9u8 {
                    if let Some(b) = entity.get_attr(prio_attr).filter(|b| b.len() >= 2) {
                        let iw_ptr = u16::from_be_bytes([b[0], b[1]]);
                        if iw_ptr != 0 && iw_ptr != 0xffff && !vids.is_empty() {
                            gem_iw_to_vids.entry(iw_ptr).or_default().extend(vids.iter().copied());
                        }
                    }
                }
            }
        }

        // Map GEM CTP instance -> VIDs via ME 266 (GEM IW TP).
        let mut ctp_to_vids: BTreeMap<u16, Vec<u16>> = BTreeMap::new();
        for ((cls, inst), entity) in &self.entities {
            if *cls == CLASS_GEM_IW_TP {
                let ctp_ptr = entity
                    .get_attr(1)
                    .filter(|b| b.len() >= 2)
                    .map(|b| u16::from_be_bytes([b[0], b[1]]))
                    .unwrap_or(0);
                let svc_ptr = entity
                    .get_attr(3)
                    .filter(|b| b.len() >= 2)
                    .map(|b| u16::from_be_bytes([b[0], b[1]]))
                    .unwrap_or(0);
                let mut vids = gem_iw_to_vids.get(inst).cloned().unwrap_or_default();
                if vids.is_empty() {
                    if let Some(mv) = mapper_to_vids.get(&svc_ptr) {
                        vids.extend(mv.iter().copied());
                    }
                }
                if !vids.is_empty() {
                    ctp_to_vids.entry(ctp_ptr).or_default().extend(vids);
                }
            }
        }

        // Collect multicast GEM CTP instances from ME 281.
        let mut mc_ctps = BTreeSet::new();
        for ((cls, _), entity) in &self.entities {
            if *cls == CLASS_MULTICAST_GEM_IW {
                if let Some(b) = entity.get_attr(1).filter(|b| b.len() >= 2) {
                    mc_ctps.insert(u16::from_be_bytes([b[0], b[1]]));
                }
            }
        }

        // Emit resolved data paths from ME 268 -> ME 262 T-CONT.
        let mut paths = Vec::new();
        for ((cls, inst), entity) in &self.entities {
            if *cls != CLASS_GEM_PORT_NETWORK_CTP {
                continue;
            }
            let gem_id = entity
                .get_attr(1)
                .filter(|b| b.len() >= 2)
                .map(|b| u16::from_be_bytes([b[0], b[1]]))
                .unwrap_or(0);
            if gem_id == 0 {
                continue;
            }
            let tcont_ptr = entity
                .get_attr(2)
                .filter(|b| b.len() >= 2)
                .map(|b| u16::from_be_bytes([b[0], b[1]]))
                .unwrap_or(0);
            let dir = entity.get_attr(3).and_then(|b| b.first()).copied().unwrap_or(3);
            let is_mc = mc_ctps.contains(inst) || dir == 2;
            let alloc_id = if is_mc {
                0
            } else {
                self.entities
                    .get(&(CLASS_T_CONT, tcont_ptr))
                    .and_then(|t| t.get_attr(1))
                    .filter(|b| b.len() >= 2)
                    .map(|b| u16::from_be_bytes([b[0], b[1]]))
                    .filter(|a| *a != 0 && *a != 0x00ff && *a != 0xffff)
                    .unwrap_or(0)
            };
            let outer_vid = ctp_to_vids
                .get(inst)
                .and_then(|v| v.first().copied())
                .or_else(|| if is_mc { multicast_vids.iter().next().copied() } else { me171_vids.first().copied() })
                .unwrap_or(0);
            paths.push(ResolvedDataPath {
                alloc_id,
                gem_id,
                outer_vid,
                multicast: is_mc,
            });
        }

        vlans.unicast = unicast_vids.into_iter().collect();
        vlans.multicast = multicast_vids.into_iter().collect();
        vlans.igmp = igmp_vids.into_iter().collect();
        (paths, vlans)
    }

    /// Format a redacted human-readable MIB dump (omitting PSK, passwords, and keys).
    pub fn format_redacted_dump(&self) -> String {
        let mut out = String::new();
        out.push_str(&format!(
            "# airoha-omcid MIB dump (entities={} vendor_records={})\n",
            self.entities.len(),
            self.vendor_store.len()
        ));
        for ((cls, inst), entity) in &self.entities {
            let name = spec_for_class(*cls).map(|s| s.name).unwrap_or("unknown");
            out.push_str(&format!("ME class={cls} (0x{cls:04x}) inst=0x{inst:04x} [{name}]\n"));
            for (idx, val) in &entity.attrs {
                let redacted = (*cls == CLASS_ONU_G && *idx == 11)
                    || (*cls == CLASS_CTC_LOID_AUTH && *idx == 3)
                    || (*cls == CLASS_ENHANCED_SECURITY_CTRL
                        && matches!(*idx, 2 | 5 | 6 | 7 | 10 | 11));
                if redacted {
                    out.push_str(&format!("  attr {idx:>2}: <redacted {}B>\n", val.len()));
                } else {
                    let hex: String = val.iter().map(|b| format!("{b:02x}")).collect();
                    out.push_str(&format!("  attr {idx:>2} ({:>2}B): {hex}\n", val.len()));
                }
            }
        }
        out
    }

    pub fn create_extended_vlan(
        &mut self,
        vlan: ExtendedVlan,
    ) -> Result<(), Error> {
        let entity = vlan.to_entity()?;
        self.entities.insert((CLASS_EXTENDED_VLAN, vlan.instance), entity);
        Ok(())
    }

    pub fn latch_mib_upload(&mut self) -> Result<u16, Error> {
        self.snapshot.clear();
        for entity in self.entities.values() {
            for (class, instance, mask, data) in entity.upload_chunks() {
                self.snapshot.push(UploadChunk { class, instance, mask, data });
            }
        }
        u16::try_from(self.snapshot.len())
            .map_err(|_| Error::Protocol("MIB upload snapshot exceeds 65535 chunks".into()))
    }

    pub fn handle_request(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        if !request.is_request() {
            return None;
        }
        let response = match request.action {
            MT_CREATE => self.handle_create(request),
            MT_DELETE => self.handle_delete(request),
            MT_SET => self.handle_set(request),
            MT_GET | MT_GET_CURRENT_DATA => self.handle_get(request),
            MT_GET_ALL_ALARMS => Some(OmciMessage::get_all_alarms_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                0,
            )),
            MT_GET_NEXT => self.handle_get_next(request),
            MT_TEST => Some(OmciMessage::test_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_SUCCESS,
            )),
            MT_MIB_UPLOAD => self.handle_mib_upload(request),
            MT_MIB_UPLOAD_NEXT => self.handle_mib_upload_next(request),
            MT_MIB_RESET => self.handle_mib_reset(request),
            _ => None,
        }?;
        Some(response.extended(request.extended))
    }

    fn handle_create(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        let Some(spec) = spec_for_class(request.me_class) else {
            if is_vendor_extended_class(request.me_class) {
                let key = (request.me_class, request.me_instance);
                if self.vendor_store.contains_key(&key) {
                    return Some(OmciMessage::create_response(
                        request.me_class,
                        request.me_instance,
                        request.transaction_id,
                        RESULT_INSTANCE_EXISTS,
                    ));
                }
                self.vendor_store.insert(
                    key,
                    VendorMeRecord {
                        create_payload: request.content.clone(),
                        sets: BTreeMap::new(),
                    },
                );
                self.bump_mib_data_sync();
                return Some(OmciMessage::create_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_SUCCESS,
                ));
            }
            return Some(OmciMessage::create_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_ME,
            ));
        };
        if spec.creator != Creator::Olt {
            return Some(OmciMessage::create_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_NOT_SUPPORTED,
            ));
        }
        if self.entities.contains_key(&(request.me_class, request.me_instance)) {
            return Some(OmciMessage::create_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_INSTANCE_EXISTS,
            ));
        }
        let parsed = match spec.parse_create(&request.content) {
            Ok(attrs) => attrs,
            Err(_) => {
                return Some(OmciMessage::create_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_PARAMETER_ERROR,
                ));
            }
        };
        if request.me_class == CLASS_EXTENDED_VLAN {
            let assoc = parsed.get(&1).and_then(|value| value.first()).copied().unwrap_or(0);
            let pointer = parsed
                .get(&7)
                .and_then(|value| {
                    if value.len() == 2 {
                        Some(u16::from_be_bytes([value[0], value[1]]))
                    } else {
                        None
                    }
                })
                .unwrap_or(0);
            let enhanced = parsed.get(&9).and_then(|value| value.first()).copied().unwrap_or(0);
            let mut vlan = ExtendedVlan::new(request.me_instance, assoc, pointer);
            vlan.enhanced_mode = enhanced;
            vlan.input_tpid = self.profile.default_vlan_tpid;
            vlan.output_tpid = self.profile.default_vlan_tpid;
            if let Err(_) = vlan.validate() {
                return Some(OmciMessage::create_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_PARAMETER_ERROR,
                ));
            }
            let entity = match vlan.to_entity() {
                Ok(entity) => entity,
                Err(_) => {
                    return Some(OmciMessage::create_response(
                        request.me_class,
                        request.me_instance,
                        request.transaction_id,
                        RESULT_PARAMETER_ERROR,
                    ));
                }
            };
            self.entities.insert((request.me_class, request.me_instance), entity);
        } else {
            let mut entity = ManagedEntity::new(request.me_class, request.me_instance);
            entity.attrs = parsed;
            self.entities.insert((request.me_class, request.me_instance), entity);
        }
        self.bump_mib_data_sync();
        Some(OmciMessage::create_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            RESULT_SUCCESS,
        ))
    }

    fn handle_delete(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        let Some(spec) = spec_for_class(request.me_class) else {
            if is_vendor_extended_class(request.me_class) {
                let removed = self
                    .vendor_store
                    .remove(&(request.me_class, request.me_instance))
                    .is_some();
                if removed {
                    self.bump_mib_data_sync();
                }
                return Some(OmciMessage::delete_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    if removed { RESULT_SUCCESS } else { RESULT_UNKNOWN_INSTANCE },
                ));
            }
            return Some(OmciMessage::delete_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_ME,
            ));
        };
        if spec.creator != Creator::Olt {
            return Some(OmciMessage::delete_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_NOT_SUPPORTED,
            ));
        }
        let removed = self.entities.remove(&(request.me_class, request.me_instance)).is_some();
        self.table_written
            .retain(|(cls, inst, _)| !(*cls == request.me_class && *inst == request.me_instance));
        if removed {
            self.bump_mib_data_sync();
        }
        Some(OmciMessage::delete_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            if removed { RESULT_SUCCESS } else { RESULT_UNKNOWN_INSTANCE },
        ))
    }

    fn handle_set(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        if request.content.len() < 2 {
            return Some(OmciMessage::set_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_PARAMETER_ERROR,
                0,
            ));
        }
        // Hide disabled Class 332 and disabled CTC LOID Auth ME (0xfffa) completely.
        if (request.me_class == CLASS_ENHANCED_SECURITY_CTRL
            && !self.identity.enhanced_security_enabled())
            || (request.me_class == CLASS_CTC_LOID_AUTH && !self.ctc_loid_me_enabled())
        {
            return Some(OmciMessage::set_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_ME,
                0,
            ));
        }
        let Some(spec) = spec_for_class(request.me_class) else {
            if is_vendor_extended_class(request.me_class) {
                let mask = u16::from_be_bytes([request.content[0], request.content[1]]);
                let entry = self
                    .vendor_store
                    .entry((request.me_class, request.me_instance))
                    .or_default();
                entry.sets.insert(mask, request.content[2..].to_vec());
                self.bump_mib_data_sync();
                return Some(OmciMessage::set_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_SUCCESS,
                    0,
                ));
            }
            return Some(OmciMessage::set_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_ME,
                0,
            ));
        };
        if !self.entities.contains_key(&(request.me_class, request.me_instance)) {
            return Some(OmciMessage::set_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_INSTANCE,
                0,
            ));
        }
        let mask = u16::from_be_bytes([request.content[0], request.content[1]]);
        let (attrs, exec_mask) = match spec.parse_set(mask, &request.content[2..], request.extended) {
            Ok(result) => result,
            Err(_) => {
                return Some(OmciMessage::set_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_PARAMETER_ERROR,
                    mask,
                ));
            }
        };
        if exec_mask != 0 {
            return Some(OmciMessage::set_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_PARAMETER_ERROR,
                exec_mask,
            ));
        }
        let entity = self
            .entities
            .get(&(request.me_class, request.me_instance))
            .cloned()
            .expect("instance existence checked above");
        let mut candidate = entity;
        for (index, value) in attrs {
            let is_table = spec
                .attrs
                .iter()
                .find(|a| a.index == index)
                .is_some_and(|a| a.variable);
            if is_table && request.me_class == CLASS_EXTENDED_VLAN && index == 6 && value.len() == 16 {
                // G.988 Table Set: first OLT Set replaces initial placeholder defaults;
                // subsequent Sets merge/update by 8-byte key (0xff.. deletes).
                let first_write = self.table_written.insert((request.me_class, request.me_instance, index));
                let existing = if first_write {
                    Vec::new()
                } else {
                    candidate.attrs.get(&index).cloned().unwrap_or_default()
                };
                let mut out_rows = Vec::new();
                let delete = value[8..16].iter().all(|b| *b == 0xff);
                let mut replaced = false;
                for row in existing.chunks_exact(16) {
                    if row[..8] == value[..8] {
                        replaced = true;
                        if !delete {
                            out_rows.extend_from_slice(&value);
                        }
                    } else {
                        out_rows.extend_from_slice(row);
                    }
                }
                if !replaced && !delete {
                    out_rows.extend_from_slice(&value);
                }
                candidate.attrs.insert(index, out_rows);
            } else if request.me_class == CLASS_ENHANCED_SECURITY_CTRL && index == 2 {
                security::update_indexed_table(&mut self.esc_olt_challenges, &value);
                candidate.attrs.insert(
                    2,
                    security::encode_indexed_table_wire(&self.esc_olt_challenges),
                );
            } else if request.me_class == CLASS_ENHANCED_SECURITY_CTRL && index == 7 {
                security::update_indexed_table(&mut self.esc_olt_results, &value);
                candidate.attrs.insert(
                    7,
                    security::encode_indexed_table_wire(&self.esc_olt_results),
                );
            } else if request.me_class == CLASS_ENHANCED_SECURITY_CTRL && index == 11 {
                security::update_broadcast_key_table(&mut self.esc_broadcast_keys, &value);
                candidate.attrs.insert(
                    11,
                    security::encode_broadcast_key_table(&self.esc_broadcast_keys),
                );
            } else if is_table && request.me_class != CLASS_ONU_REMOTE_DEBUG {
                let first_write = self.table_written.insert((request.me_class, request.me_instance, index));
                let mut existing = if first_write {
                    Vec::new()
                } else {
                    candidate.attrs.get(&index).cloned().unwrap_or_default()
                };
                existing.extend_from_slice(&value);
                candidate.attrs.insert(index, existing);
            } else {
                candidate.attrs.insert(index, value);
            }
        }
        if request.me_class == CLASS_ENHANCED_SECURITY_CTRL {
            let psk = self.identity.omci_psk.unwrap_or(security::DEFAULT_PSK);
            // Step 1/2: OLT sets OLT_challenge_status (attr 3) = 1.
            if (mask & mask_bit(3)) != 0
                && candidate.get_attr(3).and_then(|v| v.first()).copied() == Some(1)
            {
                let olt_caps = candidate.get_attr(1).unwrap_or(&[0u8; 16]);
                let cap = security::select_crypto_capability(olt_caps)
                    .unwrap_or(security::CRYPTO_CAP_AES_CMAC_128);
                let olt_chal = security::flatten_indexed_table(&self.esc_olt_challenges);
                let onu_chal = self
                    .test_onu_challenge
                    .unwrap_or_else(security::random_challenge_16);
                let onu_res =
                    security::onu_authentication_result(&psk, cap, &olt_chal, &onu_chal);
                candidate.set_attr(4, vec![cap]);
                candidate.set_attr(5, onu_chal.to_vec());
                candidate.set_attr(6, onu_res.to_vec());
                candidate.set_attr(9, vec![security::AUTH_STATUS_INDETERMINATE]);
                candidate.set_attr(10, vec![0u8; 16]);
            }
            // Step 3: OLT sets OLT_result_status (attr 8) = 1.
            if (mask & mask_bit(8)) != 0
                && candidate.get_attr(8).and_then(|v| v.first()).copied() == Some(1)
            {
                let cap = candidate
                    .get_attr(4)
                    .and_then(|v| v.first())
                    .copied()
                    .unwrap_or(security::CRYPTO_CAP_AES_CMAC_128);
                let onu_chal = candidate.get_attr(5).unwrap_or(&[]);
                let olt_chal = security::flatten_indexed_table(&self.esc_olt_challenges);
                let olt_res = security::flatten_indexed_table(&self.esc_olt_results);
                let serial = self.identity.serial_number.unwrap_or([0u8; 8]);
                let expected = security::olt_authentication_result(
                    &psk,
                    cap,
                    onu_chal,
                    &olt_chal,
                    &serial,
                );
                if !onu_chal.is_empty() && security::constant_time_eq(&olt_res, &expected) {
                    let msk = security::master_session_key(&psk, &olt_chal, onu_chal);
                    let msk_name = security::master_session_key_name(&psk, onu_chal, &olt_chal);
                    candidate.set_attr(9, vec![security::AUTH_STATUS_SUCCESS]);
                    candidate.set_attr(10, msk_name.to_vec());
                    self.pending_msk = Some(msk);
                } else {
                    candidate.set_attr(9, vec![security::AUTH_STATUS_FAILURE]);
                    candidate.set_attr(10, vec![0u8; 16]);
                }
            }
        }
        if request.me_class == CLASS_CTC_LOID_AUTH {
            if let Some(st) = candidate.get_attr(4).and_then(|v| v.first()).copied() {
                if st != 0 {
                    self.preserved_ctc_loid_status = Some(st);
                }
            }
        }
        if request.me_class == CLASS_EXTENDED_VLAN {
            if ExtendedVlan::from_entity(&candidate).is_err() {
                return Some(OmciMessage::set_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_PARAMETER_ERROR,
                    mask,
                ));
            }
        }
        self.entities.insert((request.me_class, request.me_instance), candidate);
        self.bump_mib_data_sync();
        Some(OmciMessage::set_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            RESULT_SUCCESS,
            0,
        ))
    }

    fn handle_get_next(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        if request.content.len() < 4 {
            return Some(OmciMessage::get_next_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_PARAMETER_ERROR,
                0,
                &[],
            ));
        }
        let mask = u16::from_be_bytes([request.content[0], request.content[1]]);
        let seq = u16::from_be_bytes([request.content[2], request.content[3]]) as usize;
        let Some(entity) = self.entities.get(&(request.me_class, request.me_instance)) else {
            if is_vendor_extended_class(request.me_class) {
                return Some(OmciMessage::get_next_response(
                    request.me_class,
                    request.me_instance,
                    request.transaction_id,
                    RESULT_SUCCESS,
                    mask,
                    &[],
                ));
            }
            return Some(OmciMessage::get_next_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_UNKNOWN_INSTANCE,
                0,
                &[],
            ));
        };
        let chunk_max = if request.extended { EXTENDED_MAX_CONTENT - 3 } else { 29 };
        let Some(attr_idx) = (1u8..=16).find(|i| (mask & (0x8000u16 >> (i - 1))) != 0) else {
            return Some(OmciMessage::get_next_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                RESULT_PARAMETER_ERROR,
                0,
                &[],
            ));
        };
        let table: &[u8] = match self
            .get_next_cache
            .get(&(request.me_class, request.me_instance, attr_idx))
        {
            Some(cached) => cached.as_slice(),
            None => entity.get_attr(attr_idx).unwrap_or(&[]),
        };
        let off = seq.saturating_mul(chunk_max);
        let slice = if off < table.len() {
            &table[off..(off + chunk_max).min(table.len())]
        } else {
            &[][..]
        };
        Some(OmciMessage::get_next_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            RESULT_SUCCESS,
            0x8000u16 >> (attr_idx - 1),
            slice,
        ))
    }

    fn handle_get(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        let resp_action = request.action;
        let make_resp = |result: u8, mask: u16, attrs: &[u8]| -> OmciMessage {
            let mut msg = OmciMessage::get_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                result,
                mask,
                attrs,
            );
            msg.action = resp_action;
            msg
        };
        if request.content.len() < 2 {
            return Some(make_resp(RESULT_PARAMETER_ERROR, 0, &[]));
        }
        if (request.me_class == CLASS_ENHANCED_SECURITY_CTRL
            && !self.identity.enhanced_security_enabled())
            || (request.me_class == CLASS_CTC_LOID_AUTH && !self.ctc_loid_me_enabled())
        {
            return Some(make_resp(RESULT_UNKNOWN_ME, 0, &[]));
        }
        let Some(_spec) = spec_for_class(request.me_class) else {
            if is_vendor_extended_class(request.me_class) {
                let mask = u16::from_be_bytes([request.content[0], request.content[1]]);
                let max_attrs = if request.extended {
                    EXTENDED_GET_MAX_ATTRS
                } else {
                    BASELINE_GET_MAX_ATTRS
                };
                if let Some(rec) = self.vendor_store.get(&(request.me_class, request.me_instance)) {
                    if let Some(payload) = rec.sets.get(&mask) {
                        let clipped = &payload[..payload.len().min(max_attrs)];
                        return Some(make_resp(RESULT_SUCCESS, mask, clipped));
                    }
                }
                return Some(make_resp(RESULT_SUCCESS, 0, &[]));
            }
            return Some(make_resp(RESULT_UNKNOWN_ME, 0, &[]));
        };
        let Some(entity) = self.entities.get(&(request.me_class, request.me_instance)) else {
            return Some(make_resp(RESULT_UNKNOWN_INSTANCE, 0, &[]));
        };
        let mask = u16::from_be_bytes([request.content[0], request.content[1]]);
        let (used_mask, failed_mask, data, tables) = match entity.encode_get_mask(mask) {
            Ok(result) => result,
            Err(_) => return Some(make_resp(RESULT_PARAMETER_ERROR, 0, &[])),
        };
        if used_mask == 0 && failed_mask != 0 {
            return Some(make_resp(RESULT_PARAMETER_ERROR, 0, &[]));
        }
        let max_attrs = if request.extended {
            EXTENDED_GET_MAX_ATTRS
        } else {
            BASELINE_GET_MAX_ATTRS
        };
        if data.len() > max_attrs {
            return Some(make_resp(RESULT_PROCESSING_ERROR, 0, &[]));
        }
        for (attr_idx, bytes) in tables {
            self.get_next_cache
                .insert((request.me_class, request.me_instance, attr_idx), bytes);
        }
        Some(make_resp(RESULT_SUCCESS, used_mask, &data))
    }

    fn handle_mib_upload(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        let (result, count) = match self.latch_mib_upload() {
            Ok(count) => (RESULT_SUCCESS, count),
            Err(_) => (RESULT_PROCESSING_ERROR, 0),
        };
        Some(OmciMessage::mib_upload_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            result,
            count,
        ))
    }

    fn handle_mib_upload_next(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        if request.content.len() < 2 {
            return Some(OmciMessage::mib_upload_next_response(
                request.me_class,
                request.me_instance,
                request.transaction_id,
                0,
                0,
                0,
                &[],
            ));
        }
        let sequence = u16::from_be_bytes([request.content[0], request.content[1]]) as usize;
        let (class, instance, mask, data) = match self.snapshot.get(sequence) {
            Some(chunk) => (chunk.class, chunk.instance, chunk.mask, chunk.data.as_slice()),
            None => (0, 0, 0, &[][..]),
        };
        Some(OmciMessage::mib_upload_next_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            class,
            instance,
            mask,
            data,
        ))
    }

    fn handle_mib_reset(&mut self, request: &OmciMessage) -> Option<OmciMessage> {
        self.reset_to_defaults();
        Some(OmciMessage::mib_reset_response(
            request.me_class,
            request.me_instance,
            request.transaction_id,
            RESULT_SUCCESS,
        ))
    }
}

// ----------------------------------------------------------------------
// OLT-side diagnostic client (one-shot `omci ...` commands)
// ----------------------------------------------------------------------

pub struct OmciClient<'a> {
    transport: &'a mut dyn OmciTransport,
    next_tci: u16,
    extended: bool,
    timeout: Duration,
    retries: u8,
}

impl<'a> OmciClient<'a> {
    pub fn new(transport: &'a mut dyn OmciTransport, extended: bool) -> Self {
        Self { transport, next_tci: 1, extended, timeout: Duration::from_secs(2), retries: 3 }
    }

    fn tci(&mut self) -> u16 {
        let tci = self.next_tci & 0x7fff;
        self.next_tci = self.next_tci.wrapping_add(1);
        if self.next_tci == 0 || self.next_tci > 0x7fff {
            self.next_tci = 1;
        }
        tci
    }

    pub fn transact(&mut self, mut request: OmciMessage) -> Result<OmciMessage, Error> {
        request.extended = self.extended;
        request.device_id = if self.extended { crate::omci::DEVICE_ID_EXTENDED } else { crate::omci::DEVICE_ID_BASELINE };
        let wire = request.encode()?;
        for _ in 0..self.retries {
            self.transport.send_pdu(&wire)?;
            let deadline = Instant::now() + self.timeout;
            while Instant::now() < deadline {
                let Some(pdu) = self.transport.recv_pdu(Duration::from_millis(200))? else {
                    continue;
                };
                let Ok(message) = OmciMessage::decode(&pdu) else { continue };
                if !message.is_response()
                    || message.action != request.action
                    || message.transaction_id != request.transaction_id
                {
                    continue;
                }
                return Ok(message);
            }
        }
        Err(Error::Timeout(format!(
            "no OMCI response for action {} transaction {}",
            request.action, request.transaction_id
        )))
    }

    pub fn mib_upload(&mut self) -> Result<Vec<UploadChunk>, Error> {
        let tci = self.tci();
        let request = OmciMessage::mib_upload(ONU_DATA_CLASS, 0, tci);
        let response = self.transact(request)?;
        if response.result() != Some(RESULT_SUCCESS) || response.content.len() < 3 {
            return Err(Error::Protocol(format!(
                "MIB upload failed with result {:?}",
                response.result()
            )));
        }
        let count = u16::from_be_bytes([response.content[1], response.content[2]]);
        let mut chunks = Vec::with_capacity(count as usize);
        for sequence in 0..count {
            let tci = self.tci();
            let request = OmciMessage::mib_upload_next(ONU_DATA_CLASS, 0, tci, sequence);
            let response = self.transact(request)?;
            if response.content.len() < 6 {
                return Err(Error::Protocol(format!(
                    "short MIB upload next response at sequence {sequence}"
                )));
            }
            let class = u16::from_be_bytes([response.content[0], response.content[1]]);
            let instance = u16::from_be_bytes([response.content[2], response.content[3]]);
            let mask = u16::from_be_bytes([response.content[4], response.content[5]]);
            chunks.push(UploadChunk {
                class,
                instance,
                mask,
                data: response.content[6..].to_vec(),
            });
        }
        Ok(chunks)
    }

    pub fn get(&mut self, class: u16, instance: u16, mask: u16) -> Result<Vec<u8>, Error> {
        let tci = self.tci();
        let response = self.transact(OmciMessage::get(class, instance, tci, mask))?;
        if response.content.len() < 3 {
            return Err(Error::Protocol("short Get response".into()));
        }
        if response.content[0] != RESULT_SUCCESS {
            return Err(Error::Protocol(format!(
                "Get class {class} instance {instance} result {}",
                response.content[0]
            )));
        }
        let used_mask = u16::from_be_bytes([response.content[1], response.content[2]]);
        let attrs = &response.content[3..];
        let needed = expected_attr_length(class, used_mask, attrs.len());
        if needed > attrs.len() {
            return Err(Error::Protocol("Get response attribute data is truncated".into()));
        }
        Ok(attrs[..needed].to_vec())
    }

    pub fn create(&mut self, class: u16, instance: u16, data: Vec<u8>) -> Result<(), Error> {
        let tci = self.tci();
        let response = self.transact(OmciMessage::create(class, instance, tci, data))?;
        check_result("Create", &response)
    }

    pub fn delete(&mut self, class: u16, instance: u16) -> Result<(), Error> {
        let tci = self.tci();
        let response = self.transact(OmciMessage::delete(class, instance, tci))?;
        check_result("Delete", &response)
    }

    pub fn set(
        &mut self,
        class: u16,
        instance: u16,
        mask: u16,
        data: &[u8],
    ) -> Result<(), Error> {
        let tci = self.tci();
        let response = self.transact(OmciMessage::set(class, instance, tci, mask, data))?;
        check_result("Set", &response)
    }
}

fn expected_attr_length(class: u16, mask: u16, available: usize) -> usize {
    let Some(spec) = spec_for_class(class) else { return available };
    let mut length = 0usize;
    for index in 1u8..=16 {
        if !crate::omci::mask_contains(mask, index) {
            continue;
        }
        let Some(attr) = spec.attrs.iter().find(|attr| attr.index == index) else {
            continue;
        };
        if attr.variable {
            return available;
        }
        length += attr.size;
    }
    length.min(available)
}

fn check_result(operation: &str, response: &OmciMessage) -> Result<(), Error> {
    match response.result() {
        Some(RESULT_SUCCESS) => Ok(()),
        Some(result) => Err(Error::Protocol(format!("{operation} failed with result {result}"))),
        None => Err(Error::Protocol(format!("{operation} response has no result byte"))),
    }
}

// ----------------------------------------------------------------------
// Daemon loop
// ----------------------------------------------------------------------

#[derive(Clone, Debug)]
pub struct DaemonConfig {
    pub identity_paths: NvmemPaths,
    pub identity_pairs: Vec<(String, String)>,
    pub profile_name: Option<String>,
    pub prefer_veip: Option<bool>,
    pub netdev: Option<String>,
    pub omcc_mac: [u8; 6],
    pub key_rotate_seconds: u64,
    pub poll_ms: u64,
    pub keepalive_ms: u64,
    pub keepalive_retries: u32,
}

impl Default for DaemonConfig {
    fn default() -> Self {
        Self {
            identity_paths: NvmemPaths::discover(None, None, None, None),
            identity_pairs: Vec::new(),
            profile_name: None,
            prefer_veip: None,
            netdev: None,
            omcc_mac: DEFAULT_DESTINATION_MAC,
            // Data-key rotation must be driven by OLT Key_Control PLOAMd, not unilateral timer.
            key_rotate_seconds: 0,
            poll_ms: 1000,
            keepalive_ms: 1000,
            keepalive_retries: 3,
        }
    }
}

#[derive(Debug)]
struct ContinuityMonitor {
    last_poll: Instant,
    poll_interval: Duration,
    keepalive_interval: Duration,
    max_retries: u32,
    poll_failures: u32,
    keepalive_failures: u32,
}

impl ContinuityMonitor {
    fn new(poll_ms: u64, keepalive_ms: u64, max_retries: u32) -> Self {
        Self {
            last_poll: Instant::now(),
            poll_interval: Duration::from_millis(poll_ms.max(100)),
            keepalive_interval: Duration::from_millis(keepalive_ms.max(100)),
            max_retries: max_retries.max(1),
            poll_failures: 0,
            keepalive_failures: 0,
        }
    }

    fn state_due(&self) -> bool {
        self.last_poll.elapsed() >= self.poll_interval
    }

    fn keepalive_due(&self, last_state_ok: Instant) -> bool {
        last_state_ok.elapsed() >= self.keepalive_interval
    }

    fn record_success(&mut self) {
        self.last_poll = Instant::now();
        self.poll_failures = 0;
        self.keepalive_failures = 0;
    }

    fn record_state_failure(&mut self) -> bool {
        self.last_poll = Instant::now();
        self.poll_failures = self.poll_failures.saturating_add(1);
        self.poll_failures >= self.max_retries
    }

}

struct DaemonRuntime {
    control: NetlinkClient,
    xpon_family: u16,
    events: Option<NetlinkClient>,
    identity: Identity,
    profile: &'static VendorProfile,
    config: DaemonConfig,
    mib: Option<MibDb>,
    transport: Option<AfPacketTransport>,
    mode: u32,
    line_state: u32,
    netdev: String,
    line_up: bool,
    omci_rx: u64,
    omci_tx: u64,
    session_retry_at: Instant,
    session_backoff: Duration,
    key_slot: u32,
    last_key_rotation: Instant,
    key_retry_at: Instant,
    key_backoff: Duration,
    continuity: ContinuityMonitor,
    last_state_ok: Instant,
    reconcile_needed: bool,
    last_reconcile: Instant,
}

impl DaemonRuntime {
    fn log(&mut self, message: &str) {
        eprintln!("[airoha-omcid] {message}");
    }

    fn current_mib_sync(&self) -> u8 {
        self.mib
            .as_ref()
            .and_then(|m| m.entities.get(&(CLASS_ONU_DATA, 0)))
            .and_then(|e| e.get_attr(1))
            .and_then(|v| v.first())
            .copied()
            .unwrap_or(0)
    }

    fn current_auth_state(&self) -> &'static str {
        if !self.line_up {
            return "idle";
        }
        if let Some(mib) = &self.mib {
            if let Some(status) = mib
                .entities
                .get(&(CLASS_ONU_G, 0))
                .and_then(|e| e.get_attr(12))
                .and_then(|v| v.first())
                .copied()
            {
                match status {
                    1 => return "authenticated",
                    2..=4 => return "failed",
                    _ => {}
                }
            }
            if let Some(esc_status) = mib
                .entities
                .get(&(CLASS_ENHANCED_SECURITY_CTRL, 0))
                .and_then(|e| e.get_attr(9))
                .and_then(|v| v.first())
                .copied()
            {
                if esc_status == security::AUTH_STATUS_SUCCESS {
                    return "authenticated";
                }
                if esc_status == security::AUTH_STATUS_FAILURE {
                    return "failed";
                }
            }
            if let Some(ctc_status) = mib
                .entities
                .get(&(CLASS_CTC_LOID_AUTH, 0))
                .and_then(|e| e.get_attr(4))
                .and_then(|v| v.first())
                .copied()
            {
                match ctc_status {
                    1 => return "authenticated",
                    2..=4 => return "failed",
                    _ => {}
                }
            }
            if self.omci_rx > 0 {
                return "authenticating";
            }
            return "online";
        }
        "idle"
    }

    fn write_status(&self) {
        let mode_str = uapi::PonMode::from_u32(self.mode)
            .map(uapi::PonMode::as_str)
            .unwrap_or("unknown");
        let vendor_id = self.identity.vendor_id_string();
        let equipment_id = self
            .identity
            .equipment_id
            .clone()
            .unwrap_or_else(|| format!("{} ONU", self.profile.display_name));
        let hw_version = self
            .identity
            .effective_hardware_version()
            .unwrap_or("AIROHA-OPEN-OMCI");
        let sw_version = self
            .identity
            .effective_software_version()
            .unwrap_or("AIROHA-OPEN-OMCI");
        let operator_id = self.identity.effective_operator_id();
        let carrier = self.identity.effective_carrier().as_str();
        let onu_type = self.identity.effective_onu_type();
        let auth_mode = self.identity.effective_auth_mode();
        let omcc_version = format!("0x{:02x}", self.identity.effective_omcc_version());
        let loid_set = self
            .identity
            .loid
            .as_deref()
            .is_some_and(|s| !s.is_empty());
        let enhanced_security = self.identity.enhanced_security_enabled();
        let (paths, vlans) = self
            .mib
            .as_ref()
            .map(MibDb::resolve_provisioning)
            .unwrap_or_default();
        let olt_g = self
            .mib
            .as_ref()
            .map(MibDb::olt_g_info)
            .unwrap_or_default();
        let fmt_u16_list = |items: &[u16]| -> String {
            let parts: Vec<String> = items.iter().map(u16::to_string).collect();
            format!("[{}]", parts.join(","))
        };
        let updated_at = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let pid = std::process::id();
        let payload = format!(
            "{{\"running\":true,\"pid\":{pid},\"mode\":\"{}\",\"carrier\":\"{}\",\"onu_type\":{onu_type},\"auth_mode\":\"{}\",\"omcc_version\":\"{}\",\"vendor_id\":\"{}\",\"equipment_id\":\"{}\",\"hardware_version\":\"{}\",\"software_version\":\"{}\",\"operator_id\":\"{}\",\"olt_vendor\":\"{}\",\"olt_equipment_id\":\"{}\",\"olt_version\":\"{}\",\"loid_set\":{loid_set},\"enhanced_security\":{enhanced_security},\"alcl_hgu\":{},\"mib_sync\":{},\"data_paths\":{},\"unicast_vlans\":{},\"multicast_vlans\":{},\"igmp_vlans\":{},\"omci_rx\":{},\"omci_tx\":{},\"auth_state\":\"{}\",\"updated_at\":{updated_at}}}\n",
            json_escape(mode_str),
            json_escape(carrier),
            json_escape(auth_mode),
            json_escape(&omcc_version),
            json_escape(&vendor_id),
            json_escape(&equipment_id),
            json_escape(hw_version),
            json_escape(sw_version),
            json_escape(&operator_id),
            json_escape(&olt_g.vendor),
            json_escape(&olt_g.equipment_id),
            json_escape(&olt_g.version),
            self.identity.alcl_hgu_enabled(),
            self.current_mib_sync(),
            paths.len(),
            fmt_u16_list(&vlans.unicast),
            fmt_u16_list(&vlans.multicast),
            fmt_u16_list(&vlans.igmp),
            self.omci_rx,
            self.omci_tx,
            json_escape(self.current_auth_state()),
        );
        let path = Path::new(STATUS_FILE_PATH);
        let tmp = format!("{STATUS_FILE_PATH}.tmp.{pid}");
        let open_res = OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(true)
            .mode(0o644)
            .open(&tmp);
        if let Ok(mut file) = open_res {
            if file.write_all(payload.as_bytes()).is_ok() && file.sync_all().is_ok() {
                drop(file);
                if fs::rename(&tmp, path).is_err() {
                    let _ = fs::remove_file(&tmp);
                }
            } else {
                let _ = fs::remove_file(&tmp);
            }
        }
    }

    fn remove_status(&self) {
        let _ = fs::remove_file(STATUS_FILE_PATH);
    }

    fn open(config: DaemonConfig) -> Result<Self, Error> {
        let mut identity = Identity::load(&config.identity_paths)?;
        identity.apply_pairs(&config.identity_pairs)?;
        let observed_vendor = identity
            .vendor_id
            .map(|id| String::from_utf8_lossy(&id).into_owned())
            .or_else(|| identity.vendor_name.clone());
        let profile = select_profile(config.profile_name.as_deref(), observed_vendor.as_deref());
        let mut control = NetlinkClient::open()?;
        let family = control.resolve_family(uapi::XPON_FAMILY)?;
        let events = match open_event_client(uapi::XPON_FAMILY) {
            Ok(client) => Some(client),
            Err(err) => {
                eprintln!("[airoha-omcid] event group unavailable ({err}); falling back to state polling");
                None
            }
        };
        let continuity = ContinuityMonitor::new(
            config.poll_ms,
            config.keepalive_ms,
            config.keepalive_retries,
        );
        let now = Instant::now();
        Ok(Self {
            control,
            xpon_family: family.id,
            events,
            identity,
            profile,
            config,
            mib: None,
            transport: None,
            mode: 0,
            line_state: 0,
            netdev: String::new(),
            line_up: false,
            omci_rx: 0,
            omci_tx: 0,
            session_retry_at: now,
            session_backoff: Duration::from_secs(1),
            key_slot: 0,
            last_key_rotation: now,
            key_retry_at: now,
            key_backoff: Duration::from_secs(1),
            continuity,
            last_state_ok: now,
            reconcile_needed: false,
            last_reconcile: now,
        })
    }

    /// Close the raw OMCC socket while RETAINING the MIB across line flaps / ENETDOWN,
    /// because OLTs can deactivate and re-enter O5 without issuing MIB Reset.
    fn close_transport(&mut self, reason: &str) {
        let had_transport = self.transport.is_some();
        if had_transport {
            self.log(&format!("pausing OMCC transport (MIB retained): {reason}"));
        }
        self.transport = None;
        if let Some(mib) = self.mib.as_mut() {
            mib.clear_transient_caches();
        }
        self.reconcile_needed = true;
        if had_transport {
            self.write_status();
        }
    }

    fn schedule_session_retry(&mut self, reason: &str) {
        self.close_transport(reason);
        self.session_retry_at = Instant::now() + self.session_backoff;
        self.session_backoff = (self.session_backoff * 2).min(Duration::from_secs(30));
    }

    fn open_session(&mut self) {
        if self.transport.is_some() {
            return;
        }
        let netdev = self
            .config
            .netdev
            .clone()
            .or_else(|| if self.netdev.is_empty() { None } else { Some(self.netdev.clone()) });
        let Some(netdev) = netdev else {
            self.schedule_session_retry("xpon state did not report a netdev");
            return;
        };
        match AfPacketTransport::open(&netdev, self.config.omcc_mac) {
            Ok(transport) => {
                self.transport = Some(transport);
                let reused = self.mib.is_some();
                if !reused {
                    let mib =
                        MibDb::new(self.identity.clone(), self.profile, self.config.prefer_veip);
                    self.mib = Some(mib);
                }
                self.session_backoff = Duration::from_secs(1);
                self.last_state_ok = Instant::now();
                self.last_key_rotation = Instant::now();
                self.key_backoff = Duration::from_secs(1);
                self.reconcile_needed = true;
                self.log(&format!(
                    "OMCI session active on {netdev} ({}), profile {}, UNI {}",
                    if reused { "MIB retained" } else { "fresh MIB" },
                    self.profile.display_name,
                    select_uni(self.profile, &UniObservation::default(), self.config.prefer_veip)
                        .as_str()
                ));
                self.write_status();
            }
            Err(err) => {
                let reason = format!("cannot open OMCC netdev: {err}");
                self.schedule_session_retry(&reason);
            }
        }
    }

    fn handle_event(&mut self, event: u32) {
        match event {
            uapi::XPON_EVENT_LINE_UP => {
                self.log("event LINE_UP");
                self.line_up = true;
                self.session_retry_at = Instant::now();
                self.session_backoff = Duration::from_secs(1);
                self.reconcile_needed = true;
                self.open_session();
            }
            uapi::XPON_EVENT_LINE_DOWN => {
                self.log("event LINE_DOWN");
                self.line_up = false;
                self.line_state = 0;
                self.schedule_session_retry("line down");
            }
            uapi::XPON_EVENT_TCONT_RETIRED => {
                self.log("event TCONT_RETIRED; scheduling kernel data-path reconciliation");
                if let Some(mib) = self.mib.as_mut() {
                    mib.clear_transient_caches();
                }
                self.reconcile_needed = true;
            }
            uapi::XPON_EVENT_ALLOC_ASSIGNED => {
                self.log("event ALLOC_ASSIGNED; retrying deferred data paths");
                self.reconcile_needed = true;
            }
            uapi::XPON_EVENT_KEY_ROTATED => {
                self.log("event KEY_ROTATED");
                self.last_key_rotation = Instant::now();
                self.key_backoff = Duration::from_secs(1);
            }
            other => self.log(&format!("unknown xPON event {other}")),
        }
    }

    fn drain_events(&mut self) {
        let result = match self.events.as_mut() {
            Some(events) => events.drain_events(),
            None => return,
        };
        match result {
            Ok(messages) => {
                let event_values: Vec<u32> = messages
                    .iter()
                    .filter_map(|message| message.attrs.u32(uapi::XPON_A_EVENT).ok())
                    .collect();
                for event in event_values {
                    self.handle_event(event);
                }
            }
            Err(err) => {
                let message = format!("event receive failed: {err}");
                self.log(&message);
            }
        }
    }

    fn poll_state(&mut self) {
        match xpon_get_state(&mut self.control, self.xpon_family) {
            Ok(state) => {
                self.continuity.record_success();
                self.last_state_ok = Instant::now();
                self.mode = state.mode;
                self.line_state = state.line_state;
                if !state.netdev.is_empty() {
                    self.netdev = state.netdev;
                }
                let up = state.line_state == 2;
                if up != self.line_up {
                    if up {
                        self.log("line state O5/online");
                        self.line_up = true;
                        self.session_retry_at = Instant::now();
                        self.session_backoff = Duration::from_secs(1);
                        self.reconcile_needed = true;
                        self.open_session();
                    } else {
                        self.log(&format!("line state {} (not online)", state.line_state));
                        self.line_up = false;
                        self.schedule_session_retry("line is not O5/online");
                    }
                }
                if let Ok(bosa) = xpon_get_bosa(&mut self.control, self.xpon_family) {
                    if let Some(mib) = self.mib.as_mut() {
                        mib.update_optical_levels_01uw(bosa.rx_power_01uw, bosa.tx_power_01uw);
                    }
                }
                self.write_status();
            }
            Err(err) => {
                let message = format!("GET_STATE failed: {err}");
                self.log(&message);
                if self.continuity.record_state_failure() {
                    self.log("continuity failure threshold reached; treating line as down");
                    self.line_up = false;
                    self.line_state = 0;
                    self.schedule_session_retry("xPON control-plane continuity lost");
                }
            }
        }
    }

    fn maybe_rotate_key(&mut self) {
        if self.config.key_rotate_seconds == 0 || !self.line_up {
            return;
        }
        let now = Instant::now();
        if now < self.key_retry_at {
            return;
        }
        if now.duration_since(self.last_key_rotation)
            < Duration::from_secs(self.config.key_rotate_seconds)
        {
            return;
        }
        let requested_slot = 1 - (self.key_slot & 1);
        match xpon_ploam_key_rotate(&mut self.control, self.xpon_family, requested_slot) {
            Ok(new_slot) => {
                self.key_slot = new_slot & 1;
                self.last_key_rotation = Instant::now();
                self.key_backoff = Duration::from_secs(1);
                self.log(&format!("PLOAM key rotated to slot {}", self.key_slot));
            }
            Err(err) => {
                self.log(&format!("PLOAM key rotation failed: {err}"));
                self.key_retry_at = Instant::now() + self.key_backoff;
                self.key_backoff = (self.key_backoff * 2).min(Duration::from_secs(60));
            }
        }
    }

    fn process_omci(&mut self) {
        let mut processed = 0usize;
        loop {
            let received = match self.transport.as_mut() {
                Some(transport) => transport.recv_pdu(Duration::from_millis(0)),
                None => return,
            };
            let pdu = match received {
                Ok(Some(pdu)) => pdu,
                Ok(None) => return,
                Err(err) => {
                    let message = format!("OMCC receive failed: {err}");
                    self.log(&message);
                    self.schedule_session_retry("OMCC receive error");
                    return;
                }
            };
            let message = match OmciMessage::decode(&pdu) {
                Ok(message) => message,
                Err(err) => {
                    let text = format!("discarding malformed OMCI PDU: {err}");
                    self.log(&text);
                    continue;
                }
            };
            self.omci_rx = self.omci_rx.saturating_add(1);
            let prev_auth = self.current_auth_state();
            let Some(response) = self.mib.as_mut().and_then(|mib| mib.handle_request(&message)) else {
                continue;
            };
            if self.identity.verbose_logging() {
                let req_mask = if message.content.len() >= 2
                    && matches!(
                        message.action,
                        MT_GET | MT_SET | MT_GET_NEXT | MT_GET_CURRENT_DATA
                    ) {
                    u16::from_be_bytes([message.content[0], message.content[1]])
                } else {
                    0
                };
                self.log(&format!(
                    "OMCI act={} class={} inst=0x{:04x} mask=0x{:04x} ext={} -> res={:?}",
                    message.action,
                    message.me_class,
                    message.me_instance,
                    req_mask,
                    message.extended,
                    response.result()
                ));
            }
            let wire = match response.encode() {
                Ok(wire) => wire,
                Err(err) => {
                    let text = format!("cannot encode OMCI response: {err}");
                    self.log(&text);
                    continue;
                }
            };
            let sent = match self.transport.as_mut() {
                Some(transport) => transport.send_pdu(&wire),
                None => return,
            };
            if let Err(err) = sent {
                let text = format!("OMCC send failed: {err}");
                self.log(&text);
                self.schedule_session_retry("OMCC transmit error");
                return;
            }
            self.omci_tx = self.omci_tx.saturating_add(1);
            // Install Class 332 MSK and reconcile data paths AFTER the OMCI reply is on the wire.
            self.install_pending_msk();
            self.note_omci_change(&message, &response);
            if self.current_auth_state() != prev_auth
                || message.me_class == CLASS_OLT_G
                || matches!(
                    message.me_class,
                    CLASS_GEM_PORT_NETWORK_CTP
                        | CLASS_VLAN_TAGGING_FILTER
                        | CLASS_EXTENDED_VLAN
                        | CLASS_MULTICAST_OPS_PROFILE
                )
            {
                self.write_status();
            }
            self.maybe_dump_mib();
            processed += 1;
            if processed >= 64 {
                return;
            }
        }
    }

    fn install_pending_msk(&mut self) {
        let Some(msk) = self.mib.as_mut().and_then(MibDb::take_pending_msk) else {
            return;
        };
        let hex: String = msk.iter().map(|b| format!("{b:02x}")).collect();
        match fs::write(KERNEL_OMCI_MSK_PATH, format!("{hex}\n")) {
            Ok(()) => self.log("Class 332 derived MSK installed into kernel xPON driver"),
            Err(err) => self.log(&format!(
                "warning: failed to write Class 332 MSK to {KERNEL_OMCI_MSK_PATH}: {err}"
            )),
        }
    }

    fn maybe_dump_mib(&mut self) {
        if !DUMP_REQUESTED.swap(false, Ordering::SeqCst) {
            return;
        }
        let Some(dump) = self.mib.as_ref().map(MibDb::format_redacted_dump) else {
            return;
        };
        let tmp = format!("{MIB_DUMP_PATH}.tmp.{}", std::process::id());
        if let Ok(mut f) = OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(true)
            .mode(0o600)
            .open(&tmp)
        {
            if f.write_all(dump.as_bytes()).is_ok() && f.sync_all().is_ok() {
                drop(f);
                if fs::rename(&tmp, MIB_DUMP_PATH).is_ok() {
                    self.log(&format!("wrote redacted MIB dump to {MIB_DUMP_PATH}"));
                    return;
                }
            }
            let _ = fs::remove_file(&tmp);
        }
    }

    fn note_omci_change(&mut self, request: &OmciMessage, response: &OmciMessage) {
        if response.content.first().copied().unwrap_or(1) != RESULT_SUCCESS {
            return;
        }
        if matches!(
            request.me_class,
            CLASS_T_CONT
                | CLASS_GEM_PORT_NETWORK_CTP
                | CLASS_GEM_IW_TP
                | CLASS_DOT1P_MAPPER
                | CLASS_MAC_BRIDGE_PORT_CFG
                | CLASS_VLAN_TAGGING_FILTER
                | CLASS_EXTENDED_VLAN
                | CLASS_MULTICAST_GEM_IW
                | CLASS_MULTICAST_OPS_PROFILE
        ) && matches!(request.action, MT_CREATE | MT_SET | MT_DELETE)
        {
            self.reconcile_needed = true;
            self.reconcile_kernel_paths();
        }
    }

    fn reconcile_kernel_paths(&mut self) {
        if !self.line_up {
            return;
        }
        let Some(mib) = self.mib.as_ref() else {
            return;
        };
        let (paths, _vlans) = mib.resolve_provisioning();
        self.last_reconcile = Instant::now();
        if paths.is_empty() {
            self.reconcile_needed = false;
            return;
        }
        let kernel_tconts = match xpon_get_tconts(&mut self.control, self.xpon_family) {
            Ok(list) => list,
            Err(err) => {
                self.log(&format!("GET_TCONTS failed during reconcile: {err}"));
                return;
            }
        };
        let mut any_deferred = false;
        let is_xg = matches!(self.mode, 2 | 3);
        let mut next_gpon_ch = 1u32;
        for path in &paths {
            if path.multicast {
                continue;
            }
            if path.alloc_id == 0 {
                any_deferred = true;
                continue;
            }
            // Match PLOAM-assigned T-CONT channel (1..31) by alloc_id; on XG(S)-PON
            // defer cleanly until Assign_Alloc-ID populates the kernel slot.
            let matched = kernel_tconts
                .iter()
                .find(|t| t.valid && t.channel >= 1 && t.alloc_id == path.alloc_id);
            let target_ch = if let Some(entry) = matched {
                if entry.gem_or_llid == path.gem_id && entry.outer_vid == path.outer_vid {
                    continue; // already in sync
                }
                entry.channel
            } else if is_xg {
                any_deferred = true;
                continue;
            } else {
                let ch = next_gpon_ch;
                next_gpon_ch = (next_gpon_ch + 1).min(31);
                ch
            };
            let attrs = [
                Attr::u32(uapi::XPON_A_TCONT, target_ch),
                Attr::u32(uapi::XPON_A_ALLOC_ID, u32::from(path.alloc_id)),
                Attr::u32(uapi::XPON_A_GEM_OR_LLID, u32::from(path.gem_id)),
                Attr::u32(uapi::XPON_A_OUTER_VID, u32::from(path.outer_vid)),
                Attr::u8(uapi::XPON_A_TCONT_VALID, 1),
            ];
            if let Err(err) = self.control.request(
                self.xpon_family,
                uapi::XPON_CMD_SET_TCONT,
                uapi::AIROHA_NL_VERSION,
                0,
                &attrs,
            ) {
                any_deferred = true;
                self.log(&format!(
                    "SET_TCONT ch={target_ch} alloc={} gem={} vid={} deferred: {err}",
                    path.alloc_id, path.gem_id, path.outer_vid
                ));
            }
        }
        self.reconcile_needed = any_deferred;
    }

    fn run(&mut self) -> Result<(), Error> {
        STOP_REQUESTED.store(false, Ordering::SeqCst);
        DUMP_REQUESTED.store(false, Ordering::SeqCst);
        // SAFETY: standard POSIX umask and async-signal-safe AtomicBool handlers.
        unsafe {
            umask(0o077);
            signal(SIGINT, handle_stop_signal);
            signal(SIGTERM, handle_stop_signal);
            signal(SIGUSR2, handle_dump_signal);
        }
        self.write_status();
        self.poll_state();
        while !STOP_REQUESTED.load(Ordering::Relaxed) {
            let omci_fd = self.transport.as_ref().map(|t| t.fd());
            let wait_result = self
                .events
                .as_ref()
                .map(|events| events.wait_readable_any(omci_fd, Duration::from_millis(100)));
            match wait_result {
                Some(Err(err)) => {
                    let text = format!("event wait failed: {err}");
                    self.log(&text);
                }
                Some(Ok(_)) => {}
                None => {
                    if let Some(fd) = omci_fd {
                        if let Err(err) = wait_readable_fd(fd, Duration::from_millis(100)) {
                            self.log(&format!("omci poll failed: {err}"));
                        }
                    } else {
                        thread::sleep(Duration::from_millis(100));
                    }
                }
            }
            if STOP_REQUESTED.load(Ordering::Relaxed) {
                break;
            }
            self.drain_events();
            let now = Instant::now();
            if self.continuity.state_due() || self.continuity.keepalive_due(self.last_state_ok) {
                self.poll_state();
            }
            if self.line_up {
                if self.transport.is_none() && now >= self.session_retry_at {
                    self.open_session();
                }
                self.maybe_rotate_key();
                self.process_omci();
                if self.reconcile_needed || self.last_reconcile.elapsed() >= Duration::from_secs(1) {
                    self.reconcile_kernel_paths();
                }
            } else {
                self.close_transport("line not up");
            }
            self.maybe_dump_mib();
        }
        self.remove_status();
        Ok(())
    }
}

/// Run the daemon until the process is terminated by procd or the operator.
pub fn run_daemon(config: DaemonConfig) -> Result<(), Error> {
    let mut runtime = DaemonRuntime::open(config)?;
    runtime.run()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::identity::Identity;
    use crate::me::{VlanRule, CLASS_EXTENDED_VLAN, CLASS_VEIP};
    use crate::omci::{mask_bit, OmciMessage};
    use crate::transport::OmciTransport;
    use std::collections::VecDeque;

    fn test_identity() -> Identity {
        let mut identity = Identity::default();
        identity.vendor_id = Some(*b"HWTC");
        identity.vendor_name = Some("HWTC".into());
        identity.serial_number = Some(*b"12345678");
        identity.loid = Some("loid@example".into());
        identity.password = Some("secret".into());
        identity.reg_id = Some(12);
        identity.equipment_id = Some("AIROHA-OPEN-ONU".into());
        identity.version = Some("1.0.0".into());
        identity.mac = Some([0x02, 0, 0, 0, 0, 1]);
        identity
    }

    fn test_mib() -> MibDb {
        MibDb::new(test_identity(), &crate::vendor::HUAWEI_PROFILE, None)
    }

    #[test]
    fn bootstrap_mib_has_required_managed_entities() {
        let mib = test_mib();
        assert!(mib.entities.contains_key(&(CLASS_ONU_G, 0)));
        assert!(mib.entities.contains_key(&(CLASS_ONU2_G, 0)));
        assert!(mib.entities.contains_key(&(CLASS_ANI_G, ANI_G_INSTANCE)));
        assert!(mib.entities.contains_key(&(CLASS_CARDHOLDER, 0x0101)));
        assert!(mib.entities.contains_key(&(CLASS_OLT_G, 0)));
        assert!(mib.entities.contains_key(&(CLASS_OMCI, 0)));
        assert!(mib.entities.contains_key(&(CLASS_CTC_LOID_AUTH, 0)));
        assert!(mib.entities.values().any(|entity| entity.class == 11));
        assert!(mib.entities.values().any(|entity| entity.class == CLASS_T_CONT));
        assert!(mib.entities.values().any(|entity| entity.class == CLASS_PRIORITY_QUEUE));
        let onu = mib.entities.get(&(CLASS_ONU_G, 0)).unwrap();
        assert_eq!(onu.get_attr(1).unwrap(), b"HWTC");
        assert_eq!(onu.get_attr(3).unwrap(), b"12345678");
        assert_eq!(&onu.get_attr(10).unwrap()[..12], b"loid@example");

        let zte = MibDb::new(test_identity(), &crate::vendor::ZTE_PROFILE, None);
        assert!(zte.entities.values().any(|entity| entity.class == CLASS_VEIP));
    }

    #[test]
    fn get_set_and_mib_upload_paths_work() {
        let mut mib = test_mib();
        let get = OmciMessage::get(CLASS_ONU_G, 0, 0x10, mask_bit(1) | mask_bit(3));
        let response = mib.handle_request(&get).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        assert_eq!(&response.content[0..3], &[0, 0xa0, 0]);
        assert_eq!(&response.content[3..7], b"HWTC");
        assert_eq!(&response.content[7..15], b"12345678");

        let pq_instance = crate::vendor::HUAWEI_PROFILE.instance_id(MeKind::PriorityQueue, 0);
        let set = OmciMessage::set(CLASS_PRIORITY_QUEUE, pq_instance, 0x11, mask_bit(8), &[7]);
        let response = mib.handle_request(&set).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        let stored = mib.entities.get(&(CLASS_PRIORITY_QUEUE, pq_instance)).unwrap();
        assert_eq!(stored.get_attr(8).unwrap(), &[7]);

        let upload = OmciMessage::mib_upload(ONU_DATA_CLASS, 0, 0x12);
        let response = mib.handle_request(&upload).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        let count = u16::from_be_bytes([response.content[1], response.content[2]]);
        assert!(count > 0);
        let mut found_get = false;
        let mut found_me171 = false;
        for sequence in 0..count {
            let next = OmciMessage::mib_upload_next(ONU_DATA_CLASS, 0, 0x13, sequence);
            let response = mib.handle_request(&next).unwrap();
            let class = u16::from_be_bytes([response.content[0], response.content[1]]);
            if class == CLASS_ONU_G {
                found_get = true;
            }
            if class == CLASS_EXTENDED_VLAN {
                found_me171 = true;
            }
        }
        assert!(found_get);
        assert!(!found_me171); // no ME171 instance existed in the default MIB
    }

    #[test]
    fn me171_create_set_get_and_tpid_validation() {
        let mut mib = test_mib();
        // Create attributes are association type (1), associated pointer (7),
        // enhanced mode (9), zero padded to the baseline content size.
        let mut create_data = vec![0u8; 32];
        create_data[0] = 10; // VEIP association
        create_data[1..3].copy_from_slice(&1u16.to_be_bytes());
        create_data[3] = 0;
        let create = OmciMessage::create(CLASS_EXTENDED_VLAN, 12, 0x20, create_data);
        let response = mib.handle_request(&create).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        let entity = mib.entities.get(&(CLASS_EXTENDED_VLAN, 12));
        assert!(entity.is_some());

        // Set input TPID=0x88a8, output TPID=0x8100, downstream mode=1.
        let mut data = Vec::new();
        data.extend_from_slice(&0x88a8u16.to_be_bytes());
        data.extend_from_slice(&0x8100u16.to_be_bytes());
        data.push(1);
        let mask = mask_bit(3) | mask_bit(4) | mask_bit(5);
        let set = OmciMessage::set(CLASS_EXTENDED_VLAN, 12, 0x21, mask, &data);
        let response = mib.handle_request(&set).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));

        let get = OmciMessage::get(CLASS_EXTENDED_VLAN, 12, 0x22, mask);
        let response = mib.handle_request(&get).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        assert_eq!(&response.content[3..5], &0x88a8u16.to_be_bytes());
        assert_eq!(&response.content[5..7], &0x8100u16.to_be_bytes());
        assert_eq!(response.content[7], 1);

        // Invalid TPID must be rejected with a parameter-error result.
        let bad_set = OmciMessage::set(
            CLASS_EXTENDED_VLAN,
            12,
            0x23,
            mask_bit(3),
            &0x1234u16.to_be_bytes(),
        );
        let response = mib.handle_request(&bad_set).unwrap();
        assert_eq!(response.result(), Some(RESULT_PARAMETER_ERROR));
        assert_eq!(&response.content[1..3], &mask_bit(3).to_be_bytes());

        // A baseline Set carries the 16-byte table entry followed by zero
        // padding to the fixed 32-byte content length.  The parser must trim
        // that padding to a whole table row.
        let mut padded_rule = VlanRule::add_single_tag(100, 5, 0b110).unwrap().encode().to_vec();
        padded_rule.extend_from_slice(&[0u8; 14]);
        assert_eq!(padded_rule.len(), 30);
        let table_set = OmciMessage::set(
            CLASS_EXTENDED_VLAN,
            12,
            0x24,
            mask_bit(6),
            &padded_rule,
        );
        let response = mib.handle_request(&table_set).unwrap();
        assert_eq!(response.result(), Some(RESULT_SUCCESS));
        let stored = mib.entities.get(&(CLASS_EXTENDED_VLAN, 12)).unwrap();
        let restored = ExtendedVlan::from_entity(stored).unwrap();
        assert_eq!(restored.rules.len(), 1);
        assert_eq!(restored.rules[0].treatment_inner_vid, 100);
    }

    struct LoopbackTransport {
        server: MibDb,
        queue: VecDeque<Vec<u8>>,
    }

    impl OmciTransport for LoopbackTransport {
        fn send_pdu(&mut self, pdu: &[u8]) -> Result<(), Error> {
            let request = OmciMessage::decode(pdu)?;
            if let Some(response) = self.server.handle_request(&request) {
                self.queue.push_back(response.encode()?);
            }
            Ok(())
        }

        fn recv_pdu(&mut self, _timeout: Duration) -> Result<Option<Vec<u8>>, Error> {
            Ok(self.queue.pop_front())
        }

        fn local_mac(&self) -> [u8; 6] {
            [0x02, 0, 0, 0, 0, 1]
        }
    }

    #[test]
    fn ol_t_client_and_onu_server_roundtrip() {
        let transport = LoopbackTransport { server: test_mib(), queue: VecDeque::new() };
        let mut transport = transport;
        let mut client = OmciClient::new(&mut transport, false);
        let chunks = client.mib_upload().unwrap();
        assert!(!chunks.is_empty());
        assert!(chunks.iter().any(|chunk| chunk.class == CLASS_ONU_G));
        let data = client.get(CLASS_ONU_G, 0, mask_bit(1)).unwrap();
        assert_eq!(data, b"HWTC");
        client.create(CLASS_EXTENDED_VLAN, 3, {
            let mut data = vec![0u8; 32];
            data[0] = 10;
            data[1..3].copy_from_slice(&1u16.to_be_bytes());
            data
        }).unwrap();
        client.set(CLASS_EXTENDED_VLAN, 3, mask_bit(3) | mask_bit(4), &[
            0x88, 0xa8, 0x81, 0x00,
        ])
        .unwrap();
        let attrs = client.get(CLASS_EXTENDED_VLAN, 3, mask_bit(3) | mask_bit(4)).unwrap();
        assert_eq!(attrs, vec![0x88, 0xa8, 0x81, 0x00]);
        client.delete(CLASS_EXTENDED_VLAN, 3).unwrap();
        assert!(client.delete(CLASS_EXTENDED_VLAN, 3).is_err());
    }

    #[test]
    fn me171_rule_wire_example_is_accepted() {
        let mut vlan = ExtendedVlan::new(4, 10, 1);
        vlan.rules.push(VlanRule::add_single_tag(100, 5, 0b110).unwrap());
        vlan.validate().unwrap();
        let entity = vlan.to_entity().unwrap();
        let decoded = ExtendedVlan::from_entity(&entity).unwrap();
        assert_eq!(decoded.rules, vlan.rules);
    }

    #[test]
    fn carrier_extended_standard_mes_crud() {
        use crate::me::{
            CLASS_ENHANCED_SECURITY_CTRL, CLASS_GAL_ETHERNET_PROFILE,
            CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, CLASS_MULTICAST_OPS_PROFILE,
            CLASS_MULTICAST_SUBSCRIBER_CFG, CLASS_MULTICAST_SUBSCRIBER_MON,
            CLASS_ONU_DYNAMIC_POWER_MGMT,
        };
        let mut mib = test_mib();

        // ME 332 and ME 336 (Dynamic Power Mgmt) are auto-created by the ONU;
        // ME 52 is MAC Bridge Port PM, ME 79 is Filter Pre-Assign, ME 334 is Ext PM.
        assert!(mib.entities.contains_key(&(CLASS_ENHANCED_SECURITY_CTRL, 0)));
        assert!(mib.entities.contains_key(&(CLASS_ONU_DYNAMIC_POWER_MGMT, 0)));
        assert_eq!(CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, 79);
        assert_eq!(CLASS_ONU_DYNAMIC_POWER_MGMT, 336);
        let get332 = OmciMessage::get(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x30, mask_bit(12));
        let resp332 = mib.handle_request(&get332).unwrap();
        assert_eq!(resp332.result(), Some(RESULT_SUCCESS));
        assert_eq!(&resp332.content[3..5], &[0x00, 0x80]);

        let set336 = OmciMessage::set(CLASS_ONU_DYNAMIC_POWER_MGMT, 0, 0x31, mask_bit(2), &[1]);
        assert_eq!(mib.handle_request(&set336).unwrap().result(), Some(RESULT_SUCCESS));
        let get336 = OmciMessage::get(CLASS_ONU_DYNAMIC_POWER_MGMT, 0, 0x32, mask_bit(2));
        assert_eq!(mib.handle_request(&get336).unwrap().content[3], 1);

        // ME 79 MAC bridge port filter pre-assign table.
        let create79 = OmciMessage::create(CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, 5, 0x33, vec![0; 32]);
        assert_eq!(mib.handle_request(&create79).unwrap().result(), Some(RESULT_SUCCESS));
        let set79 = OmciMessage::set(CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, 5, 0x34, mask_bit(1) | mask_bit(10), &[1, 2]);
        assert_eq!(mib.handle_request(&set79).unwrap().result(), Some(RESULT_SUCCESS));
        let get79 = OmciMessage::get(CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, 5, 0x35, mask_bit(1) | mask_bit(10));
        let resp79 = mib.handle_request(&get79).unwrap();
        assert_eq!(resp79.result(), Some(RESULT_SUCCESS));
        assert_eq!(&resp79.content[3..5], &[1, 2]);
        assert_eq!(mib.handle_request(&OmciMessage::delete(CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN, 5, 0x36)).unwrap().result(), Some(RESULT_SUCCESS));

        // ME 52 (MAC Bridge Port PM) & ME 334 (Ethernet Frame Extended PM) & GET_CURRENT_DATA.
        let mut create52 = vec![0u8; 2];
        create52.copy_from_slice(&1u16.to_be_bytes());
        assert_eq!(
            mib.handle_request(&OmciMessage::create(crate::me::CLASS_MAC_BRIDGE_PORT_PM_HISTORY_DATA, 5, 0x33, create52).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        let mut get_cur52 = OmciMessage::get(crate::me::CLASS_MAC_BRIDGE_PORT_PM_HISTORY_DATA, 5, 0x34, mask_bit(3));
        get_cur52.action = MT_GET_CURRENT_DATA;
        let resp_cur52 = mib.handle_request(&get_cur52).unwrap();
        assert_eq!(resp_cur52.result(), Some(RESULT_SUCCESS));
        assert_eq!(&resp_cur52.content[3..7], &[0, 0, 0, 0]);
        assert_eq!(
            mib.handle_request(&OmciMessage::create(crate::me::CLASS_ETHERNET_FRAME_EXTENDED_PM, 6, 0x35, vec![0u8; 16]).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );

        // ME 272 GAL Ethernet Profile.
        let mut gal_create = vec![0u8; 32];
        gal_create[0..2].copy_from_slice(&1518u16.to_be_bytes());
        assert_eq!(mib.handle_request(&OmciMessage::create(CLASS_GAL_ETHERNET_PROFILE, 1, 0x37, gal_create)).unwrap().result(), Some(RESULT_SUCCESS));
        let resp272 = mib.handle_request(&OmciMessage::get(CLASS_GAL_ETHERNET_PROFILE, 1, 0x38, mask_bit(1))).unwrap();
        assert_eq!(&resp272.content[3..5], &1518u16.to_be_bytes());
        assert_eq!(mib.handle_request(&OmciMessage::delete(CLASS_GAL_ETHERNET_PROFILE, 1, 0x39)).unwrap().result(), Some(RESULT_SUCCESS));

        // ME 309 Multicast Operations Profile (SBC total = 23 bytes).
        let mut mop_create = vec![0u8; 32];
        mop_create[0] = 2; // IGMPv2
        mop_create[1] = 0; // snooping
        mop_create[2] = 1; // immediate leave
        assert_eq!(mib.handle_request(&OmciMessage::create(CLASS_MULTICAST_OPS_PROFILE, 10, 0x3a, mop_create)).unwrap().result(), Some(RESULT_SUCCESS));
        let resp309 = mib.handle_request(&OmciMessage::get(CLASS_MULTICAST_OPS_PROFILE, 10, 0x3b, mask_bit(1) | mask_bit(3))).unwrap();
        assert_eq!(&resp309.content[3..5], &[2, 1]);
        assert_eq!(mib.handle_request(&OmciMessage::set(CLASS_MULTICAST_OPS_PROFILE, 10, 0x3c, mask_bit(15), &[1])).unwrap().result(), Some(RESULT_SUCCESS));
        assert_eq!(mib.handle_request(&OmciMessage::delete(CLASS_MULTICAST_OPS_PROFILE, 10, 0x3d)).unwrap().result(), Some(RESULT_SUCCESS));

        // ME 310 Multicast Subscriber Config Info (SBC total = 10 bytes).
        let mut msc_create = vec![0u8; 32];
        msc_create[0] = 0; // ME type: MAC bridge port
        msc_create[1..3].copy_from_slice(&10u16.to_be_bytes());
        assert_eq!(mib.handle_request(&OmciMessage::create(CLASS_MULTICAST_SUBSCRIBER_CFG, 11, 0x3e, msc_create)).unwrap().result(), Some(RESULT_SUCCESS));
        let resp310 = mib.handle_request(&OmciMessage::get(CLASS_MULTICAST_SUBSCRIBER_CFG, 11, 0x3f, mask_bit(2))).unwrap();
        assert_eq!(&resp310.content[3..5], &10u16.to_be_bytes());
        assert_eq!(mib.handle_request(&OmciMessage::delete(CLASS_MULTICAST_SUBSCRIBER_CFG, 11, 0x40)).unwrap().result(), Some(RESULT_SUCCESS));

        // ME 311 Multicast Subscriber Monitor (SBC total = 1 byte).
        let mut msm_create = vec![0u8; 32];
        msm_create[0] = 1; // VEIP
        assert_eq!(mib.handle_request(&OmciMessage::create(CLASS_MULTICAST_SUBSCRIBER_MON, 12, 0x41, msm_create)).unwrap().result(), Some(RESULT_SUCCESS));
        let resp311 = mib.handle_request(&OmciMessage::get(CLASS_MULTICAST_SUBSCRIBER_MON, 12, 0x42, mask_bit(1))).unwrap();
        assert_eq!(resp311.content[3], 1);
        assert_eq!(mib.handle_request(&OmciMessage::delete(CLASS_MULTICAST_SUBSCRIBER_MON, 12, 0x43)).unwrap().result(), Some(RESULT_SUCCESS));
    }

    #[test]
    fn vendor_extended_mes_store_and_ack() {
        use crate::me::{CLASS_VENDOR_HW_65330, CLASS_VENDOR_HW_65346};
        let mut mib = test_mib();
        // Unregistered vendor-range MEs (e.g. 400, 65330, 65346, 65400) store-and-ack.
        for &class_id in &[
            400u16,
            CLASS_VENDOR_HW_65330,
            CLASS_VENDOR_HW_65346,
            65400u16,
        ] {
            let create = OmciMessage::create(class_id, 0x0101, 0x50, vec![0xaa; 32]);
            assert_eq!(mib.handle_request(&create).unwrap().result(), Some(RESULT_SUCCESS));
            assert_eq!(mib.handle_request(&create).unwrap().result(), Some(RESULT_INSTANCE_EXISTS));

            let set = OmciMessage::set(class_id, 0x0101, 0x51, mask_bit(1), &[0x12, 0x34]);
            assert_eq!(mib.handle_request(&set).unwrap().result(), Some(RESULT_SUCCESS));

            let get = OmciMessage::get(class_id, 0x0101, 0x52, mask_bit(1));
            let resp = mib.handle_request(&get).unwrap();
            assert_eq!(resp.result(), Some(RESULT_SUCCESS));
            assert_eq!(&resp.content[3..5], &[0x12, 0x34]);

            let get_unset = OmciMessage::get(class_id, 0x0101, 0x53, mask_bit(2));
            let resp_unset = mib.handle_request(&get_unset).unwrap();
            assert_eq!(resp_unset.result(), Some(RESULT_SUCCESS));
            assert_eq!(&resp_unset.content[1..3], &[0, 0]);

            let get_next = OmciMessage::get_next(class_id, 0x0101, 0x54, mask_bit(1), 0);
            assert_eq!(mib.handle_request(&get_next).unwrap().result(), Some(RESULT_SUCCESS));

            let del = OmciMessage::delete(class_id, 0x0101, 0x55);
            assert_eq!(mib.handle_request(&del).unwrap().result(), Some(RESULT_SUCCESS));
            assert_eq!(mib.handle_request(&del).unwrap().result(), Some(RESULT_UNKNOWN_INSTANCE));
        }

        // Structured Huawei ME 351 (OLT-created PM-like) & ME 350 (ONU-created singleton 0).
        assert_eq!(
            mib.handle_request(&OmciMessage::create(CLASS_VENDOR_CUC_EXT_351, 1, 0x59, vec![0, 1]).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        assert_eq!(
            mib.handle_request(&OmciMessage::get(CLASS_VENDOR_350, 0, 0x5a, mask_bit(1)))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );

        // Direct Set without Create still store-and-acks, and MIB reset clears store.
        let direct_set = OmciMessage::set(CLASS_VENDOR_HW_65330, 9, 0x56, mask_bit(3), &[0x55]);
        assert_eq!(mib.handle_request(&direct_set).unwrap().result(), Some(RESULT_SUCCESS));
        assert!(mib.vendor_store.contains_key(&(CLASS_VENDOR_HW_65330, 9)));
        assert_eq!(mib.handle_request(&OmciMessage::mib_reset(ONU_DATA_CLASS, 0, 0x57)).unwrap().result(), Some(RESULT_SUCCESS));
        assert!(mib.vendor_store.is_empty());

        // Non-vendor unknown class (e.g. 299) still returns UNKNOWN_ME.
        let unknown = OmciMessage::get(299, 0, 0x58, mask_bit(1));
        assert_eq!(mib.handle_request(&unknown).unwrap().result(), Some(RESULT_UNKNOWN_ME));
    }

    #[test]
    fn omcc_version_auth_mode_carrier_and_me332_psk() {
        let mut id = Identity::from_text(concat!(
            "vendor_id=AXON\n",
            "fsan=AXON10502603\n",
            "equipment_id=XG2010G-LAB\n",
            "hardware_version=HW-REV-2\n",
            "software_version=SW-2026.1\n",
            "carrier=ctc\n",
            "onu_type=1\n",
            "auth_mode=password\n",
            "loid=IGNORED_IN_PW_MODE\n",
            "loid_password=MYPW123\n",
            "omcc_version=0x88\n",
            "omci_psk=00112233445566778899aabbccddeeff\n",
        ))
        .unwrap();
        assert_eq!(id.effective_omcc_version(), 0x88);
        assert_eq!(id.effective_operator_id(), "CTC ");

        let mib = MibDb::new(id.clone(), &crate::vendor::GEMTEK_PROFILE, None);
        let onu = mib.entities.get(&(CLASS_ONU_G, 0)).unwrap();
        assert_eq!(onu.get_attr(1).unwrap(), b"AXON");
        assert_eq!(onu.get_attr(2).unwrap(), &fixed_ascii("HW-REV-2", 14));
        assert_eq!(onu.get_attr(10).unwrap(), &[0u8; 24]); // empty when auth_mode=password
        assert_eq!(onu.get_attr(11).unwrap(), &fixed_ascii("MYPW123", 12));

        // CTC LOID ME 0xfffa MUST be hidden in password mode (returns UNKNOWN_ME).
        let mut mib_mut = mib;
        assert!(!mib_mut.entities.contains_key(&(CLASS_CTC_LOID_AUTH, 0)));
        assert_eq!(
            mib_mut
                .handle_request(&OmciMessage::get(CLASS_CTC_LOID_AUTH, 0, 0x5f, mask_bit(1)))
                .unwrap()
                .result(),
            Some(RESULT_UNKNOWN_ME)
        );

        let onu2 = mib_mut.entities.get(&(CLASS_ONU2_G, 0)).unwrap();
        assert_eq!(onu2.get_attr(1).unwrap(), &fixed_ascii("XG2010G-LAB", 20));
        assert_eq!(onu2.get_attr(2).unwrap(), &[0x88]);
        assert_eq!(onu2.get_attr(3).unwrap(), &[0x00, 0x00]); // Vendor Product Code
        assert_eq!(onu2.get_attr(4).unwrap(), &[1]);
        assert_eq!(onu2.get_attr(5).unwrap(), &[1]);
        assert_eq!(onu2.get_attr(11).unwrap(), &[0x00, 0x7f]);

        let sw0 = mib_mut.entities.get(&(CLASS_SOFTWARE_IMAGE, 0)).unwrap();
        assert_eq!(sw0.get_attr(1).unwrap(), &fixed_ascii("SW-2026.1", 14));

        // Carrier CTC 0xFFF9 pre-seeded with operator_id "CTC " and onu_type = 1 (HGU).
        use crate::me::CLASS_VENDOR_HW_FFF9;
        let get_ctc = OmciMessage::get(CLASS_VENDOR_HW_FFF9, 0, 0x60, mask_bit(1) | mask_bit(3));
        let resp_ctc = mib_mut.handle_request(&get_ctc).unwrap();
        assert_eq!(resp_ctc.result(), Some(RESULT_SUCCESS));
        assert_eq!(&resp_ctc.content[3..7], b"CTC ");
        assert_eq!(resp_ctc.content[7], 1);

        // Full RFC 4493 AES-128-CMAC Class 332 mutual authentication handshake.
        let psk = id.omci_psk.unwrap();
        let olt_chal: [u8; 16] = std::array::from_fn(|i| i as u8);
        let onu_chal: [u8; 16] = std::array::from_fn(|i| (i + 16) as u8);
        mib_mut.test_onu_challenge = Some(onu_chal);
        let mut row = Vec::with_capacity(17);
        row.push(1);
        row.extend_from_slice(&olt_chal);
        assert_eq!(
            mib_mut
                .handle_request(&OmciMessage::set(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x61, mask_bit(2), &row).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        assert_eq!(
            mib_mut
                .handle_request(&OmciMessage::set(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x62, mask_bit(3), &[1]))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        // Verify ONU auth result (attr 6) matches G.988 RFC 4493 AES-CMAC.
        let want_onu_res = security::onu_authentication_result(&psk, 1, &olt_chal, &onu_chal);
        let esc = mib_mut.entities.get(&(CLASS_ENHANCED_SECURITY_CTRL, 0)).unwrap();
        assert_eq!(esc.get_attr(5).unwrap(), &onu_chal);
        assert_eq!(esc.get_attr(6).unwrap(), &want_onu_res);

        // OLT sends its auth result (attr 7) and sets OLT_result_status (attr 8) = 1.
        let serial = id.serial_number.unwrap();
        let olt_res = security::olt_authentication_result(&psk, 1, &onu_chal, &olt_chal, &serial);
        let mut olt_res_row = Vec::with_capacity(17);
        olt_res_row.push(1);
        olt_res_row.extend_from_slice(&olt_res);
        assert_eq!(
            mib_mut
                .handle_request(&OmciMessage::set(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x63, mask_bit(7), &olt_res_row).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        assert_eq!(
            mib_mut
                .handle_request(&OmciMessage::set(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x64, mask_bit(8), &[1]))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        let get_auth = OmciMessage::get(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x65, mask_bit(9));
        assert_eq!(
            mib_mut.handle_request(&get_auth).unwrap().content[3],
            security::AUTH_STATUS_SUCCESS
        );
        let get_msk_name = OmciMessage::get(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x66, mask_bit(10));
        let resp_msk_name = mib_mut.handle_request(&get_msk_name).unwrap();
        assert_eq!(
            &resp_msk_name.content[3..19],
            &security::master_session_key_name(&psk, &onu_chal, &olt_chal)
        );
        assert_eq!(
            mib_mut.take_pending_msk(),
            Some(security::master_session_key(&psk, &olt_chal, &onu_chal))
        );

        // disable_enhanced_security=1 omits ME 332 and returns UNKNOWN_ME.
        id.disable_enhanced_security = Some(true);
        let mut mib_no_sec = MibDb::new(id, &crate::vendor::GEMTEK_PROFILE, None);
        assert!(!mib_no_sec.entities.contains_key(&(CLASS_ENHANCED_SECURITY_CTRL, 0)));
        assert_eq!(
            mib_no_sec
                .handle_request(&OmciMessage::get(CLASS_ENHANCED_SECURITY_CTRL, 0, 0x67, mask_bit(12)))
                .unwrap()
                .result(),
            Some(RESULT_UNKNOWN_ME)
        );
        let onu2_no_sec = mib_no_sec.entities.get(&(CLASS_ONU2_G, 0)).unwrap();
        assert_eq!(onu2_no_sec.get_attr(4).unwrap(), &[0]);
        assert_eq!(onu2_no_sec.get_attr(5).unwrap(), &[0]);
    }

    #[test]
    fn olt_compat_extended_create_table_get_alcl_and_provisioning() {
        // 1. Baseline GET 25B cap + 4B table length + GET_NEXT pagination on ME 287.
        let mut mib = test_mib();
        let get_me287 = OmciMessage::get(CLASS_OMCI, 0, 0x70, mask_bit(1));
        let resp = mib.handle_request(&get_me287).unwrap();
        assert_eq!(resp.result(), Some(RESULT_SUCCESS));
        let tbl_len = u32::from_be_bytes([resp.content[3], resp.content[4], resp.content[5], resp.content[6]]) as usize;
        assert!(tbl_len >= 20 && tbl_len % 2 == 0);
        let page0 = mib.handle_request(&OmciMessage::get_next(CLASS_OMCI, 0, 0x71, mask_bit(1), 0)).unwrap();
        assert_eq!(page0.result(), Some(RESULT_SUCCESS));
        assert_eq!(page0.content.len() - 3, 29.min(tbl_len));
        // Short GET_NEXT (< 4B content) returns PARAMETER_ERROR instead of panicking.
        let bad_gn = OmciMessage::request(MT_GET_NEXT, 0x72, CLASS_OMCI, 0, vec![0x80, 0x00]).extended(true);
        assert_eq!(mib.handle_request(&bad_gn).unwrap().result(), Some(RESULT_PARAMETER_ERROR));

        // 2. Huawei 8-byte Extended CREATE on ME 280 (CIR + PIR only) and ME 268 without attr 10.
        let mut td_8b = Vec::new();
        td_8b.extend_from_slice(&1000u32.to_be_bytes());
        td_8b.extend_from_slice(&2000u32.to_be_bytes());
        assert_eq!(
            mib.handle_request(&OmciMessage::create(crate::me::CLASS_TRAFFIC_DESCRIPTOR, 1, 0x73, td_8b).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        // Set T-CONT 0 Alloc-ID = 1024 and create ME 268 (11B required SBC, omitting optional attrs 9 & 10).
        assert_eq!(
            mib.handle_request(&OmciMessage::set(CLASS_T_CONT, 0, 0x74, mask_bit(1), &1024u16.to_be_bytes()))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        let mut gem_11b = Vec::new();
        gem_11b.extend_from_slice(&256u16.to_be_bytes()); // Port-ID 256
        gem_11b.extend_from_slice(&0u16.to_be_bytes());   // T-CONT ptr 0
        gem_11b.push(3);                                  // bidirectional
        gem_11b.extend_from_slice(&0u16.to_be_bytes());   // TM ptr
        gem_11b.extend_from_slice(&1u16.to_be_bytes());   // US TD ptr
        gem_11b.extend_from_slice(&0u16.to_be_bytes());   // DS PQ ptr
        assert_eq!(
            mib.handle_request(&OmciMessage::create(CLASS_GEM_PORT_NETWORK_CTP, 1, 0x75, gem_11b).extended(true))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        // Single-GEM fallback resolves unicast path even without VLAN filter MEs.
        let (paths, _vlans) = mib.resolve_provisioning();
        assert_eq!(paths.len(), 1);
        assert_eq!(paths[0].alloc_id, 1024);
        assert_eq!(paths[0].gem_id, 256);
        assert_eq!(paths[0].outer_vid, 0);

        // 3. ALCL HGU layout exposes VEIP 0xff01, Circuit Pack 0xffff, ANI-G 0x8001 (SR=1).
        let mut alcl_id = test_identity();
        alcl_id.alcl_hgu = Some(true);
        let alcl_mib = MibDb::new(alcl_id, &crate::vendor::NOKIA_PROFILE, None);
        assert!(alcl_mib.entities.contains_key(&(CLASS_VEIP, 0xff01)));
        assert!(alcl_mib.entities.contains_key(&(CLASS_CIRCUIT_PACK, 0xffff)));
        assert_eq!(
            alcl_mib.entities[&(CLASS_ANI_G, ANI_G_INSTANCE)].get_attr(1).unwrap(),
            &[1]
        );

        // 4. CTC LOID auth status survives MIB Reset; redacted dump hides password.
        assert_eq!(
            mib.handle_request(&OmciMessage::set(CLASS_CTC_LOID_AUTH, 0, 0x76, mask_bit(4), &[1]))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        assert_eq!(
            mib.handle_request(&OmciMessage::mib_reset(ONU_DATA_CLASS, 0, 0x77))
                .unwrap()
                .result(),
            Some(RESULT_SUCCESS)
        );
        assert_eq!(
            mib.entities[&(CLASS_CTC_LOID_AUTH, 0)].get_attr(4).unwrap(),
            &[1]
        );
        let dump = mib.format_redacted_dump();
        assert!(!dump.contains("736563726574")); // "secret" in hex must be redacted
        assert!(dump.contains("<redacted"));
    }
}
