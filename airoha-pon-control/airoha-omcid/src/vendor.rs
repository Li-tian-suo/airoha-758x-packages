// SPDX-License-Identifier: GPL-2.0-only
//! Vendor interoperability profiles and adaptive VEIP / PPTP UNI selection.
//!
//! These profiles do not encode vendor register recipes.  They model the
//! observable OMCI interoperability choices needed by an ONU-side daemon:
//! which OMCI managed-entity names and instance-id styles an operator expects,
//! whether the ONU presents a VEIP or an Ethernet UNI to the management
//! domain, and which VLAN TPID is used by default.

use crate::me::{
    MeKind, CLASS_PPTP_ETHERNET_UNI, CLASS_VEIP, TPID_8021AD, TPID_8021Q,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VendorKind {
    Huawei,
    Zte,
    Nokia,
    Bell,
    Gemtek,
    Generic,
}

impl VendorKind {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Huawei => "huawei",
            Self::Zte => "zte",
            Self::Nokia => "nokia",
            Self::Bell => "bell",
            Self::Gemtek => "gemtek",
            Self::Generic => "generic",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CarrierKind {
    Auto,
    Ctc,
    Cuc,
    Cmcc,
}

impl CarrierKind {
    pub fn parse(value: &str) -> Option<Self> {
        match value.trim().to_ascii_lowercase().as_str() {
            "" | "auto" => Some(Self::Auto),
            "ctc" => Some(Self::Ctc),
            "cuc" | "cucc" => Some(Self::Cuc),
            "cmcc" => Some(Self::Cmcc),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::Ctc => "ctc",
            Self::Cuc => "cuc",
            Self::Cmcc => "cmcc",
        }
    }

    pub fn default_operator_id(self) -> Option<&'static str> {
        match self {
            Self::Auto => None,
            Self::Ctc => Some("CTC "),
            Self::Cuc => Some("CUCC"),
            Self::Cmcc => Some("CMCC"),
        }
    }

    pub fn vendor_ext_class(self) -> Option<u16> {
        match self {
            Self::Ctc => Some(crate::me::CLASS_VENDOR_HW_FFF9),
            Self::Cuc => Some(crate::me::CLASS_VENDOR_HW_FFB1),
            Self::Auto | Self::Cmcc => None,
        }
    }
}

#[derive(Clone, Copy, Debug)]
pub struct MeNaming {
    pub onu: &'static str,
    pub onu2: &'static str,
    pub ani: &'static str,
    pub tcont: &'static str,
    pub gem_ctp: &'static str,
    pub priority_queue: &'static str,
    pub multicast_gem: &'static str,
    pub veip: &'static str,
    pub ethernet_uni: &'static str,
    pub extended_vlan: &'static str,
}

impl MeNaming {
    pub fn for_kind(&self, kind: MeKind) -> &'static str {
        match kind {
            MeKind::OnuData => "ONU data",
            MeKind::CircuitPack => "Circuit pack",
            MeKind::SoftwareImage => "Software image",
            MeKind::MacBridgeSvc => "MAC bridge service profile",
            MeKind::MacBridgePortCfg => "MAC bridge port cfg",
            MeKind::MacBridgePortFilterPreassign => "MAC bridge port filter pre-assign",
            MeKind::VlanTaggingFilter => "VLAN tagging filter data",
            MeKind::Dot1pMapper => "IEEE 802.1p mapper",
            MeKind::OnuRemoteDebug => "ONU remote debug",
            MeKind::OnuG => self.onu,
            MeKind::Onu2G => self.onu2,
            MeKind::AniG => self.ani,
            MeKind::TCont => self.tcont,
            MeKind::GemIwTp => "GEM interworking TP",
            MeKind::GemPortNetworkCtp => self.gem_ctp,
            MeKind::GalEthernetProfile => "GAL Ethernet profile",
            MeKind::PriorityQueue => self.priority_queue,
            MeKind::MulticastGemIw => self.multicast_gem,
            MeKind::MulticastOpsProfile => "Multicast operations profile",
            MeKind::MulticastSubscriberCfg => "Multicast subscriber config info",
            MeKind::MulticastSubscriberMon => "Multicast subscriber monitor",
            MeKind::Veip => self.veip,
            MeKind::PptpEthernetUni => self.ethernet_uni,
            MeKind::EnhancedSecurityCtrl => "Enhanced security control",
            MeKind::OnuDynamicPowerMgmt => "ONU dynamic power management control",
            MeKind::ExtendedVlan => self.extended_vlan,
            other => other.name(),
        }
    }
}

#[derive(Clone, Copy, Debug)]
pub struct VendorProfile {
    pub kind: VendorKind,
    pub display_name: &'static str,
    /// Four-character OMCI vendor IDs found in ONU-G/ONU2-G serials or the
    /// xPON auth vendor attribute.
    pub vendor_ids: &'static [&'static str],
    /// VEIP class candidates tried during MIB discovery.  G.988 defines class
    /// 329; a profile may prepend a vendor alias without changing the core.
    pub veip_classes: &'static [u16],
    pub pptp_uni_class: u16,
    pub supports_veip: bool,
    pub prefer_veip: bool,
    pub default_vlan_tpid: u16,
    pub prefers_extended_omci: bool,
    pub tcont_count: u16,
    pub priority_queues: u16,
    pub gem_port_count: u16,
    pub me_id_seed: u16,
    pub naming: &'static MeNaming,
}

impl VendorProfile {
    /// Instance-id helper following the profile's naming/ID style.  Standard
    /// ONU-created containers use sequential ids from the profile seed;
    /// T-CONTs use the dense slot/port form 0x00bb described by G.988.
    pub fn instance_id(&self, kind: MeKind, ordinal: u16) -> u16 {
        match kind {
            MeKind::TCont => ordinal & 0x00ff,
            MeKind::OnuG | MeKind::Onu2G | MeKind::AniG => 0,
            _ => self.me_id_seed.wrapping_add(ordinal),
        }
    }

    pub fn me_name(&self, class_id: u16) -> &'static str {
        match crate::me::kind_for_class(class_id) {
            Some(kind) => self.naming.for_kind(kind),
            None => match class_id {
                crate::me::CLASS_VENDOR_CUC_EXT_351 => "Carrier extended ME (351)",
                crate::me::CLASS_VENDOR_HW_65330 => "Huawei vendor ME (65330)",
                crate::me::CLASS_VENDOR_HW_65346 => "Huawei vendor ME (65346)",
                crate::me::CLASS_VENDOR_HW_FFB1 => "Huawei vendor ME (0xffb1)",
                crate::me::CLASS_VENDOR_HW_FFF9 => "Huawei vendor ME (0xfff9)",
                c if crate::me::is_vendor_extended_class(c) => "Vendor-extended ME",
                _ => "Unknown managed entity",
            },
        }
    }
}

static HUAWEI_NAMING: MeNaming = MeNaming {
    onu: "ONU-G",
    onu2: "ONU2-G",
    ani: "ANI-G",
    tcont: "T-CONT",
    gem_ctp: "GEM Port Network CTP",
    priority_queue: "Priority Queue",
    multicast_gem: "Multicast GEM IW TP",
    veip: "VEIP",
    ethernet_uni: "PPTP Ethernet UNI",
    extended_vlan: "Extended VLAN Tagging",
};

static ZTE_NAMING: MeNaming = MeNaming {
    onu: "ONU-G",
    onu2: "ONU2-G",
    ani: "ANI-G",
    tcont: "T-CONT",
    gem_ctp: "GEM Port Network CTP",
    priority_queue: "Priority Queue",
    multicast_gem: "Multicast GEM IW TP",
    veip: "Virtual Ethernet Interface Point",
    ethernet_uni: "Ethernet UNI",
    extended_vlan: "Extended VLAN Tagging Operation",
};

static NOKIA_NAMING: MeNaming = MeNaming {
    onu: "ONU-G",
    onu2: "ONU2-G",
    ani: "ANI-G",
    tcont: "T-CONT",
    gem_ctp: "GEM Port Network CTP",
    priority_queue: "Priority Queue",
    multicast_gem: "Multicast GEM IW TP",
    veip: "VEIP",
    ethernet_uni: "PPTP Ethernet UNI",
    extended_vlan: "Extended VLAN Tagging",
};

static BELL_NAMING: MeNaming = MeNaming {
    onu: "ONU-G",
    onu2: "ONU2-G",
    ani: "ANI-G",
    tcont: "T-CONT",
    gem_ctp: "GEM Port Network CTP",
    priority_queue: "Priority Queue",
    multicast_gem: "Multicast GEM IW TP",
    veip: "Virtual Ethernet Interface Point",
    ethernet_uni: "Ethernet UNI",
    extended_vlan: "Extended VLAN Tagging Operation",
};

static GENERIC_NAMING: MeNaming = MeNaming {
    onu: "ONU-G",
    onu2: "ONU2-G",
    ani: "ANI-G",
    tcont: "T-CONT",
    gem_ctp: "GEM Port Network CTP",
    priority_queue: "Priority Queue",
    multicast_gem: "Multicast GEM IW TP",
    veip: "VEIP",
    ethernet_uni: "PPTP Ethernet UNI",
    extended_vlan: "Extended VLAN Tagging",
};

pub static HUAWEI_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Huawei,
    display_name: "Huawei",
    vendor_ids: &["HWTC"],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: false,
    default_vlan_tpid: TPID_8021Q,
    prefers_extended_omci: false,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 1,
    naming: &HUAWEI_NAMING,
};

pub static ZTE_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Zte,
    display_name: "ZTE",
    vendor_ids: &["ZTEG", "ZTE"],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: true,
    default_vlan_tpid: TPID_8021AD,
    prefers_extended_omci: true,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 0x0100,
    naming: &ZTE_NAMING,
};

pub static NOKIA_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Nokia,
    display_name: "Nokia",
    vendor_ids: &["ALCL", "NOKIA", "NOK"],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: true,
    default_vlan_tpid: TPID_8021AD,
    prefers_extended_omci: true,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 0x0001,
    naming: &NOKIA_NAMING,
};

pub static BELL_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Bell,
    display_name: "Bell",
    vendor_ids: &["BELL", "BLTC", "BLLC"],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: false,
    default_vlan_tpid: TPID_8021Q,
    prefers_extended_omci: true,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 0x0001,
    naming: &BELL_NAMING,
};

pub static GEMTEK_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Gemtek,
    display_name: "Gemtek",
    vendor_ids: &["AXON", "GMTK"],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: false,
    default_vlan_tpid: TPID_8021Q,
    prefers_extended_omci: true,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 1,
    naming: &GENERIC_NAMING,
};

pub static GENERIC_PROFILE: VendorProfile = VendorProfile {
    kind: VendorKind::Generic,
    display_name: "Generic G.988",
    vendor_ids: &[],
    veip_classes: &[CLASS_VEIP],
    pptp_uni_class: CLASS_PPTP_ETHERNET_UNI,
    supports_veip: true,
    prefer_veip: false,
    default_vlan_tpid: TPID_8021AD,
    prefers_extended_omci: false,
    tcont_count: 32,
    priority_queues: 8,
    gem_port_count: 256,
    me_id_seed: 1,
    naming: &GENERIC_NAMING,
};

pub fn all_profiles() -> &'static [&'static VendorProfile] {
    static ALL: [&VendorProfile; 6] = [
        &HUAWEI_PROFILE,
        &ZTE_PROFILE,
        &NOKIA_PROFILE,
        &BELL_PROFILE,
        &GEMTEK_PROFILE,
        &GENERIC_PROFILE,
    ];
    &ALL
}

pub fn profile_by_name(name: &str) -> Option<&'static VendorProfile> {
    let lower = name.trim().to_ascii_lowercase();
    all_profiles().iter().copied().find(|profile| {
        profile.kind.as_str() == lower
            || profile.display_name.to_ascii_lowercase() == lower
            || lower == format!("{:?}", profile.kind).to_ascii_lowercase()
    })
}

/// Select a profile from an explicit name ("auto" or empty means detect) and
/// an observed vendor id.  An explicit profile name always wins.
pub fn select_profile(explicit: Option<&str>, observed_vendor: Option<&str>) -> &'static VendorProfile {
    if let Some(name) = explicit {
        let trimmed = name.trim();
        if !trimmed.is_empty() && !trimmed.eq_ignore_ascii_case("auto") {
            if let Some(profile) = profile_by_name(trimmed) {
                return profile;
            }
        }
    }
    if let Some(vendor) = observed_vendor {
        let upper = vendor.trim().to_ascii_uppercase();
        for profile in all_profiles() {
            for id in profile.vendor_ids {
                if upper == *id || upper.starts_with(id) {
                    return profile;
                }
            }
        }
        if let Ok(profile) = profile_by_vendor_id(&upper) {
            return profile;
        }
    }
    &GENERIC_PROFILE
}

pub fn profile_by_vendor_id(vendor_id: &str) -> Result<&'static VendorProfile, String> {
    let upper = vendor_id.trim().to_ascii_uppercase();
    for profile in all_profiles() {
        if profile.vendor_ids.iter().any(|id| *id == upper) {
            return Ok(profile);
        }
    }
    Err(format!("no vendor profile for id {vendor_id:?}"))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct UniObservation {
    pub has_veip: bool,
    pub veip_class: Option<u16>,
    pub veip_instance: Option<u16>,
    pub has_pptp: bool,
    pub pptp_instance: Option<u16>,
}

impl Default for UniObservation {
    fn default() -> Self {
        Self {
            has_veip: false,
            veip_class: None,
            veip_instance: None,
            has_pptp: false,
            pptp_instance: None,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum UniSelection {
    Veip { class: u16, instance: u16 },
    PptpEthernetUni { class: u16, instance: u16 },
}

impl UniSelection {
    pub fn class(self) -> u16 {
        match self {
            Self::Veip { class, .. } | Self::PptpEthernetUni { class, .. } => class,
        }
    }

    pub fn instance(self) -> u16 {
        match self {
            Self::Veip { instance, .. } | Self::PptpEthernetUni { instance, .. } => instance,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Veip { .. } => "veip",
            Self::PptpEthernetUni { .. } => "pptp-eth-uni",
        }
    }
}

/// Adaptive selection driven by what the discovered MIB actually contains.
/// A profile preference is honoured only when that UNI type is present; when
/// neither is present the profile's default type is created.
pub fn select_uni(
    profile: &VendorProfile,
    observed: &UniObservation,
    prefer_veip_override: Option<bool>,
) -> UniSelection {
    let veip_present = observed.has_veip || observed.veip_class.is_some();
    let pptp_present = observed.has_pptp;
    let veip_class = observed
        .veip_class
        .filter(|class| profile.veip_classes.contains(class))
        .or_else(|| profile.veip_classes.first().copied())
        .unwrap_or(CLASS_VEIP);
    let veip_instance = observed.veip_instance.unwrap_or(1);
    let pptp_class = profile.pptp_uni_class;
    let pptp_instance = observed.pptp_instance.unwrap_or(1);
    let want_veip = profile.supports_veip && prefer_veip_override.unwrap_or(profile.prefer_veip);

    if want_veip {
        if veip_present || !pptp_present {
            return UniSelection::Veip { class: veip_class, instance: veip_instance };
        }
        return UniSelection::PptpEthernetUni { class: pptp_class, instance: pptp_instance };
    }
    if pptp_present || !veip_present {
        return UniSelection::PptpEthernetUni { class: pptp_class, instance: pptp_instance };
    }
    UniSelection::Veip { class: veip_class, instance: veip_instance }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn profile_selection_by_vendor_and_override() {
        assert_eq!(select_profile(None, Some("HWTC12345678")).kind, VendorKind::Huawei);
        assert_eq!(select_profile(None, Some("ZTEG")).kind, VendorKind::Zte);
        assert_eq!(select_profile(None, Some("ALCL")).kind, VendorKind::Nokia);
        assert_eq!(select_profile(None, Some("BELL")).kind, VendorKind::Bell);
        assert_eq!(select_profile(None, Some("AXON10502603")).kind, VendorKind::Gemtek);
        assert_eq!(select_profile(None, Some("GMTK")).kind, VendorKind::Gemtek);
        assert_eq!(select_profile(None, Some("FHTT")).kind, VendorKind::Generic);
        assert_eq!(select_profile(Some("zte"), Some("HWTC")).kind, VendorKind::Zte);
        assert_eq!(select_profile(Some("auto"), Some("NOKIA")).kind, VendorKind::Nokia);
        assert!(profile_by_vendor_id("HWTC").is_ok());
        assert!(profile_by_vendor_id("AXON").is_ok());
        assert!(profile_by_vendor_id("GMTK").is_ok());
        assert!(profile_by_vendor_id("XXXX").is_err());
        assert_eq!(CarrierKind::parse("ctc").unwrap().default_operator_id(), Some("CTC "));
        assert_eq!(CarrierKind::parse("cuc").unwrap().default_operator_id(), Some("CUCC"));
        assert_eq!(CarrierKind::parse("cmcc").unwrap().default_operator_id(), Some("CMCC"));
        assert_eq!(CarrierKind::parse("auto").unwrap().default_operator_id(), None);
    }

    #[test]
    fn adaptive_veip_pptp_selection() {
        let only_pptp = UniObservation { has_pptp: true, ..Default::default() };
        let only_veip = UniObservation { has_veip: true, ..Default::default() };
        let both = UniObservation { has_veip: true, has_pptp: true, ..Default::default() };
        let none = UniObservation::default();
        // Huawei defaults to PPTP, but uses a VEIP when only a VEIP exists.
        assert_eq!(
            select_uni(&HUAWEI_PROFILE, &only_pptp, None),
            UniSelection::PptpEthernetUni { class: 11, instance: 1 }
        );
        assert_eq!(
            select_uni(&HUAWEI_PROFILE, &only_veip, None),
            UniSelection::Veip { class: 329, instance: 1 }
        );
        assert_eq!(
            select_uni(&HUAWEI_PROFILE, &both, None),
            UniSelection::PptpEthernetUni { class: 11, instance: 1 }
        );
        // ZTE defaults to VEIP and falls back to PPTP when VEIP is absent.
        assert_eq!(
            select_uni(&ZTE_PROFILE, &only_veip, None),
            UniSelection::Veip { class: 329, instance: 1 }
        );
        assert_eq!(
            select_uni(&ZTE_PROFILE, &only_pptp, None),
            UniSelection::PptpEthernetUni { class: 11, instance: 1 }
        );
        assert_eq!(
            select_uni(&ZTE_PROFILE, &none, None),
            UniSelection::Veip { class: 329, instance: 1 }
        );
        // Explicit policy override and observed instance numbers win.
        let observed = UniObservation {
            has_veip: true,
            veip_class: Some(329),
            veip_instance: Some(0x0102),
            has_pptp: true,
            pptp_instance: Some(3),
        };
        assert_eq!(
            select_uni(&HUAWEI_PROFILE, &observed, Some(true)),
            UniSelection::Veip { class: 329, instance: 0x0102 }
        );
        assert_eq!(
            select_uni(&ZTE_PROFILE, &observed, Some(false)),
            UniSelection::PptpEthernetUni { class: 11, instance: 3 }
        );
    }

    #[test]
    fn profile_names_and_id_styles() {
        assert_eq!(HUAWEI_PROFILE.me_name(329), "VEIP");
        assert_eq!(ZTE_PROFILE.me_name(329), "Virtual Ethernet Interface Point");
        assert_eq!(HUAWEI_PROFILE.instance_id(MeKind::Veip, 0), 1);
        assert_eq!(ZTE_PROFILE.instance_id(MeKind::Veip, 0), 0x0100);
        assert_eq!(ZTE_PROFILE.instance_id(MeKind::TCont, 0x0105), 5);
        assert_eq!(select_profile(None, Some("HWTC")).default_vlan_tpid, 0x8100);
        assert_eq!(select_profile(None, Some("ZTEG")).default_vlan_tpid, 0x88a8);
    }
}
