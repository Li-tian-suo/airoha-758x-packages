// SPDX-License-Identifier: GPL-2.0-only
//! Constants copied from `airoha-soc-specs/include/airoha_netlink_uapi.h`.
//!
//! Keeping the numeric ABI in lock-step with the shared C header is a build-
//! time discipline: the Rust crate has no Cargo dependency on the kernel tree.

pub const AIROHA_NL_VERSION: u8 = 1;

pub const XPON_FAMILY: &str = "airoha_xpon";
pub const QOS_FAMILY: &str = "airoha_qos";
pub const NPU_FAMILY: &str = "airoha_npu";
pub const SOC_FAMILY: &str = "airoha_soc";
pub const EVENTS_GROUP: &str = "events";

pub const MAX_LOID_LEN: usize = 64;
pub const MAX_PASSWORD_LEN: usize = 64;
pub const MAX_VENDOR_LEN: usize = 64;
pub const MAX_APP_NAME_LEN: usize = 32;
pub const MAX_NETDEV_LEN: usize = 16;
pub const SERIAL_NUMBER_LEN: usize = 8;
pub const PLOAM_PASSWORD_LEN: usize = 10;
pub const REG_ID_LEN: usize = 36;
pub const MAC_LEN: usize = 6;

// Common attributes.
pub const A_VERSION: u16 = 1;
pub const A_ERROR_CODE: u16 = 2;
pub const A_ERROR_TEXT: u16 = 3;

// xPON commands.
pub const XPON_CMD_GET_STATE: u8 = 1;
pub const XPON_CMD_SET_MODE: u8 = 2;
pub const XPON_CMD_SET_AUTH: u8 = 3;
pub const XPON_CMD_GET_AUTH: u8 = 4;
pub const XPON_CMD_GET_TCONTS: u8 = 5;
pub const XPON_CMD_GET_STATS: u8 = 6;
pub const XPON_CMD_SET_TX_DISABLE: u8 = 7;
pub const XPON_CMD_GET_BOSA: u8 = 8;
pub const XPON_CMD_PLOAM_KEY_ROTATE: u8 = 9;
pub const XPON_CMD_EVENT: u8 = 10;
pub const XPON_CMD_SET_TCONT: u8 = 11;
pub const XPON_CMD_SET_OMCI_GEM: u8 = 12;

// xPON attributes.
pub const XPON_A_MODE: u16 = 1;
pub const XPON_A_LINE_STATE: u16 = 2;
pub const XPON_A_PLOAM_STATE: u16 = 3;
pub const XPON_A_NETDEV: u16 = 4;
pub const XPON_A_LOID: u16 = 5;
pub const XPON_A_PASSWORD: u16 = 6;
pub const XPON_A_SERIAL_NUMBER: u16 = 7;
pub const XPON_A_REG_ID: u16 = 8;
pub const XPON_A_VENDOR: u16 = 9;
pub const XPON_A_AUTH_VALID: u16 = 10;
pub const XPON_A_TCONT: u16 = 11;
pub const XPON_A_GEM_OR_LLID: u16 = 12;
pub const XPON_A_OUTER_VID: u16 = 13;
pub const XPON_A_TCONT_VALID: u16 = 14;
pub const XPON_A_TX_PACKETS: u16 = 15;
pub const XPON_A_TX_BYTES: u16 = 16;
pub const XPON_A_RX_PACKETS: u16 = 17;
pub const XPON_A_RX_BYTES: u16 = 18;
pub const XPON_A_RX_POWER_UW: u16 = 19;
pub const XPON_A_TX_POWER_UW: u16 = 20;
pub const XPON_A_VOLTAGE_MV: u16 = 21;
pub const XPON_A_TEMPERATURE_MC: u16 = 22;
pub const XPON_A_BIAS_UA: u16 = 23;
pub const XPON_A_TX_DISABLE: u16 = 24;
pub const XPON_A_BOSA_VENDOR: u16 = 25;
pub const XPON_A_KEY_SLOT: u16 = 26;
pub const XPON_A_EVENT: u16 = 27;
pub const XPON_A_ALLOC_ID: u16 = 28;
pub const XPON_A_OMCI_GEM: u16 = 29;
pub const XPON_A_SUPPORTED_MODES: u16 = 30;
pub const XPON_A_PLOAM_PASSWORD: u16 = 31;
pub const XPON_A_REG_ID_BYTES: u16 = 32;
pub const XPON_A_ONU_MAC: u16 = 33;
pub const XPON_A_FACTORY_MAC: u16 = 34;
pub const XPON_A_ONU_MAC_OVERRIDE: u16 = 35;
pub const XPON_A_RX_POWER_01UW: u16 = 36;
pub const XPON_A_TX_POWER_01UW: u16 = 37;

// xPON events.
pub const XPON_EVENT_LINE_UP: u32 = 1;
pub const XPON_EVENT_LINE_DOWN: u32 = 2;
pub const XPON_EVENT_TCONT_RETIRED: u32 = 3;
pub const XPON_EVENT_KEY_ROTATED: u32 = 4;
pub const XPON_EVENT_ALLOC_ASSIGNED: u32 = 5;

// IFC/QoS/NPU/SoC numbers used by the daemon and tests.
pub const QOS_CMD_GET_IFC_COUNTERS: u8 = 1;
pub const QOS_CMD_GET_QUEUE_STATS: u8 = 2;
pub const QOS_CMD_GET_PPE_OVERVIEW: u8 = 11;
pub const NPU_CMD_GET_HARTS: u8 = 1;
pub const NPU_CMD_SET_ROLE: u8 = 2;
pub const NPU_CMD_RESET_HART: u8 = 3;
pub const NPU_CMD_SET_POWER: u8 = 4;
pub const SOC_CMD_GET_CAPS: u8 = 1;
pub const SOC_CMD_GET_FE_STATUS: u8 = 2;
pub const SOC_CMD_GET_PCS: u8 = 3;
pub const SOC_CMD_GET_PPE: u8 = 4;
pub const SOC_CMD_GET_BOSA: u8 = 5;

pub const NPU_ATTR_HART: u16 = 1;
pub const NPU_ATTR_ROLE: u16 = 2;
pub const NPU_ATTR_ONLINE: u16 = 3;
pub const NPU_ATTR_CLOCK_ON: u16 = 4;

pub const SOC_ATTR_CHIP_FAMILY: u16 = 1;
pub const SOC_ATTR_CHIP_REVISION: u16 = 2;
pub const SOC_ATTR_HART_COUNT: u16 = 3;
pub const SOC_ATTR_HAS_PPE2: u16 = 4;
pub const SOC_ATTR_HAS_FTTR_OLT: u16 = 5;
pub const SOC_ATTR_DRIVER_ABI: u16 = 6;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PonMode {
    Off = 0,
    Gpon = 1,
    Xgpon = 2,
    Xgspon = 3,
    Epon1g = 4,
    Epon10gAsym = 5,
    Epon10gSym = 6,
}

impl PonMode {
    pub fn from_u32(value: u32) -> Option<Self> {
        match value {
            0 => Some(Self::Off),
            1 => Some(Self::Gpon),
            2 => Some(Self::Xgpon),
            3 => Some(Self::Xgspon),
            4 => Some(Self::Epon1g),
            5 => Some(Self::Epon10gAsym),
            6 => Some(Self::Epon10gSym),
            _ => None,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Off => "off",
            Self::Gpon => "gpon",
            Self::Xgpon => "xgpon",
            Self::Xgspon => "xgspon",
            Self::Epon1g => "epon-1g",
            Self::Epon10gAsym => "10gepon-asym",
            Self::Epon10gSym => "10gepon-sym",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pon_mode_values_match_shared_header() {
        for (n, s) in [
            (0, "off"),
            (1, "gpon"),
            (2, "xgpon"),
            (3, "xgspon"),
            (4, "epon-1g"),
            (5, "10gepon-asym"),
            (6, "10gepon-sym"),
        ] {
            let m = PonMode::from_u32(n).expect("documented mode");
            assert_eq!(m.as_str(), s);
            assert_eq!(m as u32, n);
            assert!(PonMode::from_u32(7).is_none());
        }
    }
}
