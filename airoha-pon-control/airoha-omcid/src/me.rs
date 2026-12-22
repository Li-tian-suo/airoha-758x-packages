// SPDX-License-Identifier: GPL-2.0-only
//! Managed entities and attribute dictionaries for G.988 OMCI.
//!
//! The definition tables below are a clean-room transcription of the
//! attribute numbers, widths, access and create ownership from ITU-T G.988
//! clauses 9.1..9.3 and 9.5.  Attribute values are kept as big-endian OMCI
//! octet strings; only netlink uses little-endian integers.

use std::collections::BTreeMap;

use crate::error::Error;
use crate::omci::{mask_bit, mask_contains};

pub const CLASS_ONU_DATA: u16 = 2;
pub const CLASS_CARDHOLDER: u16 = 5;
pub const CLASS_CIRCUIT_PACK: u16 = 6;
pub const CLASS_SOFTWARE_IMAGE: u16 = 7;
pub const CLASS_PPTP_ETHERNET_UNI: u16 = 11;
pub const CLASS_ETHERNET_PM_HISTORY_DATA: u16 = 24;
pub const CLASS_MAC_BRIDGE_SVC: u16 = 45;
pub const CLASS_MAC_BRIDGE_PORT_CFG: u16 = 47;
pub const CLASS_MAC_BRIDGE_PM_HISTORY_DATA: u16 = 51;
pub const CLASS_MAC_BRIDGE_PORT_PM_HISTORY_DATA: u16 = 52;
pub const CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN: u16 = 79;
pub const CLASS_VLAN_TAGGING_FILTER: u16 = 84;
pub const CLASS_ETHERNET_PM_HISTORY_DATA_2: u16 = 89;
pub const CLASS_DOT1P_MAPPER: u16 = 130;
pub const CLASS_OLT_G: u16 = 131;
pub const CLASS_ONU_POWER_SHEDDING: u16 = 133;
pub const CLASS_ONU_REMOTE_DEBUG: u16 = 134;
pub const CLASS_EXTENDED_VLAN: u16 = 171;
pub const CLASS_VENDOR_247: u16 = 247;
pub const CLASS_ONU_G: u16 = 256;
pub const CLASS_ONU2_G: u16 = 257;
pub const CLASS_T_CONT: u16 = 262;
pub const CLASS_ANI_G: u16 = 263;
pub const CLASS_UNI_G: u16 = 264;
pub const CLASS_GEM_IW_TP: u16 = 266;
pub const CLASS_GEM_PORT_PM_HISTORY_DATA: u16 = 267;
pub const CLASS_GEM_PORT_NETWORK_CTP: u16 = 268;
pub const CLASS_GAL_ETHERNET_PROFILE: u16 = 272;
pub const CLASS_THRESHOLD_DATA_1: u16 = 273;
pub const CLASS_THRESHOLD_DATA_2: u16 = 274;
pub const CLASS_GAL_ETHERNET_PM_HISTORY_DATA: u16 = 276;
pub const CLASS_PRIORITY_QUEUE: u16 = 277;
pub const CLASS_TRAFFIC_SCHEDULER: u16 = 278;
pub const CLASS_TRAFFIC_DESCRIPTOR: u16 = 280;
pub const CLASS_MULTICAST_GEM_IW: u16 = 281;
pub const CLASS_OMCI: u16 = 287;
pub const CLASS_ETHERNET_PM_HISTORY_DATA_3: u16 = 296;
pub const CLASS_MULTICAST_OPS_PROFILE: u16 = 309;
pub const CLASS_MULTICAST_SUBSCRIBER_CFG: u16 = 310;
pub const CLASS_MULTICAST_SUBSCRIBER_MON: u16 = 311;
pub const CLASS_FEC_PM_HISTORY_DATA: u16 = 312;
pub const CLASS_ETHERNET_FRAME_PM_DS: u16 = 321;
pub const CLASS_ETHERNET_FRAME_PM_US: u16 = 322;
pub const CLASS_VEIP: u16 = 329;
pub const CLASS_ENHANCED_SECURITY_CTRL: u16 = 332;
pub const CLASS_ETHERNET_FRAME_EXTENDED_PM: u16 = 334;
pub const CLASS_ONU_DYNAMIC_POWER_MGMT: u16 = 336;
pub const CLASS_GEM_PORT_NETWORK_CTP_PM: u16 = 341;

/* Carrier / vendor-extended ME class identifiers (Huawei / China Unicom / CTC). */
pub const CLASS_VENDOR_350: u16 = 350;
pub const CLASS_VENDOR_CUC_EXT_351: u16 = 351;
pub const CLASS_VENDOR_HW_65330: u16 = 65330;
pub const CLASS_VENDOR_HW_65346: u16 = 65346;
pub const CLASS_VENDOR_HW_FFB1: u16 = 0xffb1; // 65457 (CUC ONU capability)
pub const CLASS_VENDOR_HW_FFF9: u16 = 0xfff9; // 65529 (CTC ONU capability)
pub const CLASS_CTC_LOID_AUTH: u16 = 0xfffa;  // 65530 (CTC LOID authentication)

pub fn is_vendor_extended_class(class_id: u16) -> bool {
    (350..=499).contains(&class_id) || (class_id >= 65280 && class_id != CLASS_CTC_LOID_AUTH)
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Creator {
    Onu,
    Olt,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct AttrSpec {
    pub index: u8,
    pub name: &'static str,
    pub size: usize,
    pub writable: bool,
    pub set_by_create: bool,
    /// Optional trailing Set-by-Create attribute (may be omitted in Extended OMCI CREATE).
    pub optional_create: bool,
    /// Zero `size` means a variable-length table attribute (GET returns 4-byte length).
    pub variable: bool,
    /// Table and PM counter attributes are omitted from MIB upload (G.988 9.1.2).
    pub upload: bool,
    /// PM counter / runtime-only attribute readable via GET / GET_CURRENT_DATA.
    pub runtime_only: bool,
}

#[derive(Clone, Copy, Debug)]
pub struct MeSpec {
    pub class_id: u16,
    pub name: &'static str,
    pub mask: u16,
    pub creator: Creator,
    pub attrs: &'static [AttrSpec],
}

const fn attr(
    index: u8,
    name: &'static str,
    size: usize,
    writable: bool,
    set_by_create: bool,
    variable: bool,
    upload: bool,
) -> AttrSpec {
    AttrSpec {
        index,
        name,
        size,
        writable,
        set_by_create,
        optional_create: false,
        variable,
        upload,
        runtime_only: false,
    }
}

const fn opt_sbc(index: u8, name: &'static str, size: usize, writable: bool) -> AttrSpec {
    AttrSpec {
        index,
        name,
        size,
        writable,
        set_by_create: true,
        optional_create: true,
        variable: false,
        upload: true,
        runtime_only: false,
    }
}

const fn pm_ctr(index: u8, name: &'static str, size: usize) -> AttrSpec {
    AttrSpec {
        index,
        name,
        size,
        writable: false,
        set_by_create: false,
        optional_create: false,
        variable: false,
        upload: false,
        runtime_only: true,
    }
}

// ONU-G, class 256.
static ONU_G_ATTRS: &[AttrSpec] = &[
    attr(1, "Vendor ID", 4, false, false, false, true),
    attr(2, "Version", 14, false, false, false, true),
    attr(3, "Serial number", 8, false, false, false, true),
    attr(4, "Traffic management option", 1, false, false, false, true),
    attr(5, "Deprecated", 1, false, false, false, true),
    attr(6, "Battery backup", 1, true, false, false, true),
    attr(7, "Administrative state", 1, true, false, false, true),
    attr(8, "Operational state", 1, false, false, false, true),
    attr(9, "ONU survival time", 1, false, false, false, true),
    attr(10, "Logical ONU ID", 24, false, false, false, true),
    attr(11, "Logical password", 12, false, false, false, true),
    attr(12, "Credentials status", 1, true, false, false, true),
    attr(13, "Extended TC layer options", 2, false, false, false, true),
];

// ONU2-G, class 257.
static ONU2_G_ATTRS: &[AttrSpec] = &[
    attr(1, "Equipment ID", 20, false, false, false, true),
    attr(2, "OMCC version", 1, false, false, false, true),
    attr(3, "Vendor product code", 2, false, false, false, true),
    attr(4, "Security capability", 1, false, false, false, true),
    attr(5, "Security mode", 1, true, false, false, true),
    attr(6, "Total priority queue number", 2, false, false, false, true),
    attr(7, "Total traffic scheduler number", 1, false, false, false, true),
    attr(8, "Deprecated", 1, false, false, false, true),
    attr(9, "Total GEM port ID number", 2, false, false, false, true),
    attr(10, "Sysuptime", 4, false, false, false, true),
    attr(11, "Connectivity capability", 2, false, false, false, true),
    attr(12, "Current connectivity mode", 1, true, false, false, true),
    attr(13, "QoS configuration flexibility", 2, false, false, false, true),
    attr(14, "Priority queue scale factor", 2, true, false, false, true),
];

// ANI-G, class 263.
static ANI_G_ATTRS: &[AttrSpec] = &[
    attr(1, "SR indication", 1, false, false, false, true),
    attr(2, "Total T-CONT number", 2, false, false, false, true),
    attr(3, "GEM block length", 2, true, false, false, true),
    attr(4, "Piggyback DBA reporting", 1, false, false, false, true),
    attr(5, "Deprecated", 1, false, false, false, true),
    attr(6, "Signal fail threshold", 1, true, false, false, true),
    attr(7, "Signal degrade threshold", 1, true, false, false, true),
    attr(8, "ARC", 1, true, false, false, true),
    attr(9, "ARC interval", 1, true, false, false, true),
    attr(10, "Optical signal level", 2, false, false, false, true),
    attr(11, "Lower optical threshold", 1, true, false, false, true),
    attr(12, "Upper optical threshold", 1, true, false, false, true),
    attr(13, "ONU response time", 2, false, false, false, true),
    attr(14, "Transmit optical level", 2, false, false, false, true),
    attr(15, "Lower transmit power threshold", 1, true, false, false, true),
    attr(16, "Upper transmit power threshold", 1, true, false, false, true),
];

// T-CONT, class 262 (autonomously created by the ONU, set/get only).
static T_CONT_ATTRS: &[AttrSpec] = &[
    attr(1, "Alloc-ID", 2, true, false, false, true),
    attr(2, "Deprecated", 1, false, false, false, true),
    attr(3, "Policy", 1, true, false, false, true),
];

// GEM port network CTP, class 268 (created/deleted by the OLT).
static GEM_PORT_CTP_ATTRS: &[AttrSpec] = &[
    attr(1, "Port-ID", 2, true, true, false, true),
    attr(2, "T-CONT pointer", 2, true, true, false, true),
    attr(3, "Direction", 1, true, true, false, true),
    attr(4, "Traffic management pointer for upstream", 2, true, true, false, true),
    attr(5, "Traffic descriptor profile pointer for upstream", 2, true, true, false, true),
    attr(6, "UNI counter", 1, false, false, false, true),
    attr(7, "Priority queue pointer for downstream", 2, true, true, false, true),
    attr(8, "Encryption state", 1, false, false, false, true),
    opt_sbc(9, "Traffic descriptor profile pointer for downstream", 2, true),
    opt_sbc(10, "Encryption key ring", 1, true),
];

// Priority queue, class 277 (autonomously created by the ONU).
static PRIORITY_QUEUE_ATTRS: &[AttrSpec] = &[
    attr(1, "Queue configuration option", 1, false, false, false, true),
    attr(2, "Maximum queue size", 2, false, false, false, true),
    attr(3, "Allocated queue size", 2, true, false, false, true),
    attr(4, "Discard block counter reset interval", 2, true, false, false, true),
    attr(5, "Threshold value for discarded blocks", 2, true, false, false, true),
    attr(6, "Related port", 4, true, false, false, true),
    attr(7, "Traffic scheduler pointer", 2, true, false, false, true),
    attr(8, "Weight", 1, true, false, false, true),
    attr(9, "Back pressure operation", 2, true, false, false, true),
    attr(10, "Back pressure time", 4, true, false, false, true),
    attr(11, "Back pressure occur queue threshold", 2, true, false, false, true),
    attr(12, "Back pressure clear queue threshold", 2, true, false, false, true),
    attr(13, "Packet drop queue thresholds", 8, true, false, false, true),
    attr(14, "Packet drop max P", 2, true, false, false, true),
    attr(15, "Queue drop WQ", 1, true, false, false, true),
    attr(16, "Drop precedence colour marking", 1, true, false, false, true),
];

// Multicast GEM interworking TP, class 281 (created/deleted by the OLT).
static MULTICAST_GEM_ATTRS: &[AttrSpec] = &[
    attr(1, "GEM port network CTP connectivity pointer", 2, true, true, false, true),
    attr(2, "Interworking option", 1, true, true, false, true),
    attr(3, "Service profile pointer", 2, true, true, false, true),
    attr(4, "Not used 1", 2, true, true, false, true),
    attr(5, "PPTP counter", 1, false, false, false, true),
    attr(6, "Operational state", 1, false, false, false, true),
    attr(7, "GAL profile pointer", 2, true, true, false, true),
    opt_sbc(8, "Not used 2", 1, true),
    attr(9, "IPv4 multicast address table", 0, true, false, true, false),
    attr(10, "IPv6 multicast address table", 0, true, false, true, false),
];

// PPTP Ethernet UNI, class 11 (created by the ONU).
static PPTP_ETH_UNI_ATTRS: &[AttrSpec] = &[
    attr(1, "Expected type", 1, true, false, false, true),
    attr(2, "Sensed type", 1, false, false, false, true),
    attr(3, "Auto-detection configuration", 1, true, false, false, true),
    attr(4, "Ethernet loopback configuration", 1, true, false, false, true),
    attr(5, "Administrative state", 1, true, false, false, true),
    attr(6, "Operational state", 1, false, false, false, true),
    attr(7, "Configuration ind", 1, false, false, false, true),
    attr(8, "Max frame size", 2, true, false, false, true),
    attr(9, "DTE or DCE ind", 1, true, false, false, true),
    attr(10, "Pause time", 2, true, false, false, true),
    attr(11, "Bridged or IP ind", 1, true, false, false, true),
    attr(12, "ARC", 1, true, false, false, true),
    attr(13, "ARC interval", 1, true, false, false, true),
    attr(14, "PPPoE filter", 1, true, false, false, true),
    attr(15, "Power control", 1, true, false, false, true),
];

// Virtual Ethernet interface point, class 329 (created by the ONU).
static VEIP_ATTRS: &[AttrSpec] = &[
    attr(1, "Administrative state", 1, true, false, false, true),
    attr(2, "Operational state", 1, false, false, false, true),
    attr(3, "Interdomain name", 25, true, false, false, true),
    attr(4, "TCP/UDP pointer", 2, true, false, false, true),
    attr(5, "IANA assigned port", 2, false, false, false, true),
];

// Extended VLAN tagging operation configuration data, class 171.
static EXTENDED_VLAN_ATTRS: &[AttrSpec] = &[
    attr(1, "Association type", 1, true, true, false, true),
    attr(2, "Received frame VLAN tagging operation table max size", 2, false, false, false, true),
    attr(3, "Input TPID", 2, true, false, false, true),
    attr(4, "Output TPID", 2, true, false, false, true),
    attr(5, "Downstream mode", 1, true, false, false, true),
    attr(6, "Received frame VLAN tagging operation table", 0, true, false, true, false),
    attr(7, "Associated ME pointer", 2, true, true, false, true),
    attr(8, "DSCP to P-bit mapping", 24, true, false, false, true),
    opt_sbc(9, "Enhanced mode", 1, true),
    attr(10, "Enhanced classification and processing table", 0, true, false, true, false),
];

static ONU_G_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU_G,
    name: "ONU-G",
    mask: 0xfff8,
    creator: Creator::Onu,
    attrs: ONU_G_ATTRS,
};
static ONU2_G_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU2_G,
    name: "ONU2-G",
    mask: 0xfffc,
    creator: Creator::Onu,
    attrs: ONU2_G_ATTRS,
};
static ANI_G_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ANI_G,
    name: "ANI-G",
    mask: 0xffff,
    creator: Creator::Onu,
    attrs: ANI_G_ATTRS,
};
static T_CONT_SPEC: MeSpec = MeSpec {
    class_id: CLASS_T_CONT,
    name: "T-CONT",
    mask: 0xe000,
    creator: Creator::Onu,
    attrs: T_CONT_ATTRS,
};
static GEM_PORT_CTP_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GEM_PORT_NETWORK_CTP,
    name: "GEM port network CTP",
    mask: 0xffc0,
    creator: Creator::Olt,
    attrs: GEM_PORT_CTP_ATTRS,
};
static PRIORITY_QUEUE_SPEC: MeSpec = MeSpec {
    class_id: CLASS_PRIORITY_QUEUE,
    name: "Priority queue",
    mask: 0xffff,
    creator: Creator::Onu,
    attrs: PRIORITY_QUEUE_ATTRS,
};
static MULTICAST_GEM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MULTICAST_GEM_IW,
    name: "Multicast GEM interworking termination point",
    mask: 0xffc0,
    creator: Creator::Olt,
    attrs: MULTICAST_GEM_ATTRS,
};
static PPTP_ETH_UNI_SPEC: MeSpec = MeSpec {
    class_id: CLASS_PPTP_ETHERNET_UNI,
    name: "PPTP Ethernet UNI",
    mask: 0xfffe,
    creator: Creator::Onu,
    attrs: PPTP_ETH_UNI_ATTRS,
};
static VEIP_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VEIP,
    name: "Virtual Ethernet interface point (VEIP)",
    mask: 0xf800,
    creator: Creator::Onu,
    attrs: VEIP_ATTRS,
};
static EXTENDED_VLAN_SPEC: MeSpec = MeSpec {
    class_id: CLASS_EXTENDED_VLAN,
    name: "Extended VLAN tagging operation configuration data",
    mask: 0xffc0,
    creator: Creator::Olt,
    attrs: EXTENDED_VLAN_ATTRS,
};

static ONU_DATA_ATTRS: &[AttrSpec] = &[
    attr(1, "MIB data sync", 1, true, false, false, false),
];

static CIRCUIT_PACK_ATTRS: &[AttrSpec] = &[
    attr(1, "Type", 1, false, true, false, true),
    attr(2, "Number of ports", 1, false, false, false, true),
    attr(3, "Serial number", 8, false, false, false, true),
    attr(4, "Version", 14, false, false, false, true),
    attr(5, "Vendor ID", 4, false, false, false, true),
    attr(6, "Administrative state", 1, true, false, false, true),
    attr(7, "Operational state", 1, false, false, false, true),
    attr(8, "Bridged or IP ind", 1, true, false, false, true),
    attr(9, "Equipment ID", 20, false, false, false, true),
    attr(10, "Card configuration", 1, true, false, false, true),
    attr(11, "Total T-CONT buffer number", 1, false, false, false, true),
    attr(12, "Total priority queue number", 1, false, false, false, true),
    attr(13, "Total traffic scheduler number", 1, false, false, false, true),
    attr(14, "Power shed override", 4, true, false, false, true),
];

static SOFTWARE_IMAGE_ATTRS: &[AttrSpec] = &[
    attr(1, "Version", 14, false, false, false, true),
    attr(2, "Is committed", 1, false, false, false, true),
    attr(3, "Is active", 1, false, false, false, true),
    attr(4, "Is valid", 1, false, false, false, true),
    attr(5, "Product code", 25, false, false, false, true),
    attr(6, "Image hash", 16, false, false, false, true),
];

static MAC_BRIDGE_SVC_ATTRS: &[AttrSpec] = &[
    attr(1, "Spanning tree ind", 1, true, true, false, true),
    attr(2, "Learning ind", 1, true, true, false, true),
    attr(3, "Port bridging ind", 1, true, true, false, true),
    attr(4, "Priority", 2, true, true, false, true),
    attr(5, "Max age", 2, true, true, false, true),
    attr(6, "Hello time", 2, true, true, false, true),
    attr(7, "Forward delay", 2, true, true, false, true),
    attr(8, "Unknown MAC address discard", 1, true, true, false, true),
    opt_sbc(9, "MAC learning depth", 1, true),
    opt_sbc(10, "Dynamic filtering age time", 4, true),
];

static MAC_BRIDGE_PORT_CFG_ATTRS: &[AttrSpec] = &[
    attr(1, "Bridge ID pointer", 2, true, true, false, true),
    attr(2, "Port num", 1, true, true, false, true),
    attr(3, "TP type", 1, true, true, false, true),
    attr(4, "TP pointer", 2, true, true, false, true),
    attr(5, "Port priority", 2, true, true, false, true),
    attr(6, "Port path cost", 2, true, true, false, true),
    attr(7, "Port spanning tree ind", 1, true, true, false, true),
    opt_sbc(8, "Deprecated 1", 1, true),
    opt_sbc(9, "Deprecated 2", 1, true),
    attr(10, "Port MAC address", 6, false, false, false, true),
    attr(11, "Outbound TD pointer", 2, true, false, false, true),
    attr(12, "Inbound TD pointer", 2, true, false, false, true),
    opt_sbc(13, "MAC learning depth", 1, true),
];

// VLAN tagging filter data, class 84 (G.988 clause 9.3.11):
// Attr 1 is a fixed 24-byte array (up to 12 x 2-byte TCI entries).
static VLAN_TAGGING_FILTER_ATTRS: &[AttrSpec] = &[
    attr(1, "VLAN filter list", 24, true, true, false, true),
    attr(2, "Forward operation", 1, true, true, false, true),
    attr(3, "Number of entries", 1, true, true, false, true),
];

static DOT1P_MAPPER_ATTRS: &[AttrSpec] = &[
    attr(1, "TP pointer", 2, true, true, false, true),
    attr(2, "Interwork TP pointer priority 0", 2, true, true, false, true),
    attr(3, "Interwork TP pointer priority 1", 2, true, true, false, true),
    attr(4, "Interwork TP pointer priority 2", 2, true, true, false, true),
    attr(5, "Interwork TP pointer priority 3", 2, true, true, false, true),
    attr(6, "Interwork TP pointer priority 4", 2, true, true, false, true),
    attr(7, "Interwork TP pointer priority 5", 2, true, true, false, true),
    attr(8, "Interwork TP pointer priority 6", 2, true, true, false, true),
    attr(9, "Interwork TP pointer priority 7", 2, true, true, false, true),
    opt_sbc(10, "Unmarked frame option", 1, true),
    attr(11, "DSCP to P-bit mapping", 24, true, false, false, true),
    opt_sbc(12, "Default P-bit marking", 1, true),
    opt_sbc(13, "TP type", 1, true),
];

static ONU_REMOTE_DEBUG_ATTRS: &[AttrSpec] = &[
    attr(1, "Command format", 1, false, false, false, true),
    attr(2, "Command", 0, true, false, true, false),
    attr(3, "Reply table", 0, false, false, true, false),
];

static GEM_IW_TP_ATTRS: &[AttrSpec] = &[
    attr(1, "GEM port network CTP connectivity pointer", 2, true, true, false, true),
    attr(2, "Interworking option", 1, true, true, false, true),
    attr(3, "Service profile pointer", 2, true, true, false, true),
    attr(4, "Interworking termination point pointer", 2, true, true, false, true),
    attr(5, "PPTP counter", 1, false, false, false, true),
    attr(6, "Operational state", 1, false, false, false, true),
    opt_sbc(7, "GAL profile pointer", 2, true),
    attr(8, "GAL loopback configuration", 1, true, false, false, true),
];

// MAC bridge port filter pre-assign table, class 79 (G.988 clause 9.3.6).
static MAC_BRIDGE_PORT_FILTER_PREASSIGN_ATTRS: &[AttrSpec] = &[
    attr(1, "IPv4 multicast filtering", 1, true, false, false, true),
    attr(2, "IPv6 multicast filtering", 1, true, false, false, true),
    attr(3, "IPv4 broadcast filtering", 1, true, false, false, true),
    attr(4, "RARP filtering", 1, true, false, false, true),
    attr(5, "IPX filtering", 1, true, false, false, true),
    attr(6, "NetBEUI filtering", 1, true, false, false, true),
    attr(7, "AppleTalk filtering", 1, true, false, false, true),
    attr(8, "Bridge management information filtering", 1, true, false, false, true),
    attr(9, "ARP filtering", 1, true, false, false, true),
    attr(10, "PPPoE broadcast filtering", 1, true, false, false, true),
];

// GAL Ethernet profile, class 272 (G.988 clause 9.2.7).
static GAL_ETHERNET_PROFILE_ATTRS: &[AttrSpec] = &[
    attr(1, "Maximum GEM payload size", 2, true, true, false, true),
];

// Multicast operations profile, class 309 (G.988 clause 9.3.27).
static MULTICAST_OPS_PROFILE_ATTRS: &[AttrSpec] = &[
    attr(1, "IGMP version", 1, true, true, false, true),
    attr(2, "IGMP function", 1, true, true, false, true),
    attr(3, "Immediate leave", 1, true, true, false, true),
    attr(4, "Upstream IGMP TCI", 2, true, true, false, true),
    attr(5, "Upstream IGMP tag control", 1, true, true, false, true),
    attr(6, "Upstream IGMP rate", 4, true, true, false, true),
    attr(7, "Dynamic access control list table", 0, true, false, true, false),
    attr(8, "Static access control list table", 0, true, false, true, false),
    attr(9, "Lost groups list table", 0, false, false, true, false),
    opt_sbc(10, "Robustness", 1, true),
    opt_sbc(11, "Querier IP address", 4, true),
    opt_sbc(12, "Query interval", 4, true),
    opt_sbc(13, "Query max response time", 4, true),
    attr(14, "Last member query interval", 4, true, false, false, true),
    attr(15, "Unauthorized join request behaviour", 1, true, false, false, true),
    opt_sbc(16, "Downstream IGMP and multicast TCI", 3, true),
];

// Multicast subscriber config info, class 310 (G.988 clause 9.3.28).
static MULTICAST_SUBSCRIBER_CFG_ATTRS: &[AttrSpec] = &[
    attr(1, "ME type", 1, true, true, false, true),
    attr(2, "Multicast operations profile pointer", 2, true, true, false, true),
    attr(3, "Max simultaneous groups", 2, true, true, false, true),
    opt_sbc(4, "Max multicast bandwidth", 4, true),
    opt_sbc(5, "Bandwidth enforcement", 1, true),
    attr(6, "Multicast service package table", 0, true, false, true, false),
    attr(7, "Allowed preview groups table", 0, true, false, true, false),
];

// Multicast subscriber monitor, class 311 (G.988 clause 9.3.29).
static MULTICAST_SUBSCRIBER_MON_ATTRS: &[AttrSpec] = &[
    attr(1, "ME type", 1, true, true, false, true),
    attr(2, "Current multicast bandwidth", 4, false, false, false, true),
    attr(3, "Join messages counter", 4, false, false, false, true),
    attr(4, "Bandwidth exceeded counter", 4, false, false, false, true),
    attr(5, "Active group list table", 0, false, false, true, false),
];

// Enhanced security control, class 332 (G.988 clause 9.13.11).
static ENHANCED_SECURITY_CTRL_ATTRS: &[AttrSpec] = &[
    attr(1, "OLT crypto capabilities", 16, true, false, false, true),
    attr(2, "OLT random challenge table", 0, true, false, true, false),
    attr(3, "OLT challenge status", 1, true, false, false, true),
    attr(4, "ONU selected crypto capabilities", 1, false, false, false, true),
    attr(5, "ONU random challenge table", 0, false, false, true, false),
    attr(6, "ONU authentication result table", 0, false, false, true, false),
    attr(7, "OLT authentication result table", 0, true, false, true, false),
    attr(8, "OLT result status", 1, true, false, false, true),
    attr(9, "ONU authentication status", 1, false, false, false, true),
    attr(10, "Master session key name", 16, false, false, false, true),
    attr(11, "Broadcast key table", 0, true, false, true, false),
    attr(12, "Effective key length", 2, false, false, false, true),
];

// ONU dynamic power management control, class 336 (G.988 clause 9.1.14).
static ONU_DYNAMIC_POWER_MGMT_ATTRS: &[AttrSpec] = &[
    attr(1, "Power reduction management capability", 1, false, false, false, true),
    attr(2, "Power reduction management mode", 1, true, false, false, true),
    attr(3, "Itransinit", 2, false, false, false, true),
    attr(4, "Itxinit", 2, false, false, false, true),
    attr(5, "Maximum sleep interval", 4, true, false, false, true),
    attr(6, "Maximum receiver-off interval", 4, true, false, false, true),
    attr(7, "Minimum aware interval", 4, true, false, false, true),
    attr(8, "Minimum active held interval", 4, true, false, false, true),
    attr(9, "Maximum sleep interval extension", 8, true, false, false, true),
];

// Cardholder, class 5 (G.988 clause 9.1.5).
static CARDHOLDER_ATTRS: &[AttrSpec] = &[
    attr(1, "Actual plug-in unit type", 1, false, false, false, true),
    attr(2, "Expected plug-in unit type", 1, true, false, false, true),
    attr(3, "Expected port count", 1, true, false, false, true),
    attr(4, "Expected equipment ID", 20, true, false, false, true),
    attr(5, "Actual equipment ID", 20, false, false, false, true),
    attr(6, "Protection profile pointer", 1, false, false, false, true),
    attr(7, "Invoke protection switch", 1, true, false, false, true),
    attr(8, "ARC", 1, true, false, false, true),
    attr(9, "ARC interval", 1, true, false, false, true),
];

// OLT-G, class 131 (G.988 clause 9.12.2).
static OLT_G_ATTRS: &[AttrSpec] = &[
    attr(1, "OLT vendor ID", 4, true, false, false, true),
    attr(2, "Equipment ID", 20, true, false, false, true),
    attr(3, "Version", 14, true, false, false, true),
    attr(4, "Time of day information", 14, true, false, false, true),
];

// ONU power shedding, class 133 (G.988 clause 9.1.7).
static ONU_POWER_SHEDDING_ATTRS: &[AttrSpec] = &[
    attr(1, "Restore power timer reset interval", 2, true, false, false, true),
    attr(2, "Data class shedding interval", 2, true, false, false, true),
    attr(3, "Voice class shedding interval", 2, true, false, false, true),
    attr(4, "Video overlay class shedding interval", 2, true, false, false, true),
    attr(5, "LCT class shedding interval", 2, true, false, false, true),
    attr(6, "IP host class shedding interval", 2, true, false, false, true),
    attr(7, "ATM CES class shedding interval", 2, true, false, false, true),
    attr(8, "Frame CES class shedding interval", 2, true, false, false, true),
    attr(9, "SDSL class shedding interval", 2, true, false, false, true),
    attr(10, "DSL class shedding interval", 2, true, false, false, true),
    attr(11, "Shedding status", 2, false, false, false, true),
];

// UNI-G, class 264 (G.988 clause 9.12.1).
static UNI_G_ATTRS: &[AttrSpec] = &[
    attr(1, "Deprecated", 2, true, false, false, true),
    attr(2, "Administrative state", 1, true, false, false, true),
    attr(3, "Management capability", 1, false, false, false, true),
    attr(4, "Non-OMCI management identifier", 2, true, false, false, true),
    attr(5, "Relay agent options", 2, true, false, false, true),
];

// Threshold data 1 / 2, classes 273 / 274 (G.988 clauses 9.12.6 / 9.12.7).
static THRESHOLD_DATA_1_ATTRS: &[AttrSpec] = &[
    opt_sbc(1, "Threshold value 1", 4, true),
    opt_sbc(2, "Threshold value 2", 4, true),
    opt_sbc(3, "Threshold value 3", 4, true),
    opt_sbc(4, "Threshold value 4", 4, true),
    opt_sbc(5, "Threshold value 5", 4, true),
    opt_sbc(6, "Threshold value 6", 4, true),
    opt_sbc(7, "Threshold value 7", 4, true),
];

static THRESHOLD_DATA_2_ATTRS: &[AttrSpec] = &[
    opt_sbc(1, "Threshold value 8", 4, true),
    opt_sbc(2, "Threshold value 9", 4, true),
    opt_sbc(3, "Threshold value 10", 4, true),
    opt_sbc(4, "Threshold value 11", 4, true),
    opt_sbc(5, "Threshold value 12", 4, true),
    opt_sbc(6, "Threshold value 13", 4, true),
    opt_sbc(7, "Threshold value 14", 4, true),
];

// Traffic scheduler, class 278 (G.988 clause 9.2.11).
static TRAFFIC_SCHEDULER_ATTRS: &[AttrSpec] = &[
    attr(1, "T-CONT pointer", 2, true, false, false, true),
    attr(2, "Traffic scheduler pointer", 2, false, false, false, true),
    attr(3, "Policy", 1, true, false, false, true),
    attr(4, "Priority/weight", 1, true, false, false, true),
];

// Traffic descriptor, class 280 (G.988 clause 9.2.12).
// Huawei XG-PON OLTs send 8-byte Extended CREATE (CIR + PIR only).
static TRAFFIC_DESCRIPTOR_ATTRS: &[AttrSpec] = &[
    attr(1, "CIR", 4, true, true, false, true),
    attr(2, "PIR", 4, true, true, false, true),
    opt_sbc(3, "CBS", 4, true),
    opt_sbc(4, "PBS", 4, true),
    opt_sbc(5, "Colour mode", 1, true),
    opt_sbc(6, "Ingress colour marking", 1, true),
    opt_sbc(7, "Egress colour marking", 1, true),
    opt_sbc(8, "Meter type", 1, false),
];

// OMCI capability ME, class 287 (G.988 clause 9.12.11).
static OMCI_ATTRS: &[AttrSpec] = &[
    attr(1, "ME type table", 0, false, false, true, false),
    attr(2, "Message type table", 0, false, false, true, false),
];

// Generic PM History Data templates (G.988 clauses 9.2/9.3/9.5):
// Attr 1 = Interval end time (1B RO), Attr 2 = Threshold data 1/2 ID (2B RW SBC),
// remaining attrs = runtime_only PM counters (excluded from MIB upload, readable via GET/GET_CURRENT_DATA).
static ETHERNET_PM_1_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "FCS errors", 4),
    pm_ctr(4, "Excessive collision counter", 4),
    pm_ctr(5, "Late collision counter", 4),
    pm_ctr(6, "Frames too long", 4),
    pm_ctr(7, "Buffer overflows on receive", 4),
    pm_ctr(8, "Buffer overflows on transmit", 4),
    pm_ctr(9, "Single collision frame counter", 4),
    pm_ctr(10, "Multiple collisions frame counter", 4),
    pm_ctr(11, "SQE counter", 4),
    pm_ctr(12, "Deferred transmission counter", 4),
    pm_ctr(13, "Internal MAC transmit error counter", 4),
    pm_ctr(14, "Carrier sense error counter", 4),
    pm_ctr(15, "Alignment error counter", 4),
    pm_ctr(16, "Internal MAC receive error counter", 4),
];

static MAC_BRIDGE_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Bridge learning entry discard count", 4),
];

static MAC_BRIDGE_PORT_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Forwarded frame counter", 4),
    pm_ctr(4, "Delay exceeded discard counter", 4),
    pm_ctr(5, "MTU exceeded discard counter", 4),
    pm_ctr(6, "Received frame counter", 4),
    pm_ctr(7, "Received and discarded counter", 4),
];

static ETHERNET_PM_2_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "PPPoE filtered frame counter", 4),
];

static GEM_PORT_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Lost packets", 4),
    pm_ctr(4, "Misinserted packets", 4),
    pm_ctr(5, "Received packets", 5),
    pm_ctr(6, "Received blocks", 5),
    pm_ctr(7, "Transmitted blocks", 5),
    pm_ctr(8, "Impaired blocks", 4),
];

static GAL_ETH_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Discarded frames", 4),
];

static ETHERNET_PM_3_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Drop events", 4),
    pm_ctr(4, "Octets", 4),
    pm_ctr(5, "Packets", 4),
    pm_ctr(6, "Broadcast packets", 4),
    pm_ctr(7, "Multicast packets", 4),
    pm_ctr(8, "Undersize packets", 4),
    pm_ctr(9, "Fragments", 4),
    pm_ctr(10, "Jabbers", 4),
    pm_ctr(11, "Packets 64 octets", 4),
    pm_ctr(12, "Packets 65 to 127 octets", 4),
    pm_ctr(13, "Packets 128 to 255 octets", 4),
    pm_ctr(14, "Packets 256 to 511 octets", 4),
    pm_ctr(15, "Packets 512 to 1023 octets", 4),
    pm_ctr(16, "Packets 1024 to 1518 octets", 4),
];

static FEC_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Corrected bytes", 4),
    pm_ctr(4, "Corrected code words", 4),
    pm_ctr(5, "Uncorrectable code words", 4),
    pm_ctr(6, "Total code words", 4),
    pm_ctr(7, "FEC seconds", 2),
];

// Ethernet frame extended PM, class 334 (G.988 clause 9.3.32).
static ETHERNET_FRAME_EXT_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Control block", 16, true, true, false, true),
    pm_ctr(3, "Drop events", 4),
    pm_ctr(4, "Octets", 4),
    pm_ctr(5, "Frames", 4),
    pm_ctr(6, "Broadcast frames", 4),
    pm_ctr(7, "Multicast frames", 4),
    pm_ctr(8, "CRC errored frames", 4),
    pm_ctr(9, "Undersize frames", 4),
    pm_ctr(10, "Oversize frames", 4),
    pm_ctr(11, "Frames 64 octets", 4),
    pm_ctr(12, "Frames 65 to 127 octets", 4),
    pm_ctr(13, "Frames 128 to 255 octets", 4),
    pm_ctr(14, "Frames 256 to 511 octets", 4),
    pm_ctr(15, "Frames 512 to 1023 octets", 4),
    pm_ctr(16, "Frames 1024 to 1518 octets", 4),
];

// GEM port network CTP PM history data, class 341 (G.988 clause 9.2.13).
static GEM_PORT_CTP_PM_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    attr(2, "Threshold data 1/2 id", 2, true, true, false, true),
    pm_ctr(3, "Transmitted GEM frames", 4),
    pm_ctr(4, "Received GEM frames", 4),
    pm_ctr(5, "Received payload bytes", 8),
    pm_ctr(6, "Transmitted payload bytes", 8),
    pm_ctr(7, "Encryption key errors", 4),
];

// Vendor class 247 (generic OLT RW extension).
static VENDOR_247_ATTRS: &[AttrSpec] = &[
    opt_sbc(1, "Config 1", 4, true),
    opt_sbc(2, "Config 2", 4, true),
    attr(3, "Config 3", 4, true, false, false, true),
    attr(4, "Config 4", 4, true, false, false, true),
];

// Huawei vendor class 350 (ONT Image Mode singleton 0, NOT advertised in ME 287).
static VENDOR_350_ATTRS: &[AttrSpec] = &[
    attr(1, "Attr 1", 1, true, false, false, false),
    pm_ctr(2, "Attr 2", 1),
    attr(3, "Attr 3", 1, true, false, false, false),
    attr(4, "Attr 4", 1, true, false, false, false),
    pm_ctr(5, "Attr 5", 2),
    attr(6, "Attr 6", 4, true, false, false, false),
    pm_ctr(7, "Attr 7", 1),
    attr(8, "Attr 8", 4, true, false, false, false),
    attr(9, "Attr 9", 4, true, false, false, false),
    pm_ctr(10, "Attr 10", 2),
    pm_ctr(11, "Attr 11", 2),
    pm_ctr(12, "Attr 12", 1),
    pm_ctr(13, "Attr 13", 2),
    pm_ctr(14, "Attr 14", 4),
    attr(15, "Attr 15", 6, true, false, false, false),
    pm_ctr(16, "Attr 16", 1),
];

// Huawei vendor class 351 (PM-like OLT-created, NOT advertised in ME 287).
static VENDOR_351_ATTRS: &[AttrSpec] = &[
    attr(1, "Interval end time", 1, false, false, false, true),
    opt_sbc(2, "Threshold data 1/2 id", 2, true),
];

// Carrier ONU capability ME (0xfff9 CTC / 0xffb1 CUC, 4-attr shape).
static CARRIER_ONU_CAP_ATTRS: &[AttrSpec] = &[
    attr(1, "Operator ID", 4, false, false, false, true),
    attr(2, "CTC/CUC spec version", 1, false, false, false, true),
    attr(3, "ONU type", 1, false, false, false, true),
    attr(4, "ONU Tx power supply control", 1, false, false, false, true),
];

// CTC LOID authentication ME (0xfffa, conditionally populated only in LOID mode).
static CTC_LOID_AUTH_ATTRS: &[AttrSpec] = &[
    attr(1, "Operator ID", 4, false, false, false, true),
    attr(2, "LOID", 24, false, false, false, true),
    attr(3, "Password", 12, false, false, false, true),
    attr(4, "Auth status", 1, true, false, false, true),
];

static ONU_DATA_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU_DATA,
    name: "ONU data",
    mask: 0x8000,
    creator: Creator::Onu,
    attrs: ONU_DATA_ATTRS,
};
static CIRCUIT_PACK_SPEC: MeSpec = MeSpec {
    class_id: CLASS_CIRCUIT_PACK,
    name: "Circuit pack",
    mask: 0xfffc,
    creator: Creator::Onu,
    attrs: CIRCUIT_PACK_ATTRS,
};
static SOFTWARE_IMAGE_SPEC: MeSpec = MeSpec {
    class_id: CLASS_SOFTWARE_IMAGE,
    name: "Software image",
    mask: 0xfc00,
    creator: Creator::Onu,
    attrs: SOFTWARE_IMAGE_ATTRS,
};
static MAC_BRIDGE_SVC_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MAC_BRIDGE_SVC,
    name: "MAC bridge service profile",
    mask: 0xffc0,
    creator: Creator::Olt,
    attrs: MAC_BRIDGE_SVC_ATTRS,
};
static MAC_BRIDGE_PORT_CFG_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MAC_BRIDGE_PORT_CFG,
    name: "MAC bridge port configuration data",
    mask: 0xfff8,
    creator: Creator::Olt,
    attrs: MAC_BRIDGE_PORT_CFG_ATTRS,
};
static VLAN_TAGGING_FILTER_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VLAN_TAGGING_FILTER,
    name: "VLAN tagging filter data",
    mask: 0xe000,
    creator: Creator::Olt,
    attrs: VLAN_TAGGING_FILTER_ATTRS,
};
static DOT1P_MAPPER_SPEC: MeSpec = MeSpec {
    class_id: CLASS_DOT1P_MAPPER,
    name: "IEEE 802.1p mapper service profile",
    mask: 0xfff8,
    creator: Creator::Olt,
    attrs: DOT1P_MAPPER_ATTRS,
};
static ONU_REMOTE_DEBUG_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU_REMOTE_DEBUG,
    name: "ONU remote debug",
    mask: 0xe000,
    creator: Creator::Onu,
    attrs: ONU_REMOTE_DEBUG_ATTRS,
};
static GEM_IW_TP_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GEM_IW_TP,
    name: "GEM interworking termination point",
    mask: 0xff00,
    creator: Creator::Olt,
    attrs: GEM_IW_TP_ATTRS,
};
static MAC_BRIDGE_PORT_FILTER_PREASSIGN_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN,
    name: "MAC bridge port filter pre-assign table",
    mask: 0xffc0,
    creator: Creator::Olt,
    attrs: MAC_BRIDGE_PORT_FILTER_PREASSIGN_ATTRS,
};
static GAL_ETHERNET_PROFILE_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GAL_ETHERNET_PROFILE,
    name: "GAL Ethernet profile",
    mask: 0x8000,
    creator: Creator::Olt,
    attrs: GAL_ETHERNET_PROFILE_ATTRS,
};
static MULTICAST_OPS_PROFILE_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MULTICAST_OPS_PROFILE,
    name: "Multicast operations profile",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: MULTICAST_OPS_PROFILE_ATTRS,
};
static MULTICAST_SUBSCRIBER_CFG_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MULTICAST_SUBSCRIBER_CFG,
    name: "Multicast subscriber config info",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: MULTICAST_SUBSCRIBER_CFG_ATTRS,
};
static MULTICAST_SUBSCRIBER_MON_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MULTICAST_SUBSCRIBER_MON,
    name: "Multicast subscriber monitor",
    mask: 0xf800,
    creator: Creator::Olt,
    attrs: MULTICAST_SUBSCRIBER_MON_ATTRS,
};
static ENHANCED_SECURITY_CTRL_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ENHANCED_SECURITY_CTRL,
    name: "Enhanced security control",
    mask: 0xfff0,
    creator: Creator::Onu,
    attrs: ENHANCED_SECURITY_CTRL_ATTRS,
};
static ONU_DYNAMIC_POWER_MGMT_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU_DYNAMIC_POWER_MGMT,
    name: "ONU dynamic power management control",
    mask: 0xff80,
    creator: Creator::Onu,
    attrs: ONU_DYNAMIC_POWER_MGMT_ATTRS,
};
static CARDHOLDER_SPEC: MeSpec = MeSpec {
    class_id: CLASS_CARDHOLDER,
    name: "Cardholder",
    mask: 0xff80,
    creator: Creator::Onu,
    attrs: CARDHOLDER_ATTRS,
};
static ETHERNET_PM_1_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_PM_HISTORY_DATA,
    name: "Ethernet PM history data",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: ETHERNET_PM_1_ATTRS,
};
static MAC_BRIDGE_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MAC_BRIDGE_PM_HISTORY_DATA,
    name: "MAC bridge PM history data",
    mask: 0xe000,
    creator: Creator::Olt,
    attrs: MAC_BRIDGE_PM_ATTRS,
};
static MAC_BRIDGE_PORT_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_MAC_BRIDGE_PORT_PM_HISTORY_DATA,
    name: "MAC bridge port PM history data",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: MAC_BRIDGE_PORT_PM_ATTRS,
};
static ETHERNET_PM_2_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_PM_HISTORY_DATA_2,
    name: "Ethernet PM history data 2",
    mask: 0xe000,
    creator: Creator::Olt,
    attrs: ETHERNET_PM_2_ATTRS,
};
static OLT_G_SPEC: MeSpec = MeSpec {
    class_id: CLASS_OLT_G,
    name: "OLT-G",
    mask: 0xf000,
    creator: Creator::Onu,
    attrs: OLT_G_ATTRS,
};
static ONU_POWER_SHEDDING_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ONU_POWER_SHEDDING,
    name: "ONU power shedding",
    mask: 0xffe0,
    creator: Creator::Onu,
    attrs: ONU_POWER_SHEDDING_ATTRS,
};
static VENDOR_247_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VENDOR_247,
    name: "Vendor class 247",
    mask: 0xf000,
    creator: Creator::Olt,
    attrs: VENDOR_247_ATTRS,
};
static UNI_G_SPEC: MeSpec = MeSpec {
    class_id: CLASS_UNI_G,
    name: "UNI-G",
    mask: 0xf800,
    creator: Creator::Onu,
    attrs: UNI_G_ATTRS,
};
static GEM_PORT_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GEM_PORT_PM_HISTORY_DATA,
    name: "GEM port PM history data",
    mask: 0xff00,
    creator: Creator::Olt,
    attrs: GEM_PORT_PM_ATTRS,
};
static THRESHOLD_DATA_1_SPEC: MeSpec = MeSpec {
    class_id: CLASS_THRESHOLD_DATA_1,
    name: "Threshold data 1",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: THRESHOLD_DATA_1_ATTRS,
};
static THRESHOLD_DATA_2_SPEC: MeSpec = MeSpec {
    class_id: CLASS_THRESHOLD_DATA_2,
    name: "Threshold data 2",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: THRESHOLD_DATA_2_ATTRS,
};
static GAL_ETH_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GAL_ETHERNET_PM_HISTORY_DATA,
    name: "GAL Ethernet PM history data",
    mask: 0xe000,
    creator: Creator::Olt,
    attrs: GAL_ETH_PM_ATTRS,
};
static TRAFFIC_SCHEDULER_SPEC: MeSpec = MeSpec {
    class_id: CLASS_TRAFFIC_SCHEDULER,
    name: "Traffic scheduler",
    mask: 0xf000,
    creator: Creator::Onu,
    attrs: TRAFFIC_SCHEDULER_ATTRS,
};
static TRAFFIC_DESCRIPTOR_SPEC: MeSpec = MeSpec {
    class_id: CLASS_TRAFFIC_DESCRIPTOR,
    name: "Traffic descriptor",
    mask: 0xff00,
    creator: Creator::Olt,
    attrs: TRAFFIC_DESCRIPTOR_ATTRS,
};
static OMCI_SPEC: MeSpec = MeSpec {
    class_id: CLASS_OMCI,
    name: "OMCI",
    mask: 0xc000,
    creator: Creator::Onu,
    attrs: OMCI_ATTRS,
};
static ETHERNET_PM_3_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_PM_HISTORY_DATA_3,
    name: "Ethernet PM history data 3",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: ETHERNET_PM_3_ATTRS,
};
static FEC_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_FEC_PM_HISTORY_DATA,
    name: "FEC PM history data",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: FEC_PM_ATTRS,
};
static ETHERNET_FRAME_PM_DS_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_FRAME_PM_DS,
    name: "Ethernet frame PM history data downstream",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: ETHERNET_PM_3_ATTRS,
};
static ETHERNET_FRAME_PM_US_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_FRAME_PM_US,
    name: "Ethernet frame PM history data upstream",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: ETHERNET_PM_3_ATTRS,
};
static ETHERNET_FRAME_EXT_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_ETHERNET_FRAME_EXTENDED_PM,
    name: "Ethernet frame extended PM",
    mask: 0xffff,
    creator: Creator::Olt,
    attrs: ETHERNET_FRAME_EXT_PM_ATTRS,
};
static GEM_PORT_CTP_PM_SPEC: MeSpec = MeSpec {
    class_id: CLASS_GEM_PORT_NETWORK_CTP_PM,
    name: "GEM port network CTP PM history data",
    mask: 0xfe00,
    creator: Creator::Olt,
    attrs: GEM_PORT_CTP_PM_ATTRS,
};
static VENDOR_350_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VENDOR_350,
    name: "Vendor class 350",
    mask: 0xffff,
    creator: Creator::Onu,
    attrs: VENDOR_350_ATTRS,
};
static VENDOR_351_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VENDOR_CUC_EXT_351,
    name: "Vendor class 351",
    mask: 0xc000,
    creator: Creator::Olt,
    attrs: VENDOR_351_ATTRS,
};
static CUC_ONU_CAP_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VENDOR_HW_FFB1,
    name: "CUC ONU capability",
    mask: 0xf000,
    creator: Creator::Onu,
    attrs: CARRIER_ONU_CAP_ATTRS,
};
static CTC_ONU_CAP_SPEC: MeSpec = MeSpec {
    class_id: CLASS_VENDOR_HW_FFF9,
    name: "CTC ONU capability",
    mask: 0xf000,
    creator: Creator::Onu,
    attrs: CARRIER_ONU_CAP_ATTRS,
};
static CTC_LOID_AUTH_SPEC: MeSpec = MeSpec {
    class_id: CLASS_CTC_LOID_AUTH,
    name: "CTC LOID authentication",
    mask: 0xf000,
    creator: Creator::Onu,
    attrs: CTC_LOID_AUTH_ATTRS,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MeKind {
    OnuData,
    Cardholder,
    CircuitPack,
    SoftwareImage,
    EthernetPm1,
    MacBridgeSvc,
    MacBridgePortCfg,
    MacBridgePm,
    MacBridgePortPm,
    MacBridgePortFilterPreassign,
    VlanTaggingFilter,
    EthernetPm2,
    Dot1pMapper,
    OltG,
    OnuPowerShedding,
    OnuRemoteDebug,
    Vendor247,
    OnuG,
    Onu2G,
    AniG,
    UniG,
    TCont,
    GemIwTp,
    GemPortPm,
    GemPortNetworkCtp,
    GalEthernetProfile,
    ThresholdData1,
    ThresholdData2,
    GalEthernetPm,
    PriorityQueue,
    TrafficScheduler,
    TrafficDescriptor,
    MulticastGemIw,
    Omci,
    EthernetPm3,
    MulticastOpsProfile,
    MulticastSubscriberCfg,
    MulticastSubscriberMon,
    FecPm,
    EthernetFramePmDs,
    EthernetFramePmUs,
    PptpEthernetUni,
    Veip,
    EnhancedSecurityCtrl,
    EthernetFrameExtendedPm,
    OnuDynamicPowerMgmt,
    GemPortNetworkCtpPm,
    Vendor350,
    Vendor351,
    CucOnuCapability,
    CtcOnuCapability,
    CtcLoidAuth,
    ExtendedVlan,
}

impl MeKind {
    pub fn class_id(self) -> u16 {
        self.spec().class_id
    }

    pub fn name(self) -> &'static str {
        self.spec().name
    }

    pub fn spec(self) -> &'static MeSpec {
        match self {
            Self::OnuData => &ONU_DATA_SPEC,
            Self::Cardholder => &CARDHOLDER_SPEC,
            Self::CircuitPack => &CIRCUIT_PACK_SPEC,
            Self::SoftwareImage => &SOFTWARE_IMAGE_SPEC,
            Self::EthernetPm1 => &ETHERNET_PM_1_SPEC,
            Self::MacBridgeSvc => &MAC_BRIDGE_SVC_SPEC,
            Self::MacBridgePortCfg => &MAC_BRIDGE_PORT_CFG_SPEC,
            Self::MacBridgePm => &MAC_BRIDGE_PM_SPEC,
            Self::MacBridgePortPm => &MAC_BRIDGE_PORT_PM_SPEC,
            Self::MacBridgePortFilterPreassign => &MAC_BRIDGE_PORT_FILTER_PREASSIGN_SPEC,
            Self::VlanTaggingFilter => &VLAN_TAGGING_FILTER_SPEC,
            Self::EthernetPm2 => &ETHERNET_PM_2_SPEC,
            Self::Dot1pMapper => &DOT1P_MAPPER_SPEC,
            Self::OltG => &OLT_G_SPEC,
            Self::OnuPowerShedding => &ONU_POWER_SHEDDING_SPEC,
            Self::OnuRemoteDebug => &ONU_REMOTE_DEBUG_SPEC,
            Self::Vendor247 => &VENDOR_247_SPEC,
            Self::OnuG => &ONU_G_SPEC,
            Self::Onu2G => &ONU2_G_SPEC,
            Self::AniG => &ANI_G_SPEC,
            Self::UniG => &UNI_G_SPEC,
            Self::TCont => &T_CONT_SPEC,
            Self::GemIwTp => &GEM_IW_TP_SPEC,
            Self::GemPortPm => &GEM_PORT_PM_SPEC,
            Self::GemPortNetworkCtp => &GEM_PORT_CTP_SPEC,
            Self::GalEthernetProfile => &GAL_ETHERNET_PROFILE_SPEC,
            Self::ThresholdData1 => &THRESHOLD_DATA_1_SPEC,
            Self::ThresholdData2 => &THRESHOLD_DATA_2_SPEC,
            Self::GalEthernetPm => &GAL_ETH_PM_SPEC,
            Self::PriorityQueue => &PRIORITY_QUEUE_SPEC,
            Self::TrafficScheduler => &TRAFFIC_SCHEDULER_SPEC,
            Self::TrafficDescriptor => &TRAFFIC_DESCRIPTOR_SPEC,
            Self::MulticastGemIw => &MULTICAST_GEM_SPEC,
            Self::Omci => &OMCI_SPEC,
            Self::EthernetPm3 => &ETHERNET_PM_3_SPEC,
            Self::MulticastOpsProfile => &MULTICAST_OPS_PROFILE_SPEC,
            Self::MulticastSubscriberCfg => &MULTICAST_SUBSCRIBER_CFG_SPEC,
            Self::MulticastSubscriberMon => &MULTICAST_SUBSCRIBER_MON_SPEC,
            Self::FecPm => &FEC_PM_SPEC,
            Self::EthernetFramePmDs => &ETHERNET_FRAME_PM_DS_SPEC,
            Self::EthernetFramePmUs => &ETHERNET_FRAME_PM_US_SPEC,
            Self::PptpEthernetUni => &PPTP_ETH_UNI_SPEC,
            Self::Veip => &VEIP_SPEC,
            Self::EnhancedSecurityCtrl => &ENHANCED_SECURITY_CTRL_SPEC,
            Self::EthernetFrameExtendedPm => &ETHERNET_FRAME_EXT_PM_SPEC,
            Self::OnuDynamicPowerMgmt => &ONU_DYNAMIC_POWER_MGMT_SPEC,
            Self::GemPortNetworkCtpPm => &GEM_PORT_CTP_PM_SPEC,
            Self::Vendor350 => &VENDOR_350_SPEC,
            Self::Vendor351 => &VENDOR_351_SPEC,
            Self::CucOnuCapability => &CUC_ONU_CAP_SPEC,
            Self::CtcOnuCapability => &CTC_ONU_CAP_SPEC,
            Self::CtcLoidAuth => &CTC_LOID_AUTH_SPEC,
            Self::ExtendedVlan => &EXTENDED_VLAN_SPEC,
        }
    }
}

pub const ALL_ME_KINDS: &[MeKind] = &[
    MeKind::OnuData,
    MeKind::Cardholder,
    MeKind::CircuitPack,
    MeKind::SoftwareImage,
    MeKind::PptpEthernetUni,
    MeKind::EthernetPm1,
    MeKind::MacBridgeSvc,
    MeKind::MacBridgePortCfg,
    MeKind::MacBridgePm,
    MeKind::MacBridgePortPm,
    MeKind::MacBridgePortFilterPreassign,
    MeKind::VlanTaggingFilter,
    MeKind::EthernetPm2,
    MeKind::Dot1pMapper,
    MeKind::OltG,
    MeKind::OnuPowerShedding,
    MeKind::OnuRemoteDebug,
    MeKind::ExtendedVlan,
    MeKind::Vendor247,
    MeKind::OnuG,
    MeKind::Onu2G,
    MeKind::TCont,
    MeKind::AniG,
    MeKind::UniG,
    MeKind::GemIwTp,
    MeKind::GemPortPm,
    MeKind::GemPortNetworkCtp,
    MeKind::GalEthernetProfile,
    MeKind::ThresholdData1,
    MeKind::ThresholdData2,
    MeKind::GalEthernetPm,
    MeKind::PriorityQueue,
    MeKind::TrafficScheduler,
    MeKind::TrafficDescriptor,
    MeKind::MulticastGemIw,
    MeKind::Omci,
    MeKind::EthernetPm3,
    MeKind::MulticastOpsProfile,
    MeKind::MulticastSubscriberCfg,
    MeKind::MulticastSubscriberMon,
    MeKind::FecPm,
    MeKind::EthernetFramePmDs,
    MeKind::EthernetFramePmUs,
    MeKind::Veip,
    MeKind::EnhancedSecurityCtrl,
    MeKind::EthernetFrameExtendedPm,
    MeKind::OnuDynamicPowerMgmt,
    MeKind::GemPortNetworkCtpPm,
    MeKind::Vendor350,
    MeKind::Vendor351,
    MeKind::CucOnuCapability,
    MeKind::CtcOnuCapability,
    MeKind::CtcLoidAuth,
];

pub fn kind_for_class(class_id: u16) -> Option<MeKind> {
    match class_id {
        CLASS_ONU_DATA => Some(MeKind::OnuData),
        CLASS_CARDHOLDER => Some(MeKind::Cardholder),
        CLASS_CIRCUIT_PACK => Some(MeKind::CircuitPack),
        CLASS_SOFTWARE_IMAGE => Some(MeKind::SoftwareImage),
        CLASS_PPTP_ETHERNET_UNI => Some(MeKind::PptpEthernetUni),
        CLASS_ETHERNET_PM_HISTORY_DATA => Some(MeKind::EthernetPm1),
        CLASS_MAC_BRIDGE_SVC => Some(MeKind::MacBridgeSvc),
        CLASS_MAC_BRIDGE_PORT_CFG => Some(MeKind::MacBridgePortCfg),
        CLASS_MAC_BRIDGE_PM_HISTORY_DATA => Some(MeKind::MacBridgePm),
        CLASS_MAC_BRIDGE_PORT_PM_HISTORY_DATA => Some(MeKind::MacBridgePortPm),
        CLASS_MAC_BRIDGE_PORT_FILTER_PREASSIGN => Some(MeKind::MacBridgePortFilterPreassign),
        CLASS_VLAN_TAGGING_FILTER => Some(MeKind::VlanTaggingFilter),
        CLASS_ETHERNET_PM_HISTORY_DATA_2 => Some(MeKind::EthernetPm2),
        CLASS_DOT1P_MAPPER => Some(MeKind::Dot1pMapper),
        CLASS_OLT_G => Some(MeKind::OltG),
        CLASS_ONU_POWER_SHEDDING => Some(MeKind::OnuPowerShedding),
        CLASS_ONU_REMOTE_DEBUG => Some(MeKind::OnuRemoteDebug),
        CLASS_EXTENDED_VLAN => Some(MeKind::ExtendedVlan),
        CLASS_VENDOR_247 => Some(MeKind::Vendor247),
        CLASS_ONU_G => Some(MeKind::OnuG),
        CLASS_ONU2_G => Some(MeKind::Onu2G),
        CLASS_T_CONT => Some(MeKind::TCont),
        CLASS_ANI_G => Some(MeKind::AniG),
        CLASS_UNI_G => Some(MeKind::UniG),
        CLASS_GEM_IW_TP => Some(MeKind::GemIwTp),
        CLASS_GEM_PORT_PM_HISTORY_DATA => Some(MeKind::GemPortPm),
        CLASS_GEM_PORT_NETWORK_CTP => Some(MeKind::GemPortNetworkCtp),
        CLASS_GAL_ETHERNET_PROFILE => Some(MeKind::GalEthernetProfile),
        CLASS_THRESHOLD_DATA_1 => Some(MeKind::ThresholdData1),
        CLASS_THRESHOLD_DATA_2 => Some(MeKind::ThresholdData2),
        CLASS_GAL_ETHERNET_PM_HISTORY_DATA => Some(MeKind::GalEthernetPm),
        CLASS_PRIORITY_QUEUE => Some(MeKind::PriorityQueue),
        CLASS_TRAFFIC_SCHEDULER => Some(MeKind::TrafficScheduler),
        CLASS_TRAFFIC_DESCRIPTOR => Some(MeKind::TrafficDescriptor),
        CLASS_MULTICAST_GEM_IW => Some(MeKind::MulticastGemIw),
        CLASS_OMCI => Some(MeKind::Omci),
        CLASS_ETHERNET_PM_HISTORY_DATA_3 => Some(MeKind::EthernetPm3),
        CLASS_MULTICAST_OPS_PROFILE => Some(MeKind::MulticastOpsProfile),
        CLASS_MULTICAST_SUBSCRIBER_CFG => Some(MeKind::MulticastSubscriberCfg),
        CLASS_MULTICAST_SUBSCRIBER_MON => Some(MeKind::MulticastSubscriberMon),
        CLASS_FEC_PM_HISTORY_DATA => Some(MeKind::FecPm),
        CLASS_ETHERNET_FRAME_PM_DS => Some(MeKind::EthernetFramePmDs),
        CLASS_ETHERNET_FRAME_PM_US => Some(MeKind::EthernetFramePmUs),
        CLASS_VEIP => Some(MeKind::Veip),
        CLASS_ENHANCED_SECURITY_CTRL => Some(MeKind::EnhancedSecurityCtrl),
        CLASS_ETHERNET_FRAME_EXTENDED_PM => Some(MeKind::EthernetFrameExtendedPm),
        CLASS_ONU_DYNAMIC_POWER_MGMT => Some(MeKind::OnuDynamicPowerMgmt),
        CLASS_GEM_PORT_NETWORK_CTP_PM => Some(MeKind::GemPortNetworkCtpPm),
        CLASS_VENDOR_350 => Some(MeKind::Vendor350),
        CLASS_VENDOR_CUC_EXT_351 => Some(MeKind::Vendor351),
        CLASS_VENDOR_HW_FFB1 => Some(MeKind::CucOnuCapability),
        CLASS_VENDOR_HW_FFF9 => Some(MeKind::CtcOnuCapability),
        CLASS_CTC_LOID_AUTH => Some(MeKind::CtcLoidAuth),
        _ => None,
    }
}

pub fn spec_for_class(class_id: u16) -> Option<&'static MeSpec> {
    kind_for_class(class_id).map(MeKind::spec)
}

/// A concrete MIB instance: class/instance identify it, `attrs` maps the
/// G.988 attribute number (1..16) to its big-endian octet string.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ManagedEntity {
    pub class: u16,
    pub instance: u16,
    pub attrs: BTreeMap<u8, Vec<u8>>,
}

impl ManagedEntity {
    pub fn new(class: u16, instance: u16) -> Self {
        Self { class, instance, attrs: BTreeMap::new() }
    }

    pub fn set_attr(&mut self, index: u8, value: Vec<u8>) {
        self.attrs.insert(index, value);
    }

    pub fn get_attr(&self, index: u8) -> Option<&[u8]> {
        self.attrs.get(&index).map(Vec::as_slice)
    }

    pub fn spec(&self) -> Option<&'static MeSpec> {
        spec_for_class(self.class)
    }

    /// Encode all present attributes covered by `mask`.  Missing fixed-size
    /// attributes are returned as the zero value of their width; missing
    /// variable attributes are omitted from the returned mask.
    pub fn encode_mask(&self, mask: u16, fill_missing: bool) -> Result<(u16, Vec<u8>), Error> {
        let spec = self
            .spec()
            .ok_or_else(|| Error::Protocol(format!("unknown ME class {}", self.class)))?;
        let mut out = Vec::new();
        let mut used_mask = 0u16;
        for index in 1u8..=16 {
            if !mask_contains(mask, index) {
                continue;
            }
            let Some(attr_spec) = spec.attrs.iter().find(|attr| attr.index == index) else {
                return Err(Error::Protocol(format!(
                    "class {} has no attribute {index}",
                    self.class
                )));
            };
            if let Some(value) = self.attrs.get(&index) {
                if !attr_spec.variable && value.len() != attr_spec.size {
                    return Err(Error::Protocol(format!(
                        "class {} attribute {index} has {} bytes, expected {}",
                        self.class,
                        value.len(),
                        attr_spec.size
                    )));
                }
                out.extend_from_slice(value);
                used_mask |= mask_bit(index);
            } else if fill_missing && !attr_spec.variable {
                out.extend(std::iter::repeat(0u8).take(attr_spec.size));
                used_mask |= mask_bit(index);
            }
        }
        Ok((used_mask, out))
    }

    /// Encode attributes for an OMCI `GET` / `GET_CURRENT_DATA` response per
    /// ITU-T G.988 Clause 11.2.9:
    /// - Fixed scalar attributes (including `runtime_only` PM counters) emit
    ///   their fixed-width bytes (zero-filled if absent).
    /// - Variable/table attributes emit their **4-byte big-endian total byte
    ///   length** so the OLT subsequently paginates rows with `GET_NEXT`.
    /// Returns `(used_mask, failed_mask, payload, table_attrs_to_cache)`.
    pub fn encode_get_mask(
        &self,
        mask: u16,
    ) -> Result<(u16, u16, Vec<u8>, Vec<(u8, Vec<u8>)>), Error> {
        let spec = self
            .spec()
            .ok_or_else(|| Error::Protocol(format!("unknown ME class {}", self.class)))?;
        let mut out = Vec::new();
        let mut used_mask = 0u16;
        let mut failed_mask = 0u16;
        let mut tables = Vec::new();
        for index in 1u8..=16 {
            if !mask_contains(mask, index) {
                continue;
            }
            let Some(attr_spec) = spec.attrs.iter().find(|attr| attr.index == index) else {
                failed_mask |= mask_bit(index);
                continue;
            };
            if attr_spec.variable {
                let raw = self.attrs.get(&index).cloned().unwrap_or_default();
                let total_len = u32::try_from(raw.len()).unwrap_or(u32::MAX);
                out.extend_from_slice(&total_len.to_be_bytes());
                used_mask |= mask_bit(index);
                tables.push((index, raw));
            } else if let Some(value) = self.attrs.get(&index) {
                if value.len() != attr_spec.size {
                    failed_mask |= mask_bit(index);
                    continue;
                }
                out.extend_from_slice(value);
                used_mask |= mask_bit(index);
            } else {
                out.extend(std::iter::repeat(0u8).take(attr_spec.size));
                used_mask |= mask_bit(index);
            }
        }
        Ok((used_mask, failed_mask, out, tables))
    }

    pub fn present_mask(&self) -> u16 {
        let mut mask = 0u16;
        for index in self.attrs.keys() {
            mask |= mask_bit(*index);
        }
        mask
    }

}


fn variable_unit(class_id: u16, attr_index: u8) -> usize {
    match (class_id, attr_index) {
        (CLASS_EXTENDED_VLAN, 6) => 16,
        (CLASS_EXTENDED_VLAN, 10) => 28,
        (CLASS_MULTICAST_GEM_IW, 9) => 12,
        (CLASS_MULTICAST_GEM_IW, 10) => 24,
        (CLASS_OMCI, 1) => 2,
        (CLASS_OMCI, 2) => 1,
        (CLASS_MULTICAST_OPS_PROFILE, 7) => 24,
        (CLASS_MULTICAST_OPS_PROFILE, 8) => 24,
        (CLASS_MULTICAST_OPS_PROFILE, 9) => 10,
        (CLASS_MULTICAST_SUBSCRIBER_CFG, 6) => 20,
        (CLASS_MULTICAST_SUBSCRIBER_CFG, 7) => 22,
        (CLASS_MULTICAST_SUBSCRIBER_MON, 5) => 24,
        (CLASS_ENHANCED_SECURITY_CTRL, 2) => 17,
        (CLASS_ENHANCED_SECURITY_CTRL, 5) => 16,
        (CLASS_ENHANCED_SECURITY_CTRL, 6) => 16,
        (CLASS_ENHANCED_SECURITY_CTRL, 7) => 17,
        (CLASS_ENHANCED_SECURITY_CTRL, 11) => 18,
        _ => 1,
    }
}

impl MeSpec {
    /// Parse a Create content block for this ME class.  Required set-by-create
    /// attributes must be present; trailing optional set-by-create attributes
    /// omitted by Extended OMCI (e.g. Huawei 8B ME 280 or ME 268 without attr
    /// 10) receive zero-filled defaults instead of failing creation.
    pub fn parse_create(&self, data: &[u8]) -> Result<BTreeMap<u8, Vec<u8>>, Error> {
        let mut attrs = BTreeMap::new();
        let mut pos = 0usize;
        for spec in self.attrs.iter().filter(|attr| attr.set_by_create) {
            if spec.variable {
                if pos <= data.len() {
                    attrs.insert(spec.index, data[pos..].to_vec());
                    pos = data.len();
                } else if !spec.optional_create {
                    return Err(Error::Protocol("create contents truncated".into()));
                }
                continue;
            }
            if pos + spec.size > data.len() {
                if spec.optional_create {
                    attrs.insert(spec.index, vec![0u8; spec.size]);
                    continue;
                }
                return Err(Error::Protocol(format!(
                    "class {} create contents need attribute {} ({} bytes)",
                    self.class_id, spec.index, spec.size
                )));
            }
            attrs.insert(spec.index, data[pos..pos + spec.size].to_vec());
            pos += spec.size;
        }
        Ok(attrs)
    }

    /// Parse Set content (after the 2-byte attribute mask) according to the
    /// class attribute table.  Returns (attributes, execution_mask); a bit in
    /// execution_mask denotes a malformed or read-only attribute.
    ///
    /// Baseline messages are fixed 48-byte PDUs, so variable table attributes
    /// are followed by zero padding.  `extended` tells the parser whether the
    /// content length is exact; for baseline table attributes it trims the
    /// padded tail to the largest whole number of table entries.
    pub fn parse_set(
        &self,
        mask: u16,
        data: &[u8],
        extended: bool,
    ) -> Result<(BTreeMap<u8, Vec<u8>>, u16), Error> {
        let mut attrs = BTreeMap::new();
        let mut exec_mask = 0u16;
        let mut pos = 0usize;
        for index in 1u8..=16 {
            if !mask_contains(mask, index) {
                continue;
            }
            let Some(spec) = self.attrs.iter().find(|attr| attr.index == index) else {
                exec_mask |= mask_bit(index);
                continue;
            };
            if !spec.writable {
                exec_mask |= mask_bit(index);
                continue;
            }
            if spec.variable {
                let mut end = data.len();
                let unit = variable_unit(self.class_id, index);
                if !extended && unit > 1 {
                    let available = data.len().saturating_sub(pos);
                    let usable = (available / unit) * unit;
                    if usable == 0 {
                        exec_mask |= mask_bit(index);
                        break;
                    }
                    end = pos + usable;
                }
                attrs.insert(index, data[pos..end].to_vec());
                pos = end;
                continue;
            }
            if pos + spec.size > data.len() {
                exec_mask |= mask_bit(index);
                break;
            }
            attrs.insert(index, data[pos..pos + spec.size].to_vec());
            pos += spec.size;
        }
        if pos < data.len() && data[pos..].iter().any(|byte| *byte != 0) {
            return Err(Error::Protocol("set contents have non-zero trailing padding".into()));
        }
        Ok((attrs, exec_mask))
    }
}

impl ManagedEntity {
    pub fn parse_create_for(&self, data: &[u8]) -> Result<BTreeMap<u8, Vec<u8>>, Error> {
        let spec = self
            .spec()
            .ok_or_else(|| Error::Protocol(format!("unknown ME class {}", self.class)))?;
        spec.parse_create(data)
    }

    /// Split the entity's fixed-width attributes into MIB-upload-next chunks
    /// of at most 26 octets (baseline content is 32 bytes minus the 6-byte
    /// object identifier and attribute mask).
    pub fn upload_chunks(&self) -> Vec<(u16, u16, u16, Vec<u8>)> {
        let Some(spec) = self.spec() else {
            return Vec::new();
        };
        let mut chunks = Vec::new();
        let mut chunk_mask = 0u16;
        let mut chunk_data = Vec::new();
        for spec_attr in spec.attrs {
            if !spec_attr.upload {
                continue;
            }
            let Some(value) = self.attrs.get(&spec_attr.index) else {
                continue;
            };
            if value.len() > 26 {
                // Should not happen for fixed-width OMCI attributes; keep the
                // attribute whole rather than silently corrupting it.
                if !chunk_data.is_empty() {
                    chunks.push((self.class, self.instance, chunk_mask, std::mem::take(&mut chunk_data)));
                    chunk_mask = 0;
                }
                chunks.push((self.class, self.instance, mask_bit(spec_attr.index), value.clone()));
                continue;
            }
            if chunk_data.len() + value.len() > 26 {
                chunks.push((self.class, self.instance, chunk_mask, std::mem::take(&mut chunk_data)));
                chunk_mask = 0;
            }
            chunk_data.extend_from_slice(value);
            chunk_mask |= mask_bit(spec_attr.index);
        }
        if !chunk_data.is_empty() {
            chunks.push((self.class, self.instance, chunk_mask, chunk_data));
        }
        chunks
    }
}

// ----------------------------------------------------------------------
// G.988 class 171 -- Extended VLAN tagging operation configuration data
// ----------------------------------------------------------------------

pub const TPID_8021Q: u16 = 0x8100;
pub const TPID_8021AD: u16 = 0x88a8;
pub const TPID_QINQ_LEGACY: u16 = 0x9100;

pub fn valid_tpid(tpid: u16) -> bool {
    matches!(tpid, TPID_8021Q | TPID_8021AD | TPID_QINQ_LEGACY)
}

/// One 16-byte entry of the Received frame VLAN tagging operation table.
///
/// G.988 table 9.3.13-1 divides the 128-bit entry into four 32-bit words
/// (bits numbered 31..0, most significant first):
///
/// * word 0: filter outer priority(4), outer VID(13), outer TPID/DEI(3), pad(12)
/// * word 1: filter inner priority(4), inner VID(13), inner TPID/DEI(3),
///   extended criteria(8, formerly pad), filter Ethertype(4)
/// * word 2: treatment tags-to-remove(2), pad(10), treatment outer priority(4),
///   treatment outer VID(13), treatment outer TPID/DEI(3)
/// * word 3: treatment inner priority(4), inner VID(13), inner TPID/DEI(3), pad(12)
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct VlanRule {
    pub filter_outer_priority: u8,
    pub filter_outer_vid: u16,
    pub filter_outer_tpid_dei: u8,
    pub filter_inner_priority: u8,
    pub filter_inner_vid: u16,
    pub filter_inner_tpid_dei: u8,
    pub filter_ethertype: u8,
    pub filter_extended_criteria: u8,
    pub treatment_tags_to_remove: u8,
    pub treatment_outer_priority: u8,
    pub treatment_outer_vid: u16,
    pub treatment_outer_tpid_dei: u8,
    pub treatment_inner_priority: u8,
    pub treatment_inner_vid: u16,
    pub treatment_inner_tpid_dei: u8,
}

impl VlanRule {
    /// Normal forwarding rule with no filtering and no tag modification.
    /// The three argument values correspond to G.988's default zero-tag,
    /// single-tag and double-tag rules.
    pub fn default_rule(filter_inner_priority: u8, filter_outer_priority: u8, filter_inner_vid: u16) -> Self {
        Self {
            filter_outer_priority,
            filter_outer_vid: 4096,
            filter_outer_tpid_dei: 0,
            filter_inner_priority,
            filter_inner_vid,
            filter_inner_tpid_dei: 0,
            filter_ethertype: 0,
            filter_extended_criteria: 0,
            treatment_tags_to_remove: 0,
            treatment_outer_priority: 15,
            treatment_outer_vid: 0,
            treatment_outer_tpid_dei: 0,
            treatment_inner_priority: 15,
            treatment_inner_vid: 0,
            treatment_inner_tpid_dei: 0,
        }
    }

    pub fn default_untagged() -> Self {
        Self::default_rule(15, 15, 4096)
    }

    pub fn default_single_tagged() -> Self {
        Self::default_rule(14, 15, 4096)
    }

    pub fn default_double_tagged() -> Self {
        Self::default_rule(14, 14, 4096)
    }

    /// Add one tag to an untagged frame.  The per-G.988 convention uses the
    /// inner treatment fields for a single added tag; `tpid_code` selects
    /// 0b110 (output TPID, DEI=0) or 0b100 (fixed 0x8100).
    pub fn add_single_tag(vid: u16, pcp: u8, tpid_code: u8) -> Result<Self, Error> {
        if vid > 4094 || pcp > 7 || !matches!(tpid_code, 0b100 | 0b110) {
            return Err(Error::InvalidInput("invalid single-tag add parameters".into()));
        }
        let mut rule = Self::default_untagged();
        rule.treatment_inner_priority = pcp;
        rule.treatment_inner_vid = vid;
        rule.treatment_inner_tpid_dei = tpid_code;
        Ok(rule)
    }

    /// Remove one VLAN tag.  Matches any single-tagged upstream frame.
    pub fn strip_single_tag() -> Self {
        let mut rule = Self::default_untagged();
        rule.filter_inner_priority = 8;
        rule.filter_inner_vid = 4096;
        rule.treatment_tags_to_remove = 1;
        rule
    }

    /// Replace the tag on a single-tagged frame (remove one, then add the
    /// inner treatment tag).
    pub fn translate_single_tag(
        input_vid: u16,
        output_vid: u16,
        output_pcp: u8,
        tpid_code: u8,
    ) -> Result<Self, Error> {
        if input_vid > 4094 || output_vid > 4094 || output_pcp > 7 || !matches!(tpid_code, 0b100 | 0b110) {
            return Err(Error::InvalidInput("invalid VLAN translation parameters".into()));
        }
        let mut rule = Self::default_single_tagged();
        rule.filter_inner_priority = 8;
        rule.filter_inner_vid = input_vid;
        rule.filter_inner_tpid_dei = 0;
        rule.treatment_tags_to_remove = 1;
        rule.treatment_inner_priority = output_pcp;
        rule.treatment_inner_vid = output_vid;
        rule.treatment_inner_tpid_dei = tpid_code;
        Ok(rule)
    }

    pub fn encode(&self) -> [u8; 16] {
        let w0 = ((self.filter_outer_priority as u32 & 0x0f) << 28)
            | ((self.filter_outer_vid as u32 & 0x1fff) << 15)
            | ((self.filter_outer_tpid_dei as u32 & 0x07) << 12);
        let w1 = ((self.filter_inner_priority as u32 & 0x0f) << 28)
            | ((self.filter_inner_vid as u32 & 0x1fff) << 15)
            | ((self.filter_inner_tpid_dei as u32 & 0x07) << 12)
            | ((self.filter_extended_criteria as u32 & 0xff) << 4)
            | (self.filter_ethertype as u32 & 0x0f);
        let w2 = ((self.treatment_tags_to_remove as u32 & 0x03) << 30)
            | ((self.treatment_outer_priority as u32 & 0x0f) << 16)
            | ((self.treatment_outer_vid as u32 & 0x1fff) << 3)
            | (self.treatment_outer_tpid_dei as u32 & 0x07);
        // Word 3 has 12 reserved bits in the most-significant positions,
        // followed by inner priority (4), inner VID (13) and inner TPID/DEI (3).
        let w3 = ((self.treatment_inner_priority as u32 & 0x0f) << 16)
            | ((self.treatment_inner_vid as u32 & 0x1fff) << 3)
            | (self.treatment_inner_tpid_dei as u32 & 0x07);
        let mut out = [0u8; 16];
        out[0..4].copy_from_slice(&w0.to_be_bytes());
        out[4..8].copy_from_slice(&w1.to_be_bytes());
        out[8..12].copy_from_slice(&w2.to_be_bytes());
        out[12..16].copy_from_slice(&w3.to_be_bytes());
        out
    }

    pub fn decode(bytes: &[u8]) -> Result<Self, Error> {
        if bytes.len() != 16 {
            return Err(Error::Protocol(format!("VLAN rule must be 16 bytes, got {}", bytes.len())));
        }
        let w0 = u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
        let w1 = u32::from_be_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]);
        let w2 = u32::from_be_bytes([bytes[8], bytes[9], bytes[10], bytes[11]]);
        let w3 = u32::from_be_bytes([bytes[12], bytes[13], bytes[14], bytes[15]]);
        Ok(Self {
            filter_outer_priority: ((w0 >> 28) & 0x0f) as u8,
            filter_outer_vid: ((w0 >> 15) & 0x1fff) as u16,
            filter_outer_tpid_dei: ((w0 >> 12) & 0x07) as u8,
            filter_inner_priority: ((w1 >> 28) & 0x0f) as u8,
            filter_inner_vid: ((w1 >> 15) & 0x1fff) as u16,
            filter_inner_tpid_dei: ((w1 >> 12) & 0x07) as u8,
            filter_extended_criteria: ((w1 >> 4) & 0xff) as u8,
            filter_ethertype: (w1 & 0x0f) as u8,
            treatment_tags_to_remove: ((w2 >> 30) & 0x03) as u8,
            treatment_outer_priority: ((w2 >> 16) & 0x0f) as u8,
            treatment_outer_vid: ((w2 >> 3) & 0x1fff) as u16,
            treatment_outer_tpid_dei: (w2 & 0x07) as u8,
            treatment_inner_priority: ((w3 >> 16) & 0x0f) as u8,
            treatment_inner_vid: ((w3 >> 3) & 0x1fff) as u16,
            treatment_inner_tpid_dei: (w3 & 0x07) as u8,
        })
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ExtendedVlan {
    pub instance: u16,
    pub association_type: u8,
    pub max_table_size: u16,
    pub input_tpid: u16,
    pub output_tpid: u16,
    pub downstream_mode: u8,
    pub rules: Vec<VlanRule>,
    pub associated_me_pointer: u16,
    pub dscp_to_pbit_mapping: [u8; 24],
    pub enhanced_mode: u8,
}

impl ExtendedVlan {
    pub fn new(instance: u16, association_type: u8, associated_me_pointer: u16) -> Self {
        Self {
            instance,
            association_type,
            max_table_size: 16,
            input_tpid: TPID_8021AD,
            output_tpid: TPID_8021AD,
            downstream_mode: 0,
            rules: vec![
                VlanRule::default_untagged(),
                VlanRule::default_single_tagged(),
                VlanRule::default_double_tagged(),
            ],
            associated_me_pointer,
            dscp_to_pbit_mapping: [0u8; 24],
            enhanced_mode: 0,
        }
    }

    pub fn validate(&self) -> Result<(), Error> {
        if !valid_tpid(self.input_tpid) || !valid_tpid(self.output_tpid) {
            return Err(Error::InvalidInput(format!(
                "unsupported TPID input=0x{:04x} output=0x{:04x}",
                self.input_tpid, self.output_tpid
            )));
        }
        if self.association_type > 10 {
            return Err(Error::InvalidInput(format!(
                "association type {} outside 0..10",
                self.association_type
            )));
        }
        if self.downstream_mode > 8 {
            return Err(Error::InvalidInput(format!(
                "downstream mode {} outside 0..8",
                self.downstream_mode
            )));
        }
        if self.rules.len() > self.max_table_size as usize || self.rules.len() > 0xffff {
            return Err(Error::InvalidInput(format!(
                "{} VLAN rules exceed max table size {}",
                self.rules.len(),
                self.max_table_size
            )));
        }
        if self.association_type == 10 && self.associated_me_pointer == 0 {
            return Err(Error::InvalidInput("VEIP association requires a non-null ME pointer".into()));
        }
        Ok(())
    }

    pub fn encode_table(&self) -> Vec<u8> {
        let mut out = Vec::with_capacity(self.rules.len() * 16);
        for rule in &self.rules {
            out.extend_from_slice(&rule.encode());
        }
        out
    }

    pub fn decode_table(data: &[u8]) -> Result<Vec<VlanRule>, Error> {
        if data.len() % 16 != 0 {
            return Err(Error::Protocol(format!(
                "VLAN tagging operation table length {} is not a multiple of 16",
                data.len()
            )));
        }
        let mut rules = Vec::with_capacity(data.len() / 16);
        for chunk in data.chunks_exact(16) {
            rules.push(VlanRule::decode(chunk)?);
        }
        Ok(rules)
    }

    /// Convert to the MIB representation.  Attribute 2 is the max table size,
    /// attributes 3/4 are the input/output TPIDs and attribute 6 is the table.
    pub fn to_entity(&self) -> Result<ManagedEntity, Error> {
        self.validate()?;
        let mut entity = ManagedEntity::new(CLASS_EXTENDED_VLAN, self.instance);
        entity.set_attr(1, vec![self.association_type]);
        entity.set_attr(2, self.max_table_size.to_be_bytes().to_vec());
        entity.set_attr(3, self.input_tpid.to_be_bytes().to_vec());
        entity.set_attr(4, self.output_tpid.to_be_bytes().to_vec());
        entity.set_attr(5, vec![self.downstream_mode]);
        entity.set_attr(6, self.encode_table());
        entity.set_attr(7, self.associated_me_pointer.to_be_bytes().to_vec());
        entity.set_attr(8, self.dscp_to_pbit_mapping.to_vec());
        entity.set_attr(9, vec![self.enhanced_mode]);
        Ok(entity)
    }

    pub fn from_entity(entity: &ManagedEntity) -> Result<Self, Error> {
        if entity.class != CLASS_EXTENDED_VLAN {
            return Err(Error::Protocol(format!(
                "ME class {} is not extended VLAN class {CLASS_EXTENDED_VLAN}",
                entity.class
            )));
        }
        let read_u16 = |index: u8, default: u16| -> Result<u16, Error> {
            match entity.attrs.get(&index) {
                Some(value) if value.len() == 2 => Ok(u16::from_be_bytes([value[0], value[1]])),
                Some(_) => Err(Error::Protocol(format!("ME171 attribute {index} is not 2 bytes"))),
                None => Ok(default),
            }
        };
        let read_u8 = |index: u8, default: u8| -> Result<u8, Error> {
            match entity.attrs.get(&index) {
                Some(value) if value.len() == 1 => Ok(value[0]),
                Some(_) => Err(Error::Protocol(format!("ME171 attribute {index} is not 1 byte"))),
                None => Ok(default),
            }
        };
        let rules = match entity.attrs.get(&6) {
            Some(value) => Self::decode_table(value)?,
            None => Vec::new(),
        };
        let mapping = match entity.attrs.get(&8) {
            Some(value) if value.len() == 24 => {
                let mut out = [0u8; 24];
                out.copy_from_slice(value);
                out
            }
            Some(_) => return Err(Error::Protocol("ME171 DSCP mapping must be 24 bytes".into())),
            None => [0u8; 24],
        };
        let vlan = Self {
            instance: entity.instance,
            association_type: read_u8(1, 0)?,
            max_table_size: read_u16(2, 16)?,
            input_tpid: read_u16(3, TPID_8021AD)?,
            output_tpid: read_u16(4, TPID_8021AD)?,
            downstream_mode: read_u8(5, 0)?,
            rules,
            associated_me_pointer: read_u16(7, 0)?,
            dscp_to_pbit_mapping: mapping,
            enhanced_mode: read_u8(9, 0)?,
        };
        vlan.validate()?;
        Ok(vlan)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn me171_tpid_and_default_rules() {
        let vlan = ExtendedVlan::new(1, 10, 0x0100);
        assert!(vlan.validate().is_ok());
        assert_eq!(vlan.input_tpid, 0x88a8);
        assert_eq!(vlan.output_tpid, 0x88a8);
        let default = VlanRule::default_untagged();
        assert_eq!(default.filter_outer_priority, 15);
        assert_eq!(default.filter_inner_priority, 15);
        assert_eq!(default.filter_outer_vid, 4096);
        assert_eq!(default.filter_inner_vid, 4096);
        assert_eq!(default.treatment_tags_to_remove, 0);
        assert_eq!(default.treatment_outer_priority, 15);
        assert_eq!(default.treatment_inner_priority, 15);
        // Word encoding: f8000000 f8000000 000f0000 000f0000.
        assert_eq!(
            default.encode(),
            [0xf8, 0x00, 0x00, 0x00, 0xf8, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00]
        );
        assert_eq!(VlanRule::decode(&default.encode()).unwrap(), default);
        // Public example of a single-tag treatment table entry (tag 10 with
        // priority 0, outer tag not added): decodes the low-word layout.
        let example = VlanRule::decode(&[
            0xf8, 0x00, 0x00, 0x00, 0xf8, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x80, 0x00,
            0x00, 0x00, 0x00, 0x50,
        ])
        .unwrap();
        assert_eq!(example.treatment_inner_priority, 0);
        assert_eq!(example.treatment_inner_vid, 10);
        assert_eq!(example.treatment_inner_tpid_dei, 0);
        assert_eq!(example.treatment_outer_priority, 15);
        let mut bad = vlan.clone();
        bad.input_tpid = 0x1234;
        assert!(bad.validate().is_err());
        let mut bad_assoc = vlan;
        bad_assoc.associated_me_pointer = 0;
        assert!(bad_assoc.validate().is_err());
    }

    #[test]
    fn me171_tag_add_strip_translate_roundtrip() {
        let add = VlanRule::add_single_tag(100, 5, 0b110).unwrap();
        assert_eq!(add.filter_outer_priority, 15);
        assert_eq!(add.filter_inner_priority, 15);
        assert_eq!(add.treatment_inner_priority, 5);
        assert_eq!(add.treatment_inner_vid, 100);
        assert_eq!(add.treatment_inner_tpid_dei, 0b110);
        assert_eq!(VlanRule::decode(&add.encode()).unwrap(), add);

        let strip = VlanRule::strip_single_tag();
        assert_eq!(strip.treatment_tags_to_remove, 1);
        assert_eq!(strip.filter_inner_priority, 8);
        assert_eq!(strip.treatment_inner_priority, 15);
        assert_eq!(VlanRule::decode(&strip.encode()).unwrap(), strip);

        let translate = VlanRule::translate_single_tag(100, 200, 7, 0b100).unwrap();
        assert_eq!(translate.filter_inner_vid, 100);
        assert_eq!(translate.treatment_tags_to_remove, 1);
        assert_eq!(translate.treatment_inner_vid, 200);
        assert_eq!(translate.treatment_inner_priority, 7);
        assert_eq!(VlanRule::decode(&translate.encode()).unwrap(), translate);

        assert!(VlanRule::add_single_tag(4095, 0, 0b110).is_err());
        assert!(VlanRule::translate_single_tag(1, 2, 3, 0b101).is_err());
    }

    #[test]
    fn me171_entity_roundtrip_carries_tpids_and_rules() {
        let mut vlan = ExtendedVlan::new(7, 10, 0x0100);
        vlan.input_tpid = 0x88a8;
        vlan.output_tpid = 0x8100;
        vlan.downstream_mode = 1;
        vlan.rules.push(VlanRule::translate_single_tag(10, 20, 3, 0b110).unwrap());
        vlan.validate().unwrap();
        let entity = vlan.to_entity().unwrap();
        assert_eq!(entity.class, 171);
        assert_eq!(entity.get_attr(3).unwrap(), &0x88a8u16.to_be_bytes());
        assert_eq!(entity.get_attr(4).unwrap(), &0x8100u16.to_be_bytes());
        let decoded = ExtendedVlan::from_entity(&entity).unwrap();
        assert_eq!(decoded, vlan);
        let (mask, data) = entity.encode_mask(0x0400, true).unwrap();
        assert_eq!(mask, 0x0400);
        assert_eq!(data.len(), 4 * 16);
        // Upload must omit the variable table attribute but include TPIDs.
        assert!(entity.present_mask() & mask_bit(6) != 0);
        let chunks = entity.upload_chunks();
        assert!(chunks.iter().all(|(_, _, _, data)| !data.is_empty()));
        assert!(chunks.iter().all(|(_, _, chunk_mask, _)| chunk_mask & mask_bit(6) == 0));
    }

    #[test]
    fn me_specs_have_expected_attributes() {
        assert_eq!(spec_for_class(256).unwrap().mask, 0xfff8);
        assert_eq!(spec_for_class(257).unwrap().mask, 0xfffc);
        assert_eq!(spec_for_class(263).unwrap().mask, 0xffff);
        assert_eq!(spec_for_class(329).unwrap().mask, 0xf800);
        assert_eq!(spec_for_class(11).unwrap().mask, 0xfffe);
        assert_eq!(spec_for_class(262).unwrap().attrs.len(), 3);
        let tcont = T_CONT_SPEC;
        assert_eq!(tcont.parse_create(&[]).unwrap().len(), 0);
        let gem = GEM_PORT_CTP_SPEC;
        let data = vec![0u8; 16];
        let parsed = gem.parse_create(&data).unwrap();
        assert!(parsed.contains_key(&1));
        let vlan = ExtendedVlan::new(1, 2, 0x0101);
        let entity = vlan.to_entity().unwrap();
        assert_eq!(entity.encode_mask(0x8000, true).unwrap().1, vec![2]);
    }

    #[test]
    fn priority_queue_upload_splits_at_26_bytes() {
        let mut pq = ManagedEntity::new(CLASS_PRIORITY_QUEUE, 1);
        for spec in PRIORITY_QUEUE_SPEC.attrs {
            pq.set_attr(spec.index, vec![0u8; spec.size]);
        }
        let chunks = pq.upload_chunks();
        assert_eq!(chunks.len(), 2);
        assert!(chunks.iter().all(|(_, _, _, data)| data.len() <= 26));
        let mut mask = 0u16;
        for (_, _, chunk_mask, _) in &chunks {
            mask |= chunk_mask;
        }
        assert_eq!(mask, 0xffff);
    }
}
