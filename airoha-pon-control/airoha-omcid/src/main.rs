// SPDX-License-Identifier: GPL-2.0-only
//! `airoha-omcid` command line entry point: procd daemon and one-shot tools.

use std::collections::{HashMap, HashSet};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use airoha_omcid::daemon::{
    run_daemon, xpon_get_state, xpon_ploam_key_rotate, xpon_set_auth, DaemonConfig, MibDb, OmciClient,
};
use airoha_omcid::error::Error;
use airoha_omcid::identity::{parse_mac, Identity, NvmemPaths};
use airoha_omcid::me::{
    kind_for_class, spec_for_class, ExtendedVlan, VlanRule, ALL_ME_KINDS, CLASS_EXTENDED_VLAN,
};
use airoha_omcid::netlink::NetlinkClient;
use airoha_omcid::omci::{
    OmciMessage, MT_CREATE, MT_DELETE, MT_GET, MT_MIB_RESET, MT_MIB_UPLOAD,
    MT_MIB_UPLOAD_NEXT, MT_SET,
};
use airoha_omcid::transport::{AfPacketTransport, DEFAULT_DESTINATION_MAC};
use airoha_omcid::uapi;
use airoha_omcid::vendor::{all_profiles, profile_by_name, select_profile, VendorProfile};
use airoha_omcid::VERSION;

#[derive(Default)]
struct ParsedArgs {
    positional: Vec<String>,
    values: HashMap<String, String>,
    bools: HashSet<String>,
}

const BOOLEAN_FLAGS: &[&str] = &[
    "help",
    "json",
    "daemon",
    "extended",
    "response",
    "priority",
    "opt-in",
    "no-ack",
];

fn parse_args(args: &[String]) -> Result<ParsedArgs, Error> {
    let mut parsed = ParsedArgs::default();
    let mut index = 0usize;
    while index < args.len() {
        let arg = &args[index];
        if arg == "--" {
            parsed.positional.extend(args[index + 1..].iter().cloned());
            break;
        }
        if arg == "-h" {
            parsed.bools.insert("help".to_string());
            index += 1;
            continue;
        }
        if let Some(body) = arg.strip_prefix("--") {
            let (name, inline) = match body.split_once('=') {
                Some((name, value)) => (name, Some(value.to_string())),
                None => (body, None),
            };
            if BOOLEAN_FLAGS.contains(&name) {
                parsed.bools.insert(name.to_string());
            } else if let Some(value) = inline {
                parsed.values.insert(name.to_string(), value);
            } else {
                index += 1;
                let value = args
                    .get(index)
                    .ok_or_else(|| Error::InvalidInput(format!("--{name} requires a value")))?;
                parsed.values.insert(name.to_string(), value.clone());
            }
        } else {
            parsed.positional.push(arg.clone());
        }
        index += 1;
    }
    Ok(parsed)
}

impl ParsedArgs {
    fn value(&self, name: &str) -> Option<&str> {
        self.values
            .get(name.trim_start_matches('-'))
            .map(String::as_str)
    }

    fn value_any(&self, names: &[&str]) -> Option<&str> {
        for name in names {
            if let Some(value) = self.value(name) {
                return Some(value);
            }
        }
        None
    }

    fn flag(&self, name: &str) -> bool {
        self.bools.contains(name.trim_start_matches('-'))
    }

    fn required(&self, name: &str) -> Result<&str, Error> {
        self.value(name)
            .ok_or_else(|| Error::InvalidInput(format!("--{name} is required")))
    }
}

fn parse_u32(value: &str, what: &str) -> Result<u32, Error> {
    let trimmed = value.trim();
    if let Some(hex) = trimmed.strip_prefix("0x").or_else(|| trimmed.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16)
            .map_err(|_| Error::InvalidInput(format!("invalid {what}: {value:?}")))
    } else {
        trimmed
            .parse::<u32>()
            .map_err(|_| Error::InvalidInput(format!("invalid {what}: {value:?}")))
    }
}

fn parse_u16(value: &str, what: &str) -> Result<u16, Error> {
    let number = parse_u32(value, what)?;
    u16::try_from(number).map_err(|_| Error::InvalidInput(format!("{what} out of range: {value}")))
}

fn parse_u8(value: &str, what: &str) -> Result<u8, Error> {
    let number = parse_u32(value, what)?;
    u8::try_from(number).map_err(|_| Error::InvalidInput(format!("{what} out of range: {value}")))
}

fn parse_bool(value: &str, what: &str) -> Result<bool, Error> {
    match value.trim().to_ascii_lowercase().as_str() {
        "1" | "true" | "yes" | "on" | "enable" | "enabled" => Ok(true),
        "0" | "false" | "no" | "off" | "disable" | "disabled" => Ok(false),
        _ => Err(Error::InvalidInput(format!("invalid boolean for {what}: {value:?}"))),
    }
}

fn parse_hex_blob(value: &str) -> Result<Vec<u8>, Error> {
    let trimmed = value.trim();
    let without_prefix = trimmed
        .strip_prefix("0x")
        .or_else(|| trimmed.strip_prefix("0X"))
        .unwrap_or(trimmed);
    let digits: String = without_prefix
        .chars()
        .filter(|c| !c.is_whitespace() && *c != ':' && *c != '-')
        .collect();
    if digits.is_empty() {
        return Ok(Vec::new());
    }
    if digits.len() % 2 != 0 {
        return Err(Error::InvalidInput("hex data must contain an even number of digits".into()));
    }
    let mut out = Vec::with_capacity(digits.len() / 2);
    for pair in digits.as_bytes().chunks_exact(2) {
        let text = std::str::from_utf8(pair).map_err(|_| Error::InvalidInput("invalid hex data".into()))?;
        let byte = u8::from_str_radix(text, 16)
            .map_err(|_| Error::InvalidInput(format!("invalid hex byte {text:?}")))?;
        out.push(byte);
    }
    Ok(out)
}

fn optional_path(value: Option<&str>) -> Option<PathBuf> {
    value.filter(|text| !text.is_empty()).map(PathBuf::from)
}

fn paths_from(args: &ParsedArgs) -> NvmemPaths {
    let board_json = match args.value("--board-json") {
        Some("") => None,
        Some(path) => Some(PathBuf::from(path)),
        None => Some(PathBuf::from("/etc/board.json")),
    };
    NvmemPaths::discover_with_board_json(
        optional_path(args.value("--ri")).as_deref(),
        optional_path(args.value("--factory")).as_deref(),
        optional_path(args.value("--bosa")).as_deref(),
        optional_path(args.value_any(&["--identity-override", "--override-file", "--out"])).as_deref(),
        board_json.as_deref(),
    )
}

fn identity_pairs_from(args: &ParsedArgs) -> Result<Vec<(String, String)>, Error> {
    let mut pairs = Vec::new();
    let mapping = [
        ("--vendor", "vendor"),
        ("--vendor-id", "vendor_id"),
        ("--vendor-name", "vendor_name"),
        ("--serial", "serial"),
        ("--serial-number", "serial_number"),
        ("--sn", "serial"),
        ("--fsan", "fsan"),
        ("--chassis-serial", "chassis_serial"),
        ("--clei-code", "clei_code"),
        ("--manufacturer", "manufacturer"),
        ("--loid", "loid"),
        ("--password", "password"),
        ("--loid-password", "loid_password"),
        ("--auth-mode", "auth_mode"),
        ("--carrier", "carrier"),
        ("--onu-type", "onu_type"),
        ("--omcc-version", "omcc_version"),
        ("--disable-enhanced-security", "disable_enhanced_security"),
        ("--omci-psk", "omci_psk"),
        ("--alloc-id-timeout", "alloc_id_timeout"),
        ("--alcl-hgu", "alcl_hgu"),
        ("--log-verbose", "log_verbose"),
        ("--reg-id", "reg_id"),
        ("--equipment-id", "equipment_id"),
        ("--operator-id", "operator_id"),
        ("--version", "version"),
        ("--hardware-version", "hardware_version"),
        ("--software-version", "software_version"),
        ("--mac", "mac"),
        ("--lan-base-mac", "lan_base_mac"),
        ("--bosa-vendor", "bosa_vendor"),
    ];
    for (flag, key) in mapping {
        if let Some(value) = args.value(flag) {
            pairs.push((key.to_string(), value.to_string()));
        }
    }
    Ok(pairs)
}

fn load_identity(args: &ParsedArgs) -> Result<Identity, Error> {
    let paths = paths_from(args);
    let mut identity = Identity::load(&paths)?;
    identity.apply_pairs(&identity_pairs_from(args)?)?;
    Ok(identity)
}

fn choose_profile(args: &ParsedArgs, identity: &Identity) -> Result<&'static VendorProfile, Error> {
    let explicit = args.value_any(&["--vendor-profile", "--profile"]);
    if let Some(name) = explicit {
        let trimmed = name.trim();
        if !trimmed.is_empty()
            && !trimmed.eq_ignore_ascii_case("auto")
            && profile_by_name(trimmed).is_none()
        {
            return Err(Error::InvalidInput(format!("unknown vendor profile {name:?}")));
        }
    }
    let observed = identity
        .vendor_id
        .map(|id| String::from_utf8_lossy(&id).into_owned())
        .or_else(|| identity.vendor_name.clone());
    Ok(select_profile(explicit, observed.as_deref()))
}

fn daemon_config(args: &ParsedArgs) -> Result<DaemonConfig, Error> {
    let prefer_veip = match args.value_any(&["--prefer-veip", "--use-veip"]) {
        Some(value) => Some(parse_bool(value, "--prefer-veip")?),
        None => None,
    };
    let omcc_mac = match args.value("--omcc-mac") {
        Some(value) => parse_mac(value)?,
        None => DEFAULT_DESTINATION_MAC,
    };
    let key_rotate_seconds = args
        .value("--key-rotate-seconds")
        .map(|value| parse_u32(value, "--key-rotate-seconds"))
        .transpose()?
        .unwrap_or(0) as u64;
    let poll_ms = args
        .value("--poll-ms")
        .map(|value| parse_u32(value, "--poll-ms"))
        .transpose()?
        .unwrap_or(1000) as u64;
    let keepalive_ms = args
        .value("--keepalive-ms")
        .map(|value| parse_u32(value, "--keepalive-ms"))
        .transpose()?
        .unwrap_or(1000) as u64;
    let keepalive_retries = args
        .value("--keepalive-retries")
        .map(|value| parse_u32(value, "--keepalive-retries"))
        .transpose()?
        .unwrap_or(3);
    Ok(DaemonConfig {
        identity_paths: paths_from(args),
        identity_pairs: identity_pairs_from(args)?,
        profile_name: args.value_any(&["--vendor-profile", "--profile"]).map(str::to_string),
        prefer_veip,
        netdev: args.value("--netdev").map(str::to_string),
        omcc_mac,
        key_rotate_seconds,
        poll_ms,
        keepalive_ms,
        keepalive_retries,
    })
}

fn print_identity(identity: &Identity) {
    println!("vendor_id: {}", identity.vendor_id_string());
    println!("vendor_name: {}", identity.vendor_name.as_deref().unwrap_or(""));
    println!("serial: {} ({})", identity.serial_ascii(), identity.serial_hex());
    println!("fsan: {}", identity.fsan_string());
    println!("chassis_serial: {}", identity.chassis_serial.as_deref().unwrap_or(""));
    println!("clei_code: {}", identity.clei_code.as_deref().unwrap_or(""));
    println!("manufacturer: {}", identity.manufacturer.as_deref().unwrap_or(""));
    println!("loid: {}", identity.loid.as_deref().unwrap_or(""));
    println!(
        "password: {}",
        if identity.password.as_deref().is_some_and(|p| !p.is_empty()) { "***" } else { "" }
    );
    println!("auth_mode: {}", identity.effective_auth_mode());
    println!("carrier: {}", identity.effective_carrier().as_str());
    println!("onu_type: {}", identity.effective_onu_type());
    println!("omcc_version: 0x{:02x}", identity.effective_omcc_version());
    println!("enhanced_security: {}", identity.enhanced_security_enabled());
    println!("reg_id: {}", identity.reg_id.map(|v| v.to_string()).unwrap_or_default());
    println!("equipment_id: {}", identity.equipment_id.as_deref().unwrap_or(""));
    println!("hardware_version: {}", identity.effective_hardware_version().unwrap_or(""));
    println!("software_version: {}", identity.effective_software_version().unwrap_or(""));
    println!("operator_id: {}", identity.effective_operator_id());
    println!("wan_mac: {}", identity.wan_mac_string());
    println!("lan_base_mac: {}", identity.lan_base_mac_string());
    println!("bosa_vendor: {}", identity.bosa_vendor.as_deref().unwrap_or(""));
    println!("bosa_header: {}", identity.bosa_header.as_deref().unwrap_or(""));
    println!("factory_source: {}", identity.factory_source.as_deref().unwrap_or(""));
    println!("override_active: {}", identity.override_active);
}

fn cmd_identity(args: &ParsedArgs) -> Result<(), Error> {
    let action = args.positional.get(1).map(String::as_str).unwrap_or("show");
    match action {
        "show" => {
            let identity = load_identity(args)?;
            if args.flag("json") {
                println!("{}", identity.to_json());
            } else {
                print_identity(&identity);
            }
            Ok(())
        }
        "set" | "writeback" => {
            if !args.flag("opt-in") {
                return Err(Error::InvalidInput(
                    "identity writeback requires explicit --opt-in".into(),
                ));
            }
            let target = args
                .value_any(&["--override-file", "--identity-override", "--out"])
                .ok_or_else(|| {
                    Error::InvalidInput(
                        "identity set requires --override-file PATH (or --out PATH)".into(),
                    )
                })?;
            let pairs = identity_pairs_from(args)?;
            if pairs.is_empty() {
                return Err(Error::InvalidInput(
                    "identity set needs at least one identity field (--vendor, --serial, --loid, ...)"
                        .into(),
                ));
            }
            let mut paths = paths_from(args);
            // A new writeback target is not an existing input override.
            if paths.override_file.as_deref() == Some(Path::new(target)) && !Path::new(target).exists() {
                paths.override_file = None;
            }
            let mut identity = Identity::load(&paths)?;
            identity.apply_pairs(&pairs)?;
            identity.write_override_file(Path::new(target), true)?;
            println!("wrote identity override to {target}");
            Ok(())
        }
        "apply" => {
            if !args.flag("opt-in") {
                return Err(Error::InvalidInput(
                    "identity apply requires explicit --opt-in".into(),
                ));
            }
            let identity = load_identity(args)?;
            let mut client = NetlinkClient::open()?;
            let family = client.resolve_family(uapi::XPON_FAMILY)?;
            xpon_set_auth(&mut client, family.id, &identity)?;
            println!("auth identity applied through {} SET_AUTH", uapi::XPON_FAMILY);
            Ok(())
        }
        other => Err(Error::InvalidInput(format!(
            "unknown identity action {other:?} (expected show, set, writeback or apply)"
        ))),
    }
}

fn omci_action(name: &str) -> Result<u8, Error> {
    match name.trim().to_ascii_lowercase().replace('_', "-").as_str() {
        "create" => Ok(MT_CREATE),
        "delete" => Ok(MT_DELETE),
        "set" => Ok(MT_SET),
        "get" => Ok(MT_GET),
        "mib-upload" | "mibupload" => Ok(MT_MIB_UPLOAD),
        "mib-upload-next" | "mibuploadnext" => Ok(MT_MIB_UPLOAD_NEXT),
        "mib-reset" | "mibreset" => Ok(MT_MIB_RESET),
        "get-next" | "getnext" => Ok(26),
        "test" => Ok(18),
        "test-result" | "testresult" => Ok(27),
        numeric => parse_u8(numeric, "OMCI message type"),
    }
}

fn cmd_omci_encode(args: &ParsedArgs) -> Result<(), Error> {
    let action_name = args.value_any(&["--type", "--message-type", "--mt"]).ok_or_else(|| {
        Error::InvalidInput("omci encode requires --type create|delete|set|get|mib-upload|...".into())
    })?;
    let action = omci_action(action_name)?;
    let class = parse_u16(args.value("--class").unwrap_or("0"), "--class")?;
    let instance = parse_u16(args.value("--instance").unwrap_or("0"), "--instance")?;
    let tci = args
        .value("--tci")
        .map(|value| parse_u16(value, "--tci"))
        .transpose()?
        .unwrap_or(1);
    let mask = args
        .value("--mask")
        .map(|value| parse_u16(value, "--mask"))
        .transpose()?;
    let mut content = Vec::new();
    match action {
        MT_SET => {
            let mask = mask.ok_or_else(|| Error::InvalidInput("set requires --mask HEX".into()))?;
            content.extend_from_slice(&mask.to_be_bytes());
            content.extend_from_slice(&parse_hex_blob(args.value("--data").unwrap_or(""))?);
        }
        MT_GET => {
            let mask = mask.ok_or_else(|| Error::InvalidInput("get requires --mask HEX".into()))?;
            content.extend_from_slice(&mask.to_be_bytes());
        }
        MT_MIB_UPLOAD_NEXT => {
            let sequence = args
                .value("--sequence")
                .map(|value| parse_u16(value, "--sequence"))
                .transpose()?
                .unwrap_or(0);
            content.extend_from_slice(&sequence.to_be_bytes());
        }
        MT_CREATE => {
            content.extend_from_slice(&parse_hex_blob(
                args.value_any(&["--data", "--attrs"]).unwrap_or(""),
            )?);
        }
        _ => {
            content.extend_from_slice(&parse_hex_blob(args.value("--data").unwrap_or(""))?);
        }
    }
    let mut message = if args.flag("response") {
        OmciMessage::response(action, tci, class, instance, content)
    } else if args.flag("no-ack") {
        OmciMessage::new(action, tci, class, instance, content)
    } else {
        OmciMessage::request(action, tci, class, instance, content)
    };
    if args.flag("priority") {
        message.priority = true;
    }
    if args.flag("extended") {
        message.extended = true;
        message.device_id = airoha_omcid::omci::DEVICE_ID_EXTENDED;
    }
    let wire = message.encode()?;
    println!("{}", hex_string(&wire));
    Ok(())
}

fn hex_string(data: &[u8]) -> String {
    data.iter().map(|byte| format!("{byte:02x}")).collect()
}

fn cmd_omci_decode(args: &ParsedArgs) -> Result<(), Error> {
    let hex = args
        .value_any(&["--hex", "--data"])
        .map(str::to_string)
        .or_else(|| args.positional.get(2).cloned())
        .ok_or_else(|| Error::InvalidInput("omci decode requires a hex PDU argument".into()))?;
    let wire = parse_hex_blob(&hex)?;
    let message = OmciMessage::decode(&wire)?;
    println!("tci: {} (transaction {}, priority {})", message.wire_tci(), message.transaction_id, message.priority);
    println!("message_type: 0x{:02x} (action {}, AR {}, AK {})", message.message_type_byte(), message.action, message.ar, message.ak);
    println!("format: {} (device 0x{:02x})", if message.extended { "extended" } else { "baseline" }, message.device_id);
    println!("me_class: {} ({})", message.me_class, kind_for_class(message.me_class).map(|kind| kind.name()).unwrap_or("unknown"));
    println!("me_instance: 0x{:04x}", message.me_instance);
    println!("content: {}", hex_string(&message.content));
    println!("integrity_crc: {}", OmciMessage::integrity_valid(&wire));
    if let Some(result) = message.result() {
        println!("result: {result}");
    }
    Ok(())
}

fn cmd_omci_describe(args: &ParsedArgs) -> Result<(), Error> {
    let filter = args
        .value("--class")
        .map(|value| parse_u16(value, "--class"))
        .transpose()?;
    for kind in ALL_ME_KINDS {
        let spec = kind.spec();
        if filter.is_some_and(|class| class != spec.class_id) {
            continue;
        }
        println!("class {} — {} (mask 0x{:04x}, created by {:?})", spec.class_id, spec.name, spec.mask, spec.creator);
        for attr in spec.attrs {
            let mut flags = Vec::new();
            if attr.writable {
                flags.push("RW");
            } else {
                flags.push("R");
            }
            if attr.set_by_create {
                flags.push("SBC");
            }
            if attr.variable {
                flags.push("variable");
            } else {
                flags.push("fixed");
            }
            if !attr.upload {
                flags.push("not-in-mib-upload");
            }
            println!(
                "  {:>2}  {:<44} {:>2} bytes  [{}]",
                attr.index,
                attr.name,
                attr.size,
                flags.join(",")
            );
        }
    }
    if filter.is_some_and(|class| spec_for_class(class).is_none()) {
        return Err(Error::InvalidInput("unknown managed-entity class".into()));
    }
    Ok(())
}

fn cmd_omci_mib(args: &ParsedArgs) -> Result<(), Error> {
    let identity = load_identity(args)?;
    let profile = choose_profile(args, &identity)?;
    let prefer_veip = args
        .value_any(&["--prefer-veip", "--use-veip"])
        .map(|value| parse_bool(value, "--prefer-veip"))
        .transpose()?;
    let mib = MibDb::new(identity, profile, prefer_veip);
    println!("profile: {} ({})", profile.display_name, profile.kind.as_str());
    println!("managed entities: {}", mib.entities.len());
    for ((class, instance), entity) in &mib.entities {
        let name = kind_for_class(*class).map(|kind| kind.name()).unwrap_or("unknown");
        println!(
            "  class {:>5} instance 0x{:04x}  {:<48} mask 0x{:04x}",
            class,
            instance,
            name,
            entity.present_mask()
        );
    }
    Ok(())
}

fn open_transport(args: &ParsedArgs) -> Result<AfPacketTransport, Error> {
    let netdev = if let Some(netdev) = args.value("--netdev") {
        netdev.to_string()
    } else {
        let mut client = NetlinkClient::open()?;
        let family = client.resolve_family(uapi::XPON_FAMILY)?;
        let state = xpon_get_state(&mut client, family.id)?;
        if state.netdev.is_empty() {
            return Err(Error::NotFound("xPON state has no netdev".into()));
        }
        state.netdev
    };
    let destination = match args.value("--omcc-mac") {
        Some(value) => parse_mac(value)?,
        None => DEFAULT_DESTINATION_MAC,
    };
    AfPacketTransport::open(&netdev, destination)
}

fn cmd_omci_transport(args: &ParsedArgs, action: &str) -> Result<(), Error> {
    let class = args
        .value("--class")
        .map(|value| parse_u16(value, "--class"))
        .transpose()?
        .unwrap_or(0);
    let instance = args
        .value("--instance")
        .map(|value| parse_u16(value, "--instance"))
        .transpose()?
        .unwrap_or(0);
    let extended = args.flag("extended");
    let mut transport = open_transport(args)?;
    let mut client = OmciClient::new(&mut transport, extended);
    match action {
        "mib-upload" => {
            let chunks = client.mib_upload()?;
            println!("MIB upload chunks: {}", chunks.len());
            for chunk in chunks {
                let name = kind_for_class(chunk.class).map(|kind| kind.name()).unwrap_or("unknown");
                println!(
                    "  class {:>5} instance 0x{:04x}  {:<40} mask 0x{:04x} data {}",
                    chunk.class,
                    chunk.instance,
                    name,
                    chunk.mask,
                    hex_string(&chunk.data)
                );
            }
        }
        "mib-get" | "get" => {
            let mask = args
                .value("--mask")
                .ok_or_else(|| Error::InvalidInput("get requires --mask HEX".into()))
                .and_then(|value| parse_u16(value, "--mask"))?;
            let data = client.get(class, instance, mask)?;
            println!("class {class} instance 0x{instance:04x} mask 0x{mask:04x} data {}", hex_string(&data));
        }
        "create" => {
            let data = parse_hex_blob(args.value("--data").unwrap_or(""))?;
            client.create(class, instance, data)?;
            println!("create class {class} instance 0x{instance:04x}: ok");
        }
        "delete" => {
            client.delete(class, instance)?;
            println!("delete class {class} instance 0x{instance:04x}: ok");
        }
        "set" => {
            let mask = args
                .value("--mask")
                .ok_or_else(|| Error::InvalidInput("set requires --mask HEX".into()))
                .and_then(|value| parse_u16(value, "--mask"))?;
            let data = parse_hex_blob(args.value("--data").unwrap_or(""))?;
            client.set(class, instance, mask, &data)?;
            println!("set class {class} instance 0x{instance:04x} mask 0x{mask:04x}: ok");
        }
        other => return Err(Error::InvalidInput(format!("unknown OMCI action {other}"))),
    }
    Ok(())
}

fn cmd_vlan_rule(args: &ParsedArgs) -> Result<(), Error> {
    let kind = args.positional.get(2).map(String::as_str).unwrap_or("default");
    let rule = match kind {
        "default" => {
            let tags = args.value("--tags").map(|value| parse_u8(value, "--tags")).transpose()?.unwrap_or(0);
            match tags {
                0 => VlanRule::default_untagged(),
                1 => VlanRule::default_single_tagged(),
                2 => VlanRule::default_double_tagged(),
                _ => return Err(Error::InvalidInput("--tags must be 0, 1 or 2".into())),
            }
        }
        "add" => {
            let vid = parse_u16(args.required("--vid")?, "--vid")?;
            let pcp = args.value("--pcp").map(|value| parse_u8(value, "--pcp")).transpose()?.unwrap_or(0);
            let tpid_code = args
                .value("--tpid-code")
                .map(|value| parse_u8(value, "--tpid-code"))
                .transpose()?
                .unwrap_or(0b110);
            VlanRule::add_single_tag(vid, pcp, tpid_code)?
        }
        "strip" => VlanRule::strip_single_tag(),
        "translate" => {
            let in_vid = parse_u16(args.required("--in-vid")?, "--in-vid")?;
            let out_vid = parse_u16(args.required("--out-vid")?, "--out-vid")?;
            let pcp = args.value("--pcp").map(|value| parse_u8(value, "--pcp")).transpose()?.unwrap_or(0);
            let tpid_code = args
                .value("--tpid-code")
                .map(|value| parse_u8(value, "--tpid-code"))
                .transpose()?
                .unwrap_or(0b110);
            VlanRule::translate_single_tag(in_vid, out_vid, pcp, tpid_code)?
        }
        other => return Err(Error::InvalidInput(format!("unknown VLAN rule {other:?}"))),
    };
    println!("{}", hex_string(&rule.encode()));
    Ok(())
}

fn cmd_omci_me171(args: &ParsedArgs) -> Result<(), Error> {
    let instance = parse_u16(args.required("--instance")?, "--instance")?;
    let association = parse_u8(args.value("--association").unwrap_or("0"), "--association")?;
    let pointer = parse_u16(args.value("--pointer").unwrap_or("0"), "--pointer")?;
    let mut vlan = ExtendedVlan::new(instance, association, pointer);
    if let Some(value) = args.value("--in-tpid") {
        vlan.input_tpid = parse_u16(value, "--in-tpid")?;
    }
    if let Some(value) = args.value("--out-tpid") {
        vlan.output_tpid = parse_u16(value, "--out-tpid")?;
    }
    if let Some(value) = args.value("--downstream-mode") {
        vlan.downstream_mode = parse_u8(value, "--downstream-mode")?;
    }
    if let Some(value) = args.value("--max-table-size") {
        vlan.max_table_size = parse_u16(value, "--max-table-size")?;
    }
    vlan.rules.clear();
    for rule in args.values.iter().filter(|(key, _)| key.as_str() == "rule") {
        let bytes = parse_hex_blob(&rule.1)?;
        vlan.rules.push(VlanRule::decode(&bytes)?);
    }
    if vlan.rules.is_empty() {
        vlan.rules.push(VlanRule::default_untagged());
        vlan.rules.push(VlanRule::default_single_tagged());
        vlan.rules.push(VlanRule::default_double_tagged());
    }
    vlan.validate()?;
    let entity = vlan.to_entity()?;
    let (mask, data) = entity.encode_mask(0xffc0, true)?;
    println!("class {CLASS_EXTENDED_VLAN} instance 0x{instance:04x}");
    println!("mask 0x{mask:04x}");
    println!("attrs {}", hex_string(&data));
    Ok(())
}

fn cmd_ploam(args: &ParsedArgs) -> Result<(), Error> {
    let action = args.positional.get(1).map(String::as_str).unwrap_or("rotate-key");
    match action {
        "rotate-key" => {
            let slot = args
                .value("--slot")
                .map(|value| parse_u32(value, "--slot"))
                .transpose()?
                .unwrap_or(0);
            let mut client = NetlinkClient::open()?;
            let family = client.resolve_family(uapi::XPON_FAMILY)?;
            let active = xpon_ploam_key_rotate(&mut client, family.id, slot)?;
            println!("PLOAM key rotation requested; active slot {active}");
            Ok(())
        }
        "state" => {
            let mut client = NetlinkClient::open()?;
            let family = client.resolve_family(uapi::XPON_FAMILY)?;
            let state = xpon_get_state(&mut client, family.id)?;
            println!("mode: {} ({})", state.mode, airoha_omcid::uapi::PonMode::from_u32(state.mode).map(|m| m.as_str()).unwrap_or("unknown"));
            println!("line_state: {}", state.line_state);
            println!("ploam_state: {}", state.ploam_state);
            println!("netdev: {}", state.netdev);
            Ok(())
        }
        other => Err(Error::InvalidInput(format!("unknown ploam action {other:?}"))),
    }
}

fn print_help() {
    println!("airoha-omcid {VERSION} — clean-room Airoha xPON OMCI control");
    println!();
    println!("USAGE:");
    println!("  airoha-omcid [--daemon] [daemon options]");
    println!("  airoha-omcid identity show|set|writeback|apply [options]");
    println!("  airoha-omcid omci encode|decode|describe|mib|mib-upload|mib-get|get|create|set|delete|vlan-rule|me171");
    println!("  airoha-omcid ploam rotate-key [--slot N] | state");
    println!();
    println!("COMMON OPTIONS:");
    println!("  --ri PATH --factory PATH --bosa PATH     explicit NVMEM cell files");
    println!("  --board-json PATH                        OpenWrt board.json offset map");
    println!("  --identity-override PATH                 key=value identity override file");
    println!("  --vendor-profile auto|huawei|zte|nokia|bell|gemtek|generic");
    println!("  --prefer-veip 0|1                        adaptive UNI policy override");
    println!("  --vendor-id ID --serial-number SPEC --fsan SPEC --loid TEXT --loid-password TEXT");
    println!("  --auth-mode loid|password --carrier auto|ctc|cuc|cmcc --onu-type 0|1|2");
    println!("  --omcc-version 0x80..0xb4 --disable-enhanced-security 0|1 --omci-psk HEX32");
    println!("  --equipment-id TEXT --hardware-version TEXT --software-version TEXT --operator-id ID");
    println!("  --alloc-id-timeout N --reg-id N --mac XX:.. --bosa-vendor TEXT");
    println!();
    println!("DAEMON OPTIONS:");
    println!("  --daemon                     run in foreground under procd");
    println!("  --netdev NAME                override xPON state netdev (default pon0)");
    println!("  --omcc-mac XX:XX:..          destination MAC for EtherType 0x88e5 OMCI frames");
    println!("  --key-rotate-seconds N       PLOAM key rotation period (0 disables)");
    println!("  --poll-ms N --keepalive-ms N --keepalive-retries N");
    println!();
    println!("IDENTITY:");
    println!("  identity show [--json]      read ri/factory/bosa NVMEM and override");
    println!("  identity set --opt-in --override-file PATH [fields]   atomic writeback");
    println!("  identity apply --opt-in     push effective identity through xPON SET_AUTH");
    println!();
    println!("OMCI:");
    println!("  omci decode HEX             decode a baseline (48-byte) or extended PDU");
    println!("  omci encode --type T --class C --instance I [--mask M] [--data HEX] [--extended]");
    println!("  omci describe [--class C]   managed-entity attribute dictionary");
    println!("  omci mib                    print the bootstrap ONU MIB");
    println!("  omci mib-upload | get | create | set | delete | mib-get  talk to the OMCC netdev");
    println!("  omci vlan-rule default|add|strip|translate ...  encode one G.988 ME171 rule");
    println!("  omci me171 --instance I --association A --pointer P ...  build ME171 attrs");
    println!();
    println!("PLOAM:");
    println!("  ploam rotate-key [--slot 0|1]  request key rotation through airoha_xpon ABI");
    println!();
    println!("Global: --help, -h, --version");
}

fn run(raw_args: &[String]) -> Result<(), Error> {
    let args = parse_args(raw_args)?;
    if args.flag("help") || args.positional.is_empty() && !args.flag("daemon") {
        print_help();
        return Ok(());
    }
    let command = args.positional.first().map(String::as_str).unwrap_or("");
    if args.flag("daemon") || command == "daemon" {
        let config = daemon_config(&args)?;
        return run_daemon(config);
    }
    match command {
        "identity" => cmd_identity(&args),
        "omci" => {
            let action = args.positional.get(1).map(String::as_str).unwrap_or("help");
            match action {
                "encode" => cmd_omci_encode(&args),
                "decode" => cmd_omci_decode(&args),
                "describe" => cmd_omci_describe(&args),
                "mib" => cmd_omci_mib(&args),
                "mib-upload" | "mib-get" | "get" | "create" | "set" | "delete" => {
                    cmd_omci_transport(&args, action)
                }
                "vlan-rule" => cmd_vlan_rule(&args),
                "me171" => cmd_omci_me171(&args),
                "help" | "" => {
                    print_help();
                    Ok(())
                }
                other => Err(Error::InvalidInput(format!("unknown omci action {other:?}"))),
            }
        }
        "ploam" => cmd_ploam(&args),
        "profiles" => {
            for profile in all_profiles() {
                println!(
                    "{:<8} {:<16} vendor_ids={:?} veip={} prefer_veip={} tpid=0x{:04x} extended_omci={}",
                    profile.kind.as_str(),
                    profile.display_name,
                    profile.vendor_ids,
                    profile.supports_veip,
                    profile.prefer_veip,
                    profile.default_vlan_tpid,
                    profile.prefers_extended_omci
                );
            }
            Ok(())
        }
        "help" => {
            print_help();
            Ok(())
        }
        other => Err(Error::InvalidInput(format!(
            "unknown command {other:?}; use --help"
        ))),
    }
}

fn main() -> ExitCode {
    let raw_args: Vec<String> = std::env::args().skip(1).collect();
    if raw_args.len() == 1 && (raw_args[0] == "--version" || raw_args[0] == "-V") {
        println!("airoha-omcid {VERSION}");
        return ExitCode::SUCCESS;
    }
    match run(&raw_args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("airoha-omcid: {err}");
            ExitCode::from(1)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_hex_with_spaces_and_prefix() {
        assert_eq!(parse_hex_blob("0x48 0a 00").unwrap(), vec![0x48, 0x0a, 0x00]);
        assert_eq!(parse_hex_blob("").unwrap(), Vec::<u8>::new());
        assert!(parse_hex_blob("0x123").is_err());
        assert!(parse_hex_blob("zz").is_err());
    }

    #[test]
    fn parses_flags_and_values() {
        let args = vec![
            "identity".to_string(),
            "set".to_string(),
            "--opt-in".to_string(),
            "--override-file".to_string(),
            "/tmp/x".to_string(),
            "--vendor=HWTC".to_string(),
            "--loid".to_string(),
            "abc".to_string(),
        ];
        let parsed = parse_args(&args).unwrap();
        assert_eq!(parsed.positional, vec!["identity", "set"]);
        assert!(parsed.flag("opt-in"));
        assert_eq!(parsed.value("override-file"), Some("/tmp/x"));
        assert_eq!(parsed.value("vendor"), Some("HWTC"));
        assert_eq!(parsed.value("loid"), Some("abc"));
    }

    #[test]
    fn maps_omci_message_types() {
        assert_eq!(omci_action("create").unwrap(), MT_CREATE);
        assert_eq!(omci_action("delete").unwrap(), MT_DELETE);
        assert_eq!(omci_action("set").unwrap(), MT_SET);
        assert_eq!(omci_action("get").unwrap(), MT_GET);
        assert_eq!(omci_action("mib-upload").unwrap(), MT_MIB_UPLOAD);
        assert_eq!(omci_action("0x4d").unwrap(), 0x4d);
        assert!(omci_action("bogus").is_err());
    }
}
