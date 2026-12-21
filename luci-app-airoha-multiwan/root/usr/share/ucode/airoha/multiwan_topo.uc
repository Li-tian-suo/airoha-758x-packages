// SPDX-License-Identifier: GPL-2.0-or-later
// Core topology compiler, validators & conflict detector for AN7581 Multi-WAN & Service Orchestrator.
'use strict';

import { access, readfile } from 'fs';

/* Disjoint ctmark/fwmark upper-mid byte [23:16], preserving qos-v2 [31:24] and transparent proxy [15:0]. */
export const MWAN_MARK_MASK        = 0x00ff0000;
export const MWAN_MARK_INV_MASK    = 0xff00ffff;
export const MWAN_MARK_SHIFT       = 16;
export const MWAN_MARK_MIN         = 1;
export const MWAN_MARK_MAX         = 254;
export const PROXY_MARK_MASK       = 0x0000ffff;
export const DPI_MARK_BT           = 0x40000000;

/* Routing tables 120..149 avoid iptv-v2 (108) and system tables (0, 253, 254, 255).
 * Rule prefs 14050..15049 sit strictly AFTER transparent proxies (PassWall/Nikki 100,
 * OpenClash 9999) and IPTV v2 (10000), and BEFORE main (32766).
 */
export const MWAN_TABLE_MIN        = 120;
export const MWAN_TABLE_MAX        = 149;
export const MWAN_RULE_MAIN_PREF   = 14050;
export const MWAN_RULE_OIF_BASE    = 14060;
export const MWAN_RULE_SRC_BASE    = 14080;
export const MWAN_RULE_PREF_BASE   = 15000;
export const MWAN_LEGACY_RULE_MIN  = 1050;
export const MWAN_LEGACY_RULE_MAX  = 1150;
export const MWAN_MAIN_ROUTE_PROTO = 96;
export const IPTV_V2_RESERVED_TBL  = 108;
export const IPTV_DEFAULT_REQOPTS  = '1 3 6 15 28 33 121 249';

/* AN7581 FE hardware limits (fe_priv.h). */
export const FE_SOURCE_MACS_MAX    = 15;
export const FE_EIF_MAX            = 32;
export const FE_EIF_TUNNEL_RESERVE = 8;
export const FE_EIF_USABLE_MAX     = FE_EIF_MAX - FE_EIF_TUNNEL_RESERVE;
export const FE_MAX_VLAN_TAGS      = 2;

export const MANAGED_TAG           = '_airoha_mwan';
export const MANAGED_PREFIX        = 'mwan_';
export const STATE_DIR             = '/var/run/airoha-multiwan';
export const BACKUP_DIR            = '/etc/airoha-multiwan';
export const SNAPSHOT_PATH         = '/etc/airoha-multiwan/snapshot.json';
export const TRACKD_STATE_PATH     = '/var/run/airoha-multiwan/state.json';
export const TELEMETRY_PATH        = '/var/run/airoha-multiwan/telemetry.json';
export const AUTOPILOT_PERSIST_PATH = '/etc/airoha-multiwan/autopilot.json';
export const AUTOPILOT_RUNTIME_PATH = '/var/run/airoha-multiwan/autopilot_runtime.json';
export const VALID_UI_MODES        = ['scene', 'pro'];
export const VALID_SCENE_PRESETS   = ['smart_agg', 'isp_direct', 'gaming_lowlat', 'active_standby', 'overflow_auto', 'custom'];
export const VALID_AUTOPILOT_MODES = ['auto', 'suggest'];
/* Standalone table inet airoha_mwan MUST live outside /etc/nftables.d/ because fw4
 * includes /etc/nftables.d/*.nft inside `table inet fw4 { ... }`.
 */
export const NFT_INCLUDE_PATH      = '/var/run/airoha-multiwan/ruleset.nft';
export const LEGACY_NFT_PATH       = '/etc/nftables.d/80-airoha-multiwan.nft';

export const VALID_SVC_TYPES       = ['internet', 'iptv', 'voip', 'other'];
export const VALID_SVC_MODES       = ['bridge', 'pppoe', 'dhcp', 'static', 'existing', 'iptv_v2'];
export const EXISTING_WAN_PROTOS   = ['pppoe', 'dhcp', 'static', 'pppoa', 'pptp', 'l2tp', 'wwan', 'qmi', 'mbim', 'ncm', 'modemmanager', '3g', 'wireguard'];
export const IMPORTABLE_WAN_PROTOS = ['pppoe', 'dhcp', 'static'];
export const VALID_CLIENTID_MODES  = ['auto', 'clone_mac', 'hardware', 'custom', 'none'];
export const VALID_POOL_POLICIES   = ['src_dst_sticky', 'src_sticky', 'pcc_src_dst', 'per_conn', 'overflow', 'failover', 'lowest_latency', 'balanced'];
export const VALID_OVERFLOW_DIRS   = ['any', 'rx', 'tx'];
export const VALID_ON_OFFLINE      = ['fallback', 'reject'];
export const VALID_RULE_FAMILIES   = ['ipv4', 'ipv6', 'both'];
export const VALID_RULE_PROTOS     = ['any', 'tcp', 'udp', 'tcpudp', 'icmp'];
export const VALID_ISPS            = ['ct', 'cu', 'cm', 'cernet', 'cn'];

export function normalize_pool_policy(p) {
	return (p == 'balanced') ? 'per_conn' : (p || 'failover');
}

export function is_sticky_pool_policy(p) {
	let np = normalize_pool_policy(p);
	return np == 'src_dst_sticky' || np == 'src_sticky';
}

export function valid_fwmark_val(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	let n = null;
	if (match(s, /^0[xX][0-9a-fA-F]{1,8}$/))
		n = hex(substr(s, 2));
	else if (match(s, /^[0-9]{1,10}$/))
		n = int(s);
	else
		return null;
	if (n == null || n <= 0 || n > 0x0000ffff)
		return null;
	return sprintf('0x%x', n);
}

export function as_list(v) {
	if (type(v) == 'array')
		return v;
	if (type(v) == 'string' && v != '')
		return [v];
	return [];
}

export function is_truthy(v) {
	if (v === true || v === 1)
		return true;
	let s = lc(trim('' + (v ?? '')));
	return s == '1' || s == 'true' || s == 'yes' || s == 'on';
}

export function clamp_int(v, lo, hi, defval) {
	let s = trim('' + (v ?? ''));
	if (!match(s, /^-?[0-9]+$/))
		return defval;
	let n = int(s);
	if (n < lo)
		return lo;
	if (n > hi)
		return hi;
	return n;
}

export function valid_id(val) {
	let s = trim('' + (val ?? ''));
	return match(s, /^[a-z][a-z0-9_]{0,19}$/) ? s : null;
}

export function valid_iface_name(val) {
	let s = trim('' + (val ?? ''));
	return match(s, /^[a-zA-Z0-9][a-zA-Z0-9._-]{0,14}$/) ? s : null;
}

export function valid_vid(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return null;
	if (!match(s, /^[0-9]+$/))
		return null;
	let n = int(s);
	return (n >= 1 && n <= 4094) ? n : null;
}

export function valid_pcp(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	return match(s, /^[0-7]$/) ? s : null;
}

export function valid_mac(val) {
	let s = lc(trim('' + (val ?? '')));
	if (!match(s, /^[0-9a-f]{2}(:[0-9a-f]{2}){5}$/))
		return null;
	if (s == '00:00:00:00:00:00' || s == 'ff:ff:ff:ff:ff:ff')
		return null;
	/* Reject multicast MACs (LSB of first octet set). */
	let first = hex(substr(s, 0, 2));
	if ((first & 1) != 0)
		return null;
	return s;
}

export function valid_ipv4(val) {
	let s = trim('' + (val ?? ''));
	let m = match(s, /^([0-9]+)\.([0-9]+)\.([0-9]+)\.([0-9]+)$/);
	if (!m)
		return null;
	for (let i = 1; i <= 4; i++) {
		if (length(m[i]) > 3 || (length(m[i]) > 1 && substr(m[i], 0, 1) == '0'))
			return null;
		let oct = int(m[i]);
		if (oct < 0 || oct > 255)
			return null;
	}
	return s;
}

export function valid_ipv4_cidr(val) {
	let s = trim('' + (val ?? ''));
	let p = split(s, '/');
	if (length(p) == 1)
		return valid_ipv4(p[0]);
	if (length(p) != 2)
		return null;
	let ip = valid_ipv4(p[0]);
	if (!ip || !match(p[1], /^[0-9]+$/))
		return null;
	let plen = int(p[1]);
	if (plen < 0 || plen > 32)
		return null;
	return ip + '/' + plen;
}

export function valid_ipv6(val) {
	let s = trim('' + (val ?? ''));
	if (s == '' || length(s) > 45 || index(s, ':') < 0)
		return null;
	if (!match(s, /^[0-9a-fA-F:]+$/))
		return null;
	if (index(s, ':::') >= 0)
		return null;
	let dbl = split(s, '::');
	if (length(dbl) > 2)
		return null;
	let groups = 0;
	for (let half in dbl) {
		if (half == '')
			continue;
		let parts = split(half, ':');
		for (let g in parts) {
			if (g == '' || length(g) > 4 || !match(g, /^[0-9a-fA-F]{1,4}$/))
				return null;
			groups++;
		}
	}
	if (length(dbl) == 1 && groups != 8)
		return null;
	if (length(dbl) == 2 && groups >= 8)
		return null;
	return lc(s);
}

export function valid_ipv6_cidr(val) {
	let s = trim('' + (val ?? ''));
	let p = split(s, '/');
	if (length(p) == 1)
		return valid_ipv6(p[0]);
	if (length(p) != 2)
		return null;
	let ip = valid_ipv6(p[0]);
	if (!ip || !match(p[1], /^[0-9]+$/))
		return null;
	let plen = int(p[1]);
	if (plen < 0 || plen > 128)
		return null;
	return ip + '/' + plen;
}

export function valid_port_spec(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	let out = [];
	for (let tok in split(s, /[ \t,]+/)) {
		if (tok == '')
			continue;
		let r = match(tok, /^([0-9]+)-([0-9]+)$/);
		if (r) {
			let a = int(r[1]), b = int(r[2]);
			if (a < 1 || b > 65535 || a > b)
				return null;
			push(out, sprintf('%d-%d', a, b));
		} else if (match(tok, /^[0-9]+$/)) {
			let p = int(tok);
			if (p < 1 || p > 65535)
				return null;
			push(out, sprintf('%d', p));
		} else {
			return null;
		}
	}
	return length(out) > 0 ? join(', ', out) : null;
}

export function valid_table_id(val) {
	let s = trim('' + (val ?? ''));
	if (!match(s, /^[0-9]+$/))
		return null;
	let n = int(s);
	if (n == IPTV_V2_RESERVED_TBL || n < MWAN_TABLE_MIN || n > MWAN_TABLE_MAX)
		return null;
	return n;
}

export function valid_mark_id(val) {
	let s = trim('' + (val ?? ''));
	if (!match(s, /^[0-9]+$/))
		return null;
	let n = int(s);
	return (n >= MWAN_MARK_MIN && n <= MWAN_MARK_MAX) ? n : null;
}

export function valid_probe_target(val) {
	let s = trim('' + (val ?? ''));
	if (s == '' || length(s) > 128)
		return null;
	if (valid_ipv4(s) || valid_ipv6(s))
		return s;
	/* Accept safe hostname or host:port for TCP/DNS probe without shell metachars. */
	let m = match(s, /^([a-zA-Z0-9.-]+)(:([0-9]+))?$/);
	if (!m)
		return null;
	let host = m[1];
	if (substr(host, 0, 1) == '-' || substr(host, 0, 1) == '.' || index(host, '..') >= 0)
		return null;
	if (m[3] != null && m[3] != '') {
		let p = int(m[3]);
		if (p < 1 || p > 65535)
			return null;
	}
	return s;
}

export function ascii_to_hex(val) {
	let s = '' + (val ?? '');
	let out = [];
	for (let i = 0; i < length(s); i++)
		push(out, sprintf('%02x', ord(s, i)));
	return join('', out);
}

export function normalize_hex(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	/* Strip optional Option 60 prefix (e.g. 0x3c: or 60:) when pasted from captures. */
	let pfx = match(s, /^(0[xX]3[cC]|60):(.*)$/);
	if (pfx)
		s = trim(pfx[2]);
	s = replace(s, /^0[xX]/, '');
	s = replace(s, /[: \t-]+/g, '');
	if (s == '' || (length(s) % 2) != 0 || length(s) > 512)
		return null;
	if (!match(s, /^[0-9a-fA-F]+$/))
		return null;
	return lc(s);
}

export function valid_vendorid(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	if (length(s) > 128)
		return null;
	for (let i = 0; i < length(s); i++) {
		let c = ord(s, i);
		if (c < 0x20 || c > 0x7e)
			return null;
		let ch = substr(s, i, 1);
		if (ch == "'" || ch == '"' || ch == '`' || ch == '\\' || ch == '$')
			return null;
	}
	return s;
}

export function valid_dhcp_hostname(val) {
	let s = trim('' + (val ?? ''));
	if (s == '' || s == '*')
		return s;
	if (length(s) > 63 || !match(s, /^[a-zA-Z0-9][a-zA-Z0-9._-]{0,62}$/))
		return null;
	return s;
}

export function valid_reqopts(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	let out = [];
	let seen = {};
	for (let tok in split(s, /[ \t,]+/)) {
		if (tok == '')
			continue;
		if (!match(tok, /^[0-9]+$/))
			return null;
		let n = int(tok);
		if (n < 1 || n > 254)
			return null;
		let k = '' + n;
		if (!exists(seen, k)) {
			seen[k] = true;
			push(out, k);
		}
	}
	return join(' ', out);
}

export function valid_customroutes(val) {
	let s = trim('' + (val ?? ''));
	if (s == '')
		return '';
	let out = [];
	let seen = {};
	for (let tok in split(s, /[ \t,]+/)) {
		if (tok == '')
			continue;
		if (index(tok, '/') < 0)
			return null;
		let c = valid_ipv4_cidr(tok);
		if (!c)
			return null;
		if (!exists(seen, c)) {
			seen[c] = true;
			push(out, c);
		}
	}
	return join(' ', out);
}

/**
 * Resolve OpenWrt proto_dhcp Option 61 (clientid / sendclientid) settings.
 * Modern OpenWrt defaults to RFC4361 ff<IAID><DUID> when dhcp_default_duid exists,
 * which breaks MAC-bound IPTV & ISP IPoE DHCP unless explicitly overridden.
 */
export function build_dhcp_clientid(mode, raw_clientid, macaddr, svc_type) {
	let m = mode || 'auto';
	let raw = trim('' + (raw_clientid ?? ''));
	let mac = valid_mac(macaddr || '');

	if (m == 'none')
		return { ok: true, clientid: '', sendclientid: 'none' };
	if (m == 'hardware')
		return { ok: true, clientid: '', sendclientid: 'hardware' };
	if (m == 'custom') {
		if (raw == '')
			return { ok: false, error: 'Custom Option 61 clientid cannot be empty' };
		let hx = normalize_hex(raw);
		return { ok: true, clientid: hx != null ? hx : ascii_to_hex(raw), sendclientid: '' };
	}
	if (m == 'clone_mac') {
		if (mac)
			return { ok: true, clientid: '01' + replace(mac, /:/g, ''), sendclientid: '' };
		return { ok: true, clientid: '', sendclientid: 'hardware' };
	}
	/* mode == 'auto' */
	if (raw != '') {
		let hx = normalize_hex(raw);
		return { ok: true, clientid: hx != null ? hx : ascii_to_hex(raw), sendclientid: '' };
	}
	if (mac)
		return { ok: true, clientid: '01' + replace(mac, /:/g, ''), sendclientid: '' };
	if (svc_type == 'iptv')
		return { ok: true, clientid: '', sendclientid: 'hardware' };
	return { ok: true, clientid: '', sendclientid: '' };
}

export function mark_value(mark_id) {
	return (int(mark_id) & 0xff) << MWAN_MARK_SHIFT;
}

export function mark_hex(mark_id) {
	return sprintf('0x%08x', mark_value(mark_id));
}

/**
 * Derive a deterministic, unique macvlan MAC sharing the parent physical port's
 * 3-byte OUI (required by AN7581 FE REG_FE_WAN/LAN_MAC_H + LMIN..LMAX hardware
 * ingress classification and dynamic IPv6 UPDMEM slots 5..14).
 */
export function derive_parent_oui_mac(parent_mac, used_macs) {
	let pm = valid_mac(parent_mac || '');
	if (!pm)
		return '';
	let octs = split(pm, ':');
	if (length(octs) != 6)
		return '';
	let lo24 = (hex(octs[3]) << 16) | (hex(octs[4]) << 8) | hex(octs[5]);
	let used = used_macs || {};
	for (let step = 1; step <= 64; step++) {
		let cand_lo = (lo24 + step) & 0xffffff;
		let cand = sprintf('%s:%s:%s:%02x:%02x:%02x',
			octs[0], octs[1], octs[2],
			(cand_lo >> 16) & 0xff, (cand_lo >> 8) & 0xff, cand_lo & 0xff);
		if (cand != pm && !exists(used, cand))
			return cand;
	}
	return '';
}

export function present_lan_ports() {
	let ports = [];
	let seen = {};
	let raw_board = readfile('/etc/board.json');
	if (raw_board) {
		try {
			let b = json(raw_board);
			let bports = (b && b.network && b.network.lan && type(b.network.lan.ports) == 'array')
				? b.network.lan.ports : [];
			for (let bp in bports) {
				let p = trim('' + (bp ?? ''));
				if (match(p, /^lan[1-8]$/) && !exists(seen, p) && access('/sys/class/net/' + p, 'r')) {
					seen[p] = true;
					push(ports, p);
				}
			}
		} catch (e) {}
	}
	if (length(ports) == 0) {
		for (let p in ['lan1', 'lan2', 'lan3', 'lan4', 'lan5', 'lan6', 'lan7', 'lan8']) {
			if (access('/sys/class/net/' + p, 'r'))
				push(ports, p);
		}
	}
	return length(ports) > 0 ? ports : ['lan1', 'lan2', 'lan3', 'lan4'];
}

export function inspect_iptv_v2(u) {
	let res = {
		installed: false,
		mode: 'off',
		upstream_tagged: true,
		upstream_vid: null,
		mcast_vid: null,
		downstream_ports: []
	};
	if (!u)
		return res;
	let loaded = u.load('airoha_iptv');
	if (!loaded)
		return res;
	res.installed = true;
	let g = u.get_all('airoha_iptv', 'global') || {};
	let up = u.get_all('airoha_iptv', 'uplink') || {};
	res.mode = (up.mode && up.mode != 'off') ? up.mode : (g.mode || 'off');
	res.upstream_tagged = is_truthy(up.upstream_tagged ?? '1');
	res.upstream_vid = res.upstream_tagged ? (valid_vid(up.upstream_vid) ?? valid_vid(g.service_vlan)) : null;
	res.mcast_vid = valid_vid(up.mcast_vid) ?? valid_vid(g.mcast_vlan);
	let dp = as_list(up.lan_ports || up.downstream_ports);
	if (length(dp) == 0 && g.service_port && trim('' + g.service_port) != '')
		dp = [trim('' + g.service_port)];
	res.downstream_ports = dp;
	return res;
}

export function inspect_pon_bridge(u) {
	let res = { installed: false, enabled: false };
	if (!u)
		return res;
	if (!u.load('airoha_pon_bridge'))
		return res;
	res.installed = true;
	let g = u.get_all('airoha_pon_bridge', 'global') || {};
	res.enabled = is_truthy(g.enabled ?? '0');
	return res;
}

export function inspect_qos_v2(u) {
	let res = {
		installed: false,
		enabled: false,
		dpi_enabled: false,
		mark_mask: '0xff000000'
	};
	if (!u)
		return res;
	let loaded = u.load('airoha_qos');
	if (!loaded)
		return res;
	res.installed = true;
	let g = u.get_all('airoha_qos', 'global') || {};
	let d = u.get_all('airoha_qos', 'dpi') || {};
	res.enabled = is_truthy(g.enabled ?? '0');
	res.dpi_enabled = is_truthy(d.enabled ?? '0');
	return res;
}

/**
 * Inspect unmanaged /etc/config/network devices for bridges enslaving WAN devices
 * or differently-named 802.1Q VLAN devices that would trigger netifd DEVICE_CLAIM_FAILED.
 */
export function inspect_unmanaged_network(u) {
	let res = {
		bridged_ports: {},
		vlan_by_key: {},
		existing_vlans: {},
		managed_bridges: {}
	};
	if (!u)
		return res;
	let loaded = u.load('network');
	if (!loaded)
		return res;
	u.foreach('network', 'device', function(s) {
		let sec = s['.name'] || '';
		let is_managed = (s[MANAGED_TAG] == '1' || substr(sec, 0, length(MANAGED_PREFIX)) == MANAGED_PREFIX);
		let dname = trim('' + (s.name || ''));
		if (is_managed) {
			if (s.type == 'bridge' && dname != '')
				res.managed_bridges[dname] = true;
			return;
		}
		if (s.type == 'bridge' && dname != '') {
			for (let p in as_list(s.ports)) {
				let pn = trim('' + p);
				if (pn == '')
					continue;
				/* br-lan's physical lan1..lan8 ports are auto-detached by multiwan; any other port in br-lan or any port in another unmanaged bridge is a real conflict. */
				if (dname == 'br-lan' && match(pn, /^lan[1-8]$/))
					continue;
				res.bridged_ports[pn] = dname;
			}
		} else if (s.type == '8021q' && dname != '') {
			let parent = trim('' + (s.ifname || ''));
			let vid = valid_vid(s.vid);
			if (parent != '' && vid != null) {
				let canon = sprintf('%s.%d', parent, vid);
				res.existing_vlans[dname] = { parent: parent, vid: vid };
				if (dname != canon)
					res.vlan_by_key[sprintf('%s:%d', parent, vid)] = dname;
			}
		}
	});
	return res;
}

/**
 * Discover existing unmanaged OpenWrt WAN interfaces in /etc/config/network so users can
 * echo, zero-drop bind (mode='existing'), or import them without re-entering dial settings.
 * Never returns plaintext PPPoE passwords.
 */
export function discover_existing_wans(u, netifd, cfg) {
	let list = [];
	let by_iface = {};
	if (!u)
		return { list: list, by_iface: by_iface };

	let nf = netifd || {};
	let bound_by_iface = {};
	let replaced_by_iface = {};
	for (let s in ((cfg && cfg.services) || [])) {
		if (s.mode == 'existing' && s.bind_iface && s.bind_iface != '')
			bound_by_iface[s.bind_iface] = s.id;
		if (s.mode != 'existing' && s.replace_iface && s.replace_iface != '')
			replaced_by_iface[s.replace_iface] = s.id;
	}

	let wan_zone_nets = {};
	if (u.load('firewall')) {
		u.foreach('firewall', 'zone', function(z) {
			if (z.name == 'wan') {
				for (let n in as_list(z.network))
					wan_zone_nets[trim('' + n)] = true;
			}
		});
	}

	let dev_info = {};
	let raw_ifaces = [];
	let v6_by_parent = {};
	let v6_by_dev = {};
	if (u.load('network')) {
		u.foreach('network', 'device', function(d) {
			let dname = trim('' + (d.name || ''));
			if (dname == '')
				return;
			dev_info[dname] = {
				type: trim('' + (d.type || '')),
				ifname: trim('' + (d.ifname || '')),
				vid: valid_vid(d.vid),
				macaddr: trim('' + (d.macaddr || ''))
			};
		});
		u.foreach('network', 'interface', function(s) {
			let sec = s['.name'] || '';
			if (sec == '')
				return;
			let proto = lc(trim('' + (s.proto || '')));
			let dev = trim('' + (s.device || s.ifname || ''));
			if (proto == 'dhcpv6' || proto == '6in4' || proto == '6rd' || proto == '6to4' || proto == 'dslite') {
				if (substr(dev, 0, 1) == '@')
					v6_by_parent[substr(dev, 1)] = sec;
				else if (dev != '')
					v6_by_dev[dev] = sec;
				return;
			}
			let raw_ip = s.ipaddr;
			let ip_str = (type(raw_ip) == 'array') ? '' : trim('' + (raw_ip ?? ''));
			let ip_complex = (type(raw_ip) == 'array') || (index(ip_str, '/') >= 0);
			push(raw_ifaces, {
				iface: sec,
				proto: proto,
				device: dev,
				has_device: trim('' + (s.device || '')) != '',
				disabled: is_truthy(s.disabled ?? '0'),
				managed: (s[MANAGED_TAG] == '1' || substr(sec, 0, length(MANAGED_PREFIX)) == MANAGED_PREFIX),
				ip4table: trim('' + (s.ip4table ?? '')),
				username: trim('' + (s.username ?? '')),
				ipaddr: ip_str,
				ipaddr_complex: ip_complex,
				netmask: trim('' + (s.netmask ?? '')),
				gateway: trim('' + (s.gateway ?? '')),
				mtu: trim('' + (s.mtu ?? '')),
				ipv6_cfg: trim('' + (s.ipv6 ?? '')),
				macaddr: trim('' + (s.macaddr ?? ''))
			});
		});
	}

	for (let r in raw_ifaces) {
		let ifn = r.iface;
		if (r.managed)
			continue;
		if (ifn == 'loopback' || ifn == 'lan' || r.device == 'lo' || r.device == 'br-lan')
			continue;
		if (substr(ifn, 0, 4) == 'iptv' || r.ip4table == ('' + IPTV_V2_RESERVED_TBL))
			continue;
		if (substr(r.device, 0, 1) == '@')
			continue;
		if (index(EXISTING_WAN_PROTOS, r.proto) < 0)
			continue;

		let bound_sid = bound_by_iface[ifn] || replaced_by_iface[ifn] || '';
		let bound_mode = exists(bound_by_iface, ifn) ? 'bind' : (exists(replaced_by_iface, ifn) ? 'import' : '');
		if (r.disabled && bound_sid == '')
			continue;

		let phys_uplink = r.device;
		let vid = null;
		let dmeta = (r.device != '' && exists(dev_info, r.device)) ? dev_info[r.device] : null;
		if (dmeta && dmeta.type == '8021q' && dmeta.ifname != '' && dmeta.vid != null) {
			phys_uplink = dmeta.ifname;
			vid = dmeta.vid;
		} else {
			let dm = match(r.device, /^([a-zA-Z0-9_-]+)\.([0-9]+)$/);
			if (dm) {
				let pv = valid_vid(dm[2]);
				if (pv != null) {
					phys_uplink = dm[1];
					vid = pv;
				}
			}
		}

		let iface6 = '';
		if (exists(nf, ifn + '_6'))
			iface6 = ifn + '_6';
		else if (exists(v6_by_parent, ifn))
			iface6 = v6_by_parent[ifn];
		else if (r.device != '' && exists(v6_by_dev, r.device))
			iface6 = v6_by_dev[r.device];

		let nif = nf[ifn] || null;
		let nif6 = (iface6 != '' && exists(nf, iface6)) ? nf[iface6] : null;
		let l3_dev = (nif && nif.l3_device != '') ? nif.l3_device
			: ((r.proto == 'pppoe') ? ('pppoe-' + ifn) : ((nif && nif.device != '') ? nif.device : r.device));
		let v6_a = (nif && nif.ipv6 != '') ? nif.ipv6 : '';
		let v6_b = (nif6 && nif6.ipv6 != '') ? nif6.ipv6 : '';
		let v6_addr = (v6_a != '' && substr(lc(v6_a), 0, 5) != 'fe80:') ? v6_a : (v6_b != '' ? v6_b : v6_a);
		let mac = r.macaddr != '' ? r.macaddr : ((dmeta && dmeta.macaddr != '') ? dmeta.macaddr : '');

		let item = {
			iface: ifn,
			iface6: iface6,
			proto: r.proto,
			device: r.device,
			l3_device: l3_dev,
			phys_uplink: phys_uplink,
			vid: vid,
			disabled: r.disabled,
			up: nif ? !!nif.up : false,
			ipv4: nif ? (nif.ipv4 || '') : '',
			ip4_addr: nif ? (nif.ip4_addr || '') : '',
			ipv6: v6_addr,
			gateway4: nif ? (nif.gateway4 || '') : '',
			gateway6: (nif && nif.gateway6 != '') ? nif.gateway6 : ((nif6 && nif6.gateway6 != '') ? nif6.gateway6 : ''),
			dns_servers: nif ? (nif.dns_servers || []) : [],
			uptime: nif ? (nif.uptime || 0) : 0,
			in_wan_zone: exists(wan_zone_nets, ifn),
			username: r.username,
			ipaddr_cfg: r.ipaddr_complex ? '' : r.ipaddr,
			netmask_cfg: r.netmask,
			gateway_cfg: r.gateway,
			ipv6_cfg: r.ipv6_cfg,
			mtu: r.mtu,
			macaddr: mac,
			importable: index(IMPORTABLE_WAN_PROTOS, r.proto) >= 0,
			editable: index(IMPORTABLE_WAN_PROTOS, r.proto) >= 0 && r.has_device && !r.ipaddr_complex && bound_mode != 'import',
			bound_service_id: bound_sid,
			bound_mode: bound_mode
		};
		push(list, item);
		by_iface[ifn] = item;
	}

	return { list: list, by_iface: by_iface };
}

export function load_config(u) {
	let cfg = {
		global: {
			enabled: false,
			uplink_dev: 'pon0',
			manage_firewall: true,
			probe_interval: 5,
			probe_timeout: 2,
			down_threshold: 3,
			up_threshold: 2,
			flush_hw_on_failover: true,
			recover_failback: true,
			allow_lan_lockout: false,
			default_pool: '',
			telemetry_interval: 2,
			proxy_compat: true,
			proxy_outbound_mark: '',
			proxy_outbound_target: '',
			p2p_accel_enabled: false,
			p2p_accel_pool: '',
			learn_enabled: true,
			learn_dpi_backfill: true,
			learn_slash24_promote: true,
			learn_elephant_p2p: true,
			learn_tcn_enabled: true,
			learn_tcn_finetune: true,
			learn_affinity_probe: false,
			learn_ignore: [],
			ui_mode: 'scene',
			scene_preset: 'smart_agg',
			autopilot_enabled: false,
			autopilot_mode: 'auto',
			autopilot_trial_hours: 72,
			autopilot_min_samples: 6,
			autopilot_min_adv_ms: 15,
			autopilot_probe_budget: 3,
			autopilot_max_rules: 32
		},
		services: [],
		port_binds: [],
		pools: [],
		rules: [],
		ipsets: []
	};
	if (!u)
		return cfg;

	u.load('airoha_multiwan');
	let g = u.get_all('airoha_multiwan', 'global') || {};
	cfg.global.enabled = is_truthy(g.enabled ?? '0');
	cfg.global.uplink_dev = valid_iface_name(g.uplink_dev) || 'pon0';
	cfg.global.manage_firewall = is_truthy(g.manage_firewall ?? '1');
	cfg.global.probe_interval = clamp_int(g.probe_interval ?? g.track_interval, 2, 300, 5);
	cfg.global.probe_timeout = clamp_int(g.probe_timeout, 1, 30, 2);
	cfg.global.down_threshold = clamp_int(g.down_threshold, 1, 20, 3);
	cfg.global.up_threshold = clamp_int(g.up_threshold, 1, 20, 2);
	cfg.global.flush_hw_on_failover = is_truthy(g.flush_hw_on_failover ?? '1');
	cfg.global.recover_failback = is_truthy(g.recover_failback ?? '1');
	cfg.global.allow_lan_lockout = is_truthy(g.allow_lan_lockout ?? '0');
	cfg.global.default_pool = trim('' + (g.default_pool || ''));
	cfg.global.telemetry_interval = clamp_int(g.telemetry_interval, 1, 10, 2);
	cfg.global.proxy_compat = is_truthy(g.proxy_compat ?? '1');
	cfg.global.proxy_outbound_mark = trim('' + (g.proxy_outbound_mark ?? ''));
	cfg.global.proxy_outbound_target = trim('' + (g.proxy_outbound_target ?? ''));
	cfg.global.p2p_accel_enabled = is_truthy(g.p2p_accel_enabled ?? '0');
	cfg.global.p2p_accel_pool = trim('' + (g.p2p_accel_pool ?? ''));
	cfg.global.learn_enabled = is_truthy(g.learn_enabled ?? '1');
	cfg.global.learn_dpi_backfill = is_truthy(g.learn_dpi_backfill ?? '1');
	cfg.global.learn_slash24_promote = is_truthy(g.learn_slash24_promote ?? '1');
	cfg.global.learn_elephant_p2p = is_truthy(g.learn_elephant_p2p ?? '1');
	cfg.global.learn_tcn_enabled = is_truthy(g.learn_tcn_enabled ?? '1');
	cfg.global.learn_tcn_finetune = is_truthy(g.learn_tcn_finetune ?? '1');
	cfg.global.learn_affinity_probe = is_truthy(g.learn_affinity_probe ?? '0');
	cfg.global.learn_ignore = as_list(g.learn_ignore);
	let uim = lc(trim('' + (g.ui_mode || 'scene')));
	cfg.global.ui_mode = (index(VALID_UI_MODES, uim) >= 0) ? uim : 'scene';
	let sp = lc(trim('' + (g.scene_preset || 'smart_agg')));
	cfg.global.scene_preset = (index(VALID_SCENE_PRESETS, sp) >= 0) ? sp : 'smart_agg';
	cfg.global.autopilot_enabled = is_truthy(g.autopilot_enabled ?? '0');
	let apm = lc(trim('' + (g.autopilot_mode || 'auto')));
	cfg.global.autopilot_mode = (index(VALID_AUTOPILOT_MODES, apm) >= 0) ? apm : 'auto';
	cfg.global.autopilot_trial_hours = clamp_int(g.autopilot_trial_hours, 0, 720, 72);
	cfg.global.autopilot_min_samples = clamp_int(g.autopilot_min_samples, 2, 50, 6);
	cfg.global.autopilot_min_adv_ms = clamp_int(g.autopilot_min_adv_ms, 5, 200, 15);
	cfg.global.autopilot_probe_budget = clamp_int(g.autopilot_probe_budget, 1, 10, 3);
	cfg.global.autopilot_max_rules = clamp_int(g.autopilot_max_rules, 4, 64, 32);

	u.foreach('airoha_multiwan', 'service', function(s) {
		let stype = s.type || 'internet';
		let is_intranet = (stype == 'iptv' || stype == 'voip');
		push(cfg.services, {
			id: s['.name'],
			enabled: is_truthy(s.enabled ?? '1'),
			name: trim('' + (s.name || s['.name'])),
			type: stype,
			mode: s.mode || 'pppoe',
			bind_iface: trim('' + (s.bind_iface ?? '')),
			replace_iface: trim('' + (s.replace_iface ?? '')),
			uplink_dev: trim('' + (s.uplink_dev ?? '')),
			vid: trim('' + (s.vid ?? '')),
			pcp: trim('' + (s.pcp ?? '')),
			macaddr: trim('' + (s.macaddr ?? '')),
			username: '' + (s.username ?? ''),
			password: '' + (s.password ?? ''),
			ipaddr: trim('' + (s.ipaddr ?? '')),
			netmask: trim('' + (s.netmask ?? '')),
			gateway: trim('' + (s.gateway ?? '')),
			dns: as_list(s.dns),
			split_dns: trim('' + (s.split_dns ?? '')),
			mtu: trim('' + (s.mtu ?? '')),
			ipv6: trim('' + (s.ipv6 ?? (is_intranet ? '0' : 'auto'))),
			defaultroute: is_truthy(s.defaultroute ?? (is_intranet ? '0' : '1')),
			peerdns: is_truthy(s.peerdns ?? (is_intranet ? '0' : '1')),
			dhcp_clientid_mode: trim('' + (s.dhcp_clientid_mode || 'auto')),
			dhcp_clientid: trim('' + (s.dhcp_clientid ?? '')),
			dhcp_vendorid: trim('' + (s.dhcp_vendorid ?? '')),
			dhcp_opt60_hex: trim('' + (s.dhcp_opt60_hex ?? '')),
			dhcp_hostname: trim('' + (s.dhcp_hostname ?? '')),
			dhcp_reqopts: trim('' + (s.dhcp_reqopts ?? ((stype == 'iptv' && (s.mode || 'pppoe') == 'dhcp') ? IPTV_DEFAULT_REQOPTS : ''))),
			dhcp_broadcast: is_truthy(s.dhcp_broadcast ?? '0'),
			dhcp_customroutes: trim('' + (s.dhcp_customroutes ?? '')),
			table_id: trim('' + (s.table_id ?? '')),
			mark_id: trim('' + (s.mark_id ?? '')),
			weight: clamp_int(s.weight, 1, 100, 1),
			priority: clamp_int(s.priority, 1, 1000, 10),
			down_mbps: clamp_int(s.down_mbps, 0, 100000, 0),
			up_mbps: clamp_int(s.up_mbps, 0, 100000, 0),
			degraded_loss_pct: clamp_int(s.degraded_loss_pct, 1, 100, 20),
			degraded_latency_ms: clamp_int(s.degraded_latency_ms, 0, 5000, 150),
			isolate: is_truthy(s.isolate ?? '1'),
			probe_enabled: is_truthy(s.probe_enabled ?? (is_intranet ? '0' : '1')),
			probe_method: s.probe_method || 'ping',
			probe_targets: as_list(s.probe_targets)
		});
	});

	u.foreach('airoha_multiwan', 'port_bind', function(s) {
		push(cfg.port_binds, {
			id: s['.name'],
			port: trim('' + (s.port || s['.name'])),
			untagged: trim('' + (s.untagged || 'lan')),
			tagged: as_list(s.tagged),
			routed_subnet: trim('' + (s.routed_subnet ?? ''))
		});
	});

	u.foreach('airoha_multiwan', 'pool', function(s) {
		push(cfg.pools, {
			id: s['.name'],
			enabled: is_truthy(s.enabled ?? '1'),
			name: trim('' + (s.name || s['.name'])),
			policy: s.policy || 'failover',
			members: as_list(s.member),
			fallback: s.fallback || 'default',
			sticky_timeout: clamp_int(s.sticky_timeout, 30, 86400, 600),
			overflow_pct: clamp_int(s.overflow_pct, 30, 98, 80),
			overflow_dir: (index(VALID_OVERFLOW_DIRS, s.overflow_dir || 'any') >= 0) ? (s.overflow_dir || 'any') : 'any',
			latency_hysteresis_ms: clamp_int(s.latency_hysteresis_ms, 1, 500, 5)
		});
	});

	u.foreach('airoha_multiwan', 'rule', function(s) {
		push(cfg.rules, {
			id: s['.name'],
			enabled: is_truthy(s.enabled ?? '1'),
			name: trim('' + (s.name || s['.name'])),
			family: s.family || 'ipv4',
			in_port: trim('' + (s.in_port ?? '')),
			src_ip: trim('' + (s.src_ip ?? '')),
			src_mac: trim('' + (s.src_mac ?? '')),
			proto: s.proto || 'any',
			dst_port: trim('' + (s.dst_port ?? '')),
			dst_ip: trim('' + (s.dst_ip ?? '')),
			dst_ipset: trim('' + (s.dst_ipset ?? '')),
			match_app_cat: as_list(s.match_app_cat),
			match_apps: as_list(s.match_apps),
			match_domains: as_list(s.match_domains),
			match_isp: lc(trim('' + (s.match_isp ?? ''))),
			split_dns: is_truthy(s.split_dns ?? '1'),
			dom_timeout: clamp_int(s.dom_timeout, 60, 86400, 1800),
			match_p2p: is_truthy(s.match_p2p ?? '0'),
			target: trim('' + (s.target ?? '')),
			sticky: is_truthy(s.sticky ?? '1'),
			on_offline: (index(VALID_ON_OFFLINE, s.on_offline || 'fallback') >= 0) ? (s.on_offline || 'fallback') : 'fallback'
		});
	});

	u.foreach('airoha_multiwan', 'ipset', function(s) {
		push(cfg.ipsets, {
			id: s['.name'],
			enabled: is_truthy(s.enabled ?? '1'),
			name: trim('' + (s.name || s['.name'])),
			family: s.family || 'ipv4',
			entries: as_list(s.entry)
		});
	});

	return cfg;
}

export function is_route_mode(mode) {
	return mode == 'pppoe' || mode == 'dhcp' || mode == 'static' || mode == 'existing';
}

/**
 * Compile normalized multi-WAN & service config into an idempotent, pitfall-free
 * UCI/network/firewall plan with full conflict and AN7581 FE budget checks.
 */
export function compile_topology(raw_cfg, raw_env) {
	let env = raw_env || {};
	let present_ports = env.present_ports || present_lan_ports();
	let iptv_v2 = env.iptv_v2 || { installed: false, mode: 'off', upstream_vid: null, mcast_vid: null, downstream_ports: [] };
	let qos_v2 = env.qos_v2 || { installed: false, enabled: false, dpi_enabled: false };
	let pon_bridge = env.pon_bridge || { installed: false, enabled: false };
	let macvlan_hw_offload = !!env.macvlan_hw_offload;
	let has_kmod_macvlan = (env.has_kmod_macvlan !== false);
	let unmanaged_net = env.unmanaged_network || { bridged_ports: {}, vlan_by_key: {}, existing_vlans: {}, managed_bridges: {} };
	let existing_wans = (type(env.existing_wans) == 'object') ? env.existing_wans : null;
	let netdevs = (type(env.netdevs) == 'object') ? env.netdevs : null;
	let lan_bridge = env.lan_bridge || 'br-lan';

	let errors = [];
	let warnings = [];

	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let uplink_dev = valid_iface_name(g.uplink_dev) || 'pon0';
	let allow_lan_lockout = is_truthy(g.allow_lan_lockout ?? '0');

	if (is_truthy(g.enabled ?? '0') && pon_bridge.enabled) {
		push(warnings, {
			code: 'PON_BRIDGE_ACTIVE',
			message: 'Standalone luci-app-airoha-pon-bridge is enabled; disable it and manage L2 PON bridges inside Multi-WAN to avoid conflicting br-lan / pon0 orchestration'
		});
	}

	let svcs = [];
	let svc_by_id = {};
	let used_tables = {};
	let used_marks = {};
	let used_bind_ifaces = {};
	let replace_ifaces = [];
	let seen_replace_ifaces = {};

	/* 1. Validate services and reserve explicit table_id / mark_id. */
	for (let raw_s in (raw_cfg.services || [])) {
		let sid = valid_id(raw_s.id);
		if (!sid) {
			push(errors, { code: 'BAD_SERVICE_ID', message: sprintf('Invalid service id: %s', '' + (raw_s.id ?? '')) });
			continue;
		}
		if (exists(svc_by_id, sid)) {
			push(errors, { code: 'DUP_SERVICE_ID', message: sprintf('Duplicate service id: %s', sid) });
			continue;
		}
		let stype = (index(VALID_SVC_TYPES, raw_s.type) >= 0) ? raw_s.type : null;
		if (!stype) {
			push(errors, { code: 'BAD_SERVICE_TYPE', service: sid, message: sprintf('Service %s has invalid type: %s', sid, '' + raw_s.type) });
			continue;
		}
		let smode = (index(VALID_SVC_MODES, raw_s.mode) >= 0) ? raw_s.mode : null;
		if (!smode) {
			push(errors, { code: 'BAD_SERVICE_MODE', service: sid, message: sprintf('Service %s has invalid mode: %s', sid, '' + raw_s.mode) });
			continue;
		}
		let bind_iface = '';
		let replace_iface = '';
		let ew_info = null;
		if (smode == 'existing') {
			bind_iface = valid_iface_name(raw_s.bind_iface ?? '') || '';
			if (bind_iface == '' || bind_iface == 'lan' || bind_iface == 'loopback' ||
			    substr(bind_iface, 0, length(MANAGED_PREFIX)) == MANAGED_PREFIX) {
				push(errors, {
					code: 'BAD_BIND_IFACE',
					service: sid,
					message: sprintf('Existing-interface service %s requires a valid unmanaged OpenWrt WAN interface name (e.g. wan)', sid)
				});
				continue;
			}
			if (is_truthy(raw_s.enabled ?? '1')) {
				if (exists(used_bind_ifaces, bind_iface)) {
					push(errors, {
						code: 'DUP_BIND_IFACE',
						service: sid,
						iface: bind_iface,
						message: sprintf('OpenWrt interface %s is already bound by service %s', bind_iface, used_bind_ifaces[bind_iface])
					});
					continue;
				}
				used_bind_ifaces[bind_iface] = sid;
				if (existing_wans != null) {
					if (!exists(existing_wans, bind_iface)) {
						push(errors, {
							code: 'MISSING_BIND_IFACE',
							service: sid,
							iface: bind_iface,
							message: sprintf('Bound OpenWrt interface %s was not found in /etc/config/network (or is disabled/unsupported)', bind_iface)
						});
						continue;
					}
					ew_info = existing_wans[bind_iface];
				}
			} else if (existing_wans != null && exists(existing_wans, bind_iface)) {
				ew_info = existing_wans[bind_iface];
			}
		} else if (trim('' + (raw_s.replace_iface ?? '')) != '') {
			replace_iface = valid_iface_name(raw_s.replace_iface) || '';
			if (replace_iface == '' || replace_iface == 'lan' || replace_iface == 'loopback' ||
			    substr(replace_iface, 0, length(MANAGED_PREFIX)) == MANAGED_PREFIX) {
				push(errors, {
					code: 'BAD_REPLACE_IFACE',
					service: sid,
					message: sprintf('Service %s has invalid replace_iface: %s', sid, '' + raw_s.replace_iface)
				});
				continue;
			}
		}

		let svc_uplink_raw = trim('' + (raw_s.uplink_dev ?? ''));
		let svc_uplink = (smode == 'existing' && ew_info && ew_info.phys_uplink != '') ? ew_info.phys_uplink : uplink_dev;
		if (smode != 'existing' && svc_uplink_raw != '') {
			svc_uplink = valid_iface_name(svc_uplink_raw);
			if (!svc_uplink) {
				push(errors, { code: 'BAD_UPLINK_DEV', service: sid, message: sprintf('Service %s has invalid uplink_dev: %s', sid, svc_uplink_raw) });
				continue;
			}
		}
		if (netdevs != null && is_truthy(raw_s.enabled ?? '1') && smode != 'iptv_v2' && smode != 'existing' && !exists(netdevs, svc_uplink)) {
			push(errors, {
				code: 'UPLINK_DEV_MISSING',
				service: sid,
				uplink_dev: svc_uplink,
				message: sprintf('Service %s uplink device %s does not exist in /sys/class/net (would fail with DEVICE_CLAIM_FAILED)', sid, svc_uplink)
			});
			continue;
		}
		let vid_raw = trim('' + (raw_s.vid ?? ''));
		let vid = (smode == 'existing' && ew_info) ? ew_info.vid : null;
		if (smode != 'existing' && vid_raw != '') {
			vid = valid_vid(vid_raw);
			if (vid == null) {
				push(errors, { code: 'BAD_VID', service: sid, message: sprintf('Service %s has invalid VLAN ID: %s', sid, vid_raw) });
				continue;
			}
		}
		let pcp = valid_pcp(raw_s.pcp ?? '');
		if (pcp == null) {
			push(errors, { code: 'BAD_PCP', service: sid, message: sprintf('Service %s has invalid 802.1p PCP: %s', sid, '' + raw_s.pcp) });
			continue;
		}
		let mac = '';
		if (trim('' + (raw_s.macaddr ?? '')) != '') {
			mac = valid_mac(raw_s.macaddr);
			if (!mac) {
				push(errors, { code: 'BAD_MAC', service: sid, message: sprintf('Service %s has invalid MAC address: %s', sid, '' + raw_s.macaddr) });
				continue;
			}
		}

		let is_intranet = (stype == 'iptv' || stype == 'voip');
		let defaultroute = is_truthy(raw_s.defaultroute ?? (is_intranet ? '0' : '1'));
		let peerdns = is_truthy(raw_s.peerdns ?? (is_intranet ? '0' : '1'));
		let eff_ipv6 = trim('' + (raw_s.ipv6 ?? (is_intranet ? '0' : 'auto')));
		let probe_enabled = is_truthy(raw_s.probe_enabled ?? (is_intranet ? '0' : '1'));

		let dhcp_clientid_mode = trim('' + (raw_s.dhcp_clientid_mode || 'auto'));
		let dhcp_clientid = trim('' + (raw_s.dhcp_clientid ?? ''));
		let dhcp_vendorid = '';
		let dhcp_opt60_hex = '';
		let dhcp_hostname = '';
		let dhcp_reqopts = '';
		let dhcp_broadcast = is_truthy(raw_s.dhcp_broadcast ?? '0');
		let dhcp_customroutes = '';
		let cid_resolved = { ok: true, clientid: '', sendclientid: '' };

		if (smode == 'dhcp') {
			if (index(VALID_CLIENTID_MODES, dhcp_clientid_mode) < 0) {
				push(errors, { code: 'BAD_DHCP_CLIENTID_MODE', service: sid, message: sprintf('Service %s has invalid dhcp_clientid_mode: %s', sid, dhcp_clientid_mode) });
				continue;
			}
			cid_resolved = build_dhcp_clientid(dhcp_clientid_mode, dhcp_clientid, mac, stype);
			if (!cid_resolved.ok) {
				push(errors, { code: 'BAD_DHCP_CLIENTID', service: sid, message: sprintf('Service %s: %s', sid, cid_resolved.error) });
				continue;
			}
			if (trim('' + (raw_s.dhcp_vendorid ?? '')) != '') {
				dhcp_vendorid = valid_vendorid(raw_s.dhcp_vendorid);
				if (dhcp_vendorid == null) {
					push(errors, { code: 'BAD_DHCP_VENDORID', service: sid, message: sprintf('Service %s has invalid Option 60 vendorid', sid) });
					continue;
				}
			}
			if (trim('' + (raw_s.dhcp_opt60_hex ?? '')) != '') {
				dhcp_opt60_hex = normalize_hex(raw_s.dhcp_opt60_hex);
				if (dhcp_opt60_hex == null) {
					push(errors, { code: 'BAD_DHCP_OPT60_HEX', service: sid, message: sprintf('Service %s Option 60 hex must be even-length hex bytes', sid) });
					continue;
				}
			}
			if (trim('' + (raw_s.dhcp_hostname ?? '')) != '') {
				dhcp_hostname = valid_dhcp_hostname(raw_s.dhcp_hostname);
				if (dhcp_hostname == null) {
					push(errors, { code: 'BAD_DHCP_HOSTNAME', service: sid, message: sprintf('Service %s has invalid Option 12 hostname: %s', sid, '' + raw_s.dhcp_hostname) });
					continue;
				}
			}
			let req_raw = (raw_s.dhcp_reqopts != null)
				? trim('' + raw_s.dhcp_reqopts)
				: ((stype == 'iptv') ? IPTV_DEFAULT_REQOPTS : '');
			if (req_raw != '') {
				dhcp_reqopts = valid_reqopts(req_raw);
				if (dhcp_reqopts == null) {
					push(errors, { code: 'BAD_DHCP_REQOPTS', service: sid, message: sprintf('Service %s has invalid DHCP reqopts: %s', sid, req_raw) });
					continue;
				}
			}
			if (trim('' + (raw_s.dhcp_customroutes ?? '')) != '') {
				dhcp_customroutes = valid_customroutes(raw_s.dhcp_customroutes);
				if (dhcp_customroutes == null) {
					push(errors, { code: 'BAD_DHCP_CUSTOMROUTES', service: sid, message: sprintf('Service %s has invalid customroutes CIDR list: %s', sid, '' + raw_s.dhcp_customroutes) });
					continue;
				}
			}
		}

		let table_id = null;
		let mark_id = null;
		if (is_route_mode(smode)) {
			if (trim('' + (raw_s.table_id ?? '')) != '') {
				table_id = valid_table_id(raw_s.table_id);
				if (table_id == null) {
					push(errors, { code: 'BAD_TABLE_ID', service: sid, message: sprintf('Service %s table_id must be in %d..%d (108 reserved for IPTV v2)', sid, MWAN_TABLE_MIN, MWAN_TABLE_MAX) });
					continue;
				}
				if (exists(used_tables, '' + table_id)) {
					push(errors, { code: 'DUP_TABLE_ID', service: sid, message: sprintf('Duplicate routing table_id %d on service %s', table_id, sid) });
					continue;
				}
				used_tables['' + table_id] = sid;
			}
			if (trim('' + (raw_s.mark_id ?? '')) != '') {
				mark_id = valid_mark_id(raw_s.mark_id);
				if (mark_id == null) {
					push(errors, { code: 'BAD_MARK_ID', service: sid, message: sprintf('Service %s mark_id must be in %d..%d', sid, MWAN_MARK_MIN, MWAN_MARK_MAX) });
					continue;
				}
				if (exists(used_marks, '' + mark_id)) {
					push(errors, { code: 'DUP_MARK_ID', service: sid, message: sprintf('Duplicate mark_id %d on service %s', mark_id, sid) });
					continue;
				}
				used_marks['' + mark_id] = sid;
			}
			if (smode == 'static') {
				if (!valid_ipv4(raw_s.ipaddr) || !valid_ipv4(raw_s.netmask)) {
					push(errors, { code: 'BAD_STATIC_IP', service: sid, message: sprintf('Static service %s requires valid ipaddr and netmask', sid) });
					continue;
				}
				if (trim('' + (raw_s.gateway ?? '')) != '' && !valid_ipv4(raw_s.gateway)) {
					push(errors, { code: 'BAD_STATIC_GW', service: sid, message: sprintf('Static service %s has invalid gateway', sid) });
					continue;
				}
			}
		}

		let split_dns = '';
		if (trim('' + (raw_s.split_dns ?? '')) != '') {
			split_dns = valid_ipv4(raw_s.split_dns);
			if (!split_dns) {
				push(errors, { code: 'BAD_SPLIT_DNS', service: sid, message: sprintf('Service %s has invalid Split DNS IPv4: %s', sid, '' + raw_s.split_dns) });
				continue;
			}
		}

		let probes = [];
		for (let pt in as_list(raw_s.probe_targets)) {
			let v = valid_probe_target(pt);
			if (!v) {
				push(errors, { code: 'BAD_PROBE_TARGET', service: sid, message: sprintf('Service %s has invalid probe target: %s', sid, '' + pt) });
			} else {
				push(probes, v);
			}
		}

		let svc = {
			id: sid,
			enabled: is_truthy(raw_s.enabled ?? '1'),
			name: trim('' + (raw_s.name || sid)),
			type: stype,
			mode: smode,
			bind_iface: bind_iface,
			replace_iface: replace_iface,
			uplink_dev: svc_uplink,
			uplink_dev_raw: svc_uplink_raw,
			vid: vid,
			pcp: pcp,
			macaddr: mac,
			username: '' + (raw_s.username ?? ''),
			password: '' + (raw_s.password ?? ''),
			ipaddr: trim('' + (raw_s.ipaddr ?? '')),
			netmask: trim('' + (raw_s.netmask ?? '')),
			gateway: trim('' + (raw_s.gateway ?? '')),
			dns: as_list(raw_s.dns),
			split_dns: split_dns,
			mtu: trim('' + (raw_s.mtu ?? '')),
			ipv6: eff_ipv6,
			defaultroute: defaultroute,
			peerdns: peerdns,
			dhcp_clientid_mode: dhcp_clientid_mode,
			dhcp_clientid: dhcp_clientid,
			dhcp_clientid_hex: cid_resolved.clientid,
			dhcp_sendclientid: cid_resolved.sendclientid,
			dhcp_vendorid: dhcp_vendorid,
			dhcp_opt60_hex: dhcp_opt60_hex,
			dhcp_hostname: dhcp_hostname,
			dhcp_reqopts: dhcp_reqopts,
			dhcp_broadcast: dhcp_broadcast,
			dhcp_customroutes: dhcp_customroutes,
			table_id: table_id,
			mark_id: mark_id,
			weight: clamp_int(raw_s.weight, 1, 100, 1),
			priority: clamp_int(raw_s.priority, 1, 1000, 10),
			down_mbps: clamp_int(raw_s.down_mbps, 0, 100000, 0),
			up_mbps: clamp_int(raw_s.up_mbps, 0, 100000, 0),
			degraded_loss_pct: clamp_int(raw_s.degraded_loss_pct, 1, 100, 20),
			degraded_latency_ms: clamp_int(raw_s.degraded_latency_ms, 0, 5000, 150),
			isolate: is_truthy(raw_s.isolate ?? '1'),
			probe_enabled: probe_enabled,
			probe_method: raw_s.probe_method || 'ping',
			probe_targets: length(probes) > 0 ? probes : ['223.5.5.5', '119.29.29.29']
		};
		push(svcs, svc);
		svc_by_id[sid] = svc;
	}

	/* Auto-allocate table_id and mark_id for enabled/disabled route services missing them. */
	let next_tbl = MWAN_TABLE_MIN;
	let next_mark = MWAN_MARK_MIN;
	for (let s in svcs) {
		if (!is_route_mode(s.mode))
			continue;
		if (s.table_id == null) {
			while (next_tbl <= MWAN_TABLE_MAX && (next_tbl == IPTV_V2_RESERVED_TBL || exists(used_tables, '' + next_tbl)))
				next_tbl++;
			if (next_tbl > MWAN_TABLE_MAX) {
				push(errors, { code: 'TABLE_EXHAUSTED', service: s.id, message: 'No free routing table IDs left in 120..149' });
				continue;
			}
			s.table_id = next_tbl;
			used_tables['' + next_tbl] = s.id;
			next_tbl++;
		}
		if (s.mark_id == null) {
			while (next_mark <= MWAN_MARK_MAX && exists(used_marks, '' + next_mark))
				next_mark++;
			if (next_mark > MWAN_MARK_MAX) {
				push(errors, { code: 'MARK_EXHAUSTED', service: s.id, message: 'No free mark IDs left in 1..254' });
				continue;
			}
			s.mark_id = next_mark;
			used_marks['' + next_mark] = s.id;
			next_mark++;
		}
	}

	/* 2. Inspect IPTV v2 VLAN/port conflicts and identify physical LAN ports claimed as WAN uplinks. */
	let iptv_active = iptv_v2.installed && iptv_v2.mode && iptv_v2.mode != 'off';
	let wan_uplink_port_owners = {};
	for (let s in svcs) {
		if (!s.enabled || s.mode == 'iptv_v2')
			continue;
		if (index(present_ports, s.uplink_dev) >= 0) {
			wan_uplink_port_owners[s.uplink_dev] = wan_uplink_port_owners[s.uplink_dev] || [];
			push(wan_uplink_port_owners[s.uplink_dev], s.id);
		}
		if (s.mode != 'existing' && s.replace_iface != '' && !exists(seen_replace_ifaces, s.replace_iface)) {
			seen_replace_ifaces[s.replace_iface] = true;
			push(replace_ifaces, s.replace_iface);
		}
		if (iptv_active && s.mode != 'existing') {
			if (s.uplink_dev == uplink_dev && s.vid != null) {
				if (iptv_v2.upstream_vid != null && s.vid == iptv_v2.upstream_vid) {
					push(errors, {
						code: 'IPTV_V2_VID_CONFLICT',
						service: s.id,
						message: sprintf('Service %s VLAN %d conflicts with active IPTV v2 upstream_vid %d; set mode to iptv_v2 or change VLAN', s.id, s.vid, iptv_v2.upstream_vid)
					});
				}
				if (iptv_v2.mcast_vid != null && s.vid == iptv_v2.mcast_vid) {
					push(errors, {
						code: 'IPTV_V2_MCAST_VID_CONFLICT',
						service: s.id,
						message: sprintf('Service %s VLAN %d conflicts with active IPTV v2 mcast_vid %d', s.id, s.vid, iptv_v2.mcast_vid)
					});
				}
			}
			if (index(iptv_v2.downstream_ports || [], s.uplink_dev) >= 0) {
				push(errors, {
					code: 'IPTV_V2_UPLINK_PORT_CONFLICT',
					service: s.id,
					port: s.uplink_dev,
					message: sprintf('Service %s uses port %s as WAN uplink, which conflicts with active IPTV v2 downstream port', s.id, s.uplink_dev)
				});
			}
		}
	}

	/* 3. Validate physical port bindings (1 untagged + N tagged single-line multiplexing). */
	let bind_by_port = {};
	for (let pb in (raw_cfg.port_binds || [])) {
		let port = valid_iface_name(pb.port || pb.id);
		if (!port) {
			push(errors, { code: 'BAD_PORT', message: sprintf('Invalid port name: %s', '' + (pb.port || pb.id)) });
			continue;
		}
		if (exists(bind_by_port, port)) {
			push(errors, { code: 'DUP_PORT_BIND', port: port, message: sprintf('Duplicate port_bind entry for %s', port) });
			continue;
		}
		let untagged = trim('' + (pb.untagged || 'lan'));
		let raw_tagged = as_list(pb.tagged);
		if (exists(wan_uplink_port_owners, port)) {
			if (untagged != 'lan' || length(raw_tagged) > 0) {
				push(errors, {
					code: 'UPLINK_PORT_BIND_CONFLICT',
					port: port,
					message: sprintf('Port %s is already used as WAN uplink by service(s) %s; clear its LAN/bridge port binding or pick another port',
						port, join(', ', wan_uplink_port_owners[port]))
				});
			}
			continue;
		}
		let tagged_entries = [];
		let seen_dvid = {};

		if (untagged != 'lan') {
			let rm = match(untagged, /^routed:([a-z][a-z0-9_]{0,19})$/);
			if (rm) {
				let target_svc = svc_by_id[rm[1]];
				if (!target_svc || !target_svc.enabled || !is_route_mode(target_svc.mode)) {
					push(errors, { code: 'BAD_ROUTED_PORT_TARGET', port: port, message: sprintf('Port %s routed target %s is not an enabled routed service', port, rm[1]) });
				}
			} else {
				let target_svc = svc_by_id[untagged];
				if (!target_svc || !target_svc.enabled) {
					push(errors, { code: 'BAD_UNTAGGED_TARGET', port: port, message: sprintf('Port %s untagged binding references missing/disabled service %s', port, untagged) });
				} else if (target_svc.mode != 'bridge') {
					push(errors, { code: 'UNTAGGED_NOT_BRIDGE', port: port, message: sprintf('Port %s untagged service %s has mode=%s; use bridge mode for L2 pass-through or routed:%s for L3 port steering', port, untagged, target_svc.mode, untagged) });
				}
			}
		}

		for (let t in raw_tagged) {
			let tm = match(trim('' + t), /^([0-9]+):([a-z][a-z0-9_]{0,19})$/);
			if (!tm) {
				push(errors, { code: 'BAD_TAGGED_ENTRY', port: port, message: sprintf('Port %s invalid tagged mapping "%s" (expected <vid>:<service_id>)', port, '' + t) });
				continue;
			}
			let dvid = valid_vid(tm[1]);
			let tsid = tm[2];
			if (dvid == null) {
				push(errors, { code: 'BAD_TAGGED_VID', port: port, message: sprintf('Port %s invalid downstream VLAN %s', port, tm[1]) });
				continue;
			}
			if (exists(seen_dvid, '' + dvid)) {
				push(errors, { code: 'DUP_TAGGED_VID', port: port, message: sprintf('Port %s has duplicate downstream VLAN %d', port, dvid) });
				continue;
			}
			seen_dvid['' + dvid] = true;
			let tsvc = svc_by_id[tsid];
			if (!tsvc || !tsvc.enabled || tsvc.mode != 'bridge') {
				push(errors, { code: 'BAD_TAGGED_TARGET', port: port, message: sprintf('Port %s tagged VLAN %d target %s must be an enabled bridge service', port, dvid, tsid) });
				continue;
			}
			push(tagged_entries, { vid: dvid, service_id: tsid, dev: sprintf('%s.%d', port, dvid) });
		}

		if (iptv_active && index(iptv_v2.downstream_ports || [], port) >= 0 && untagged != 'lan') {
			push(warnings, {
				code: 'IPTV_V2_PORT_OVERLAP',
				port: port,
				message: sprintf('Port %s is also referenced by IPTV v2; verify no bridge conflict occurs', port)
			});
		}

		bind_by_port[port] = {
			port: port,
			untagged: untagged,
			tagged: tagged_entries,
			routed_subnet: trim('' + (pb.routed_subnet ?? ''))
		};
	}

	/* Compute remaining br-lan ports, auto-detaching Ethernet WAN uplink ports, and check LAN lockout guard. */
	let lan_ports = [];
	let wan_uplink_ports = [];
	let port_steering_auto = [];
	let bridge_members_by_svc = {};

	for (let p in present_ports) {
		if (exists(wan_uplink_port_owners, p)) {
			push(wan_uplink_ports, p);
			continue;
		}
		let b = bind_by_port[p];
		if (!b || b.untagged == 'lan') {
			push(lan_ports, p);
		} else {
			let rm = match(b.untagged, /^routed:([a-z][a-z0-9_]{0,19})$/);
			if (rm) {
				push(lan_ports, p);
				push(port_steering_auto, { port: p, service_id: rm[1] });
			} else {
				bridge_members_by_svc[b.untagged] = bridge_members_by_svc[b.untagged] || [];
				push(bridge_members_by_svc[b.untagged], { port: p, dev: p, tagged: false, vid: null });
			}
		}
		if (b && length(b.tagged) > 0) {
			for (let t in b.tagged) {
				bridge_members_by_svc[t.service_id] = bridge_members_by_svc[t.service_id] || [];
				push(bridge_members_by_svc[t.service_id], { port: p, dev: t.dev, tagged: true, vid: t.vid });
			}
		}
	}

	if (length(lan_ports) == 0 && !allow_lan_lockout) {
		push(errors, {
			code: 'LAN_LOCKOUT',
			message: 'At least one LAN port must remain attached to br-lan to prevent WebUI lockout (enable allow_lan_lockout to override)'
		});
	}

	/* 4. Group enabled services by (uplink_dev, VID) and compile pitfall-free netifd devices/interfaces. */
	let groups = {};
	let group_order = [];
	let existing_base_owners = {};
	let devices = [];
	let interfaces = [];
	let isolated_ports = [];
	let wan_iface_names = [];
	let macvlan_services = [];
	let service_meta = {};
	let created_devs = {};
	let used_br_names = {};
	let used_ppp_names = {};
	let used_mv_names = {};

	for (let s in svcs) {
		if (!s.enabled || s.mode == 'iptv_v2')
			continue;
		if (s.mode == 'existing') {
			let ew = (existing_wans && exists(existing_wans, s.bind_iface)) ? existing_wans[s.bind_iface] : null;
			let uses_pt = !!s.defaultroute;
			let bdev = ew ? (ew.device || '') : (s.uplink_dev_raw || '');
			let l3d = ew ? (ew.l3_device || ew.device || '') : '';
			let bproto = ew ? (ew.proto || '') : '';
			let phys_up = (ew && ew.phys_uplink != '') ? ew.phys_uplink : s.uplink_dev;
			if (bdev != '') {
				existing_base_owners[bdev] = existing_base_owners[bdev] || [];
				push(existing_base_owners[bdev], s.id);
			}
			if (ew && !ew.in_wan_zone && uses_pt) {
				push(warnings, {
					code: 'EXISTING_WAN_NOT_IN_FW_ZONE',
					service: s.id,
					iface: s.bind_iface,
					message: sprintf('Bound existing interface %s (%s) is not listed in firewall zone "wan"; verify NAT masquerading is configured for it', s.bind_iface, s.id)
				});
			}
			service_meta[s.id] = {
				id: s.id,
				name: s.name,
				type: s.type,
				mode: s.mode,
				is_existing: true,
				bind_iface: s.bind_iface,
				bind_proto: bproto,
				phys_uplink: phys_up,
				vid: ew ? ew.vid : s.vid,
				iface: s.bind_iface,
				iface6: ew ? (ew.iface6 || '') : '',
				device: bdev,
				l3_device: l3d,
				uplink_dev: bdev || phys_up,
				defaultroute: s.defaultroute,
				peerdns: s.peerdns,
				uses_policy_table: uses_pt,
				clientid: '',
				table_id: uses_pt ? s.table_id : null,
				mark_id: uses_pt ? s.mark_id : null,
				mark_hex: uses_pt ? mark_hex(s.mark_id) : '',
				uses_macvlan: false,
				accel_expected: 'hw_nat'
			};
			continue;
		}
		let vid_key = (s.vid != null) ? ('' + s.vid) : 'untagged';
		let gk = sprintf('%s:%s', s.uplink_dev, vid_key);
		if (!exists(groups, gk)) {
			groups[gk] = {
				key: gk,
				uplink_dev: s.uplink_dev,
				is_default_uplink: (s.uplink_dev == uplink_dev),
				vid_key: vid_key,
				vid: s.vid,
				bridges: [],
				routes: [],
				has_iptv: false
			};
			push(group_order, gk);
		}
		if (s.type == 'iptv')
			groups[gk].has_iptv = true;
		if (s.mode == 'bridge')
			push(groups[gk].bridges, s);
		else if (is_route_mode(s.mode))
			push(groups[gk].routes, s);
	}

	function add_device(sec_id, opts) {
		if (exists(created_devs, sec_id))
			return;
		created_devs[sec_id] = true;
		let d = { id: sec_id };
		for (let k in opts)
			d[k] = opts[k];
		d[MANAGED_TAG] = '1';
		push(devices, d);
	}

	function alloc_unique_netdev(base, used_map) {
		let cand = substr(base, 0, 15);
		if (!exists(used_map, cand)) {
			used_map[cand] = true;
			return cand;
		}
		for (let i = 1; i < 100; i++) {
			let suf = '' + i;
			let alt = substr(base, 0, 15 - length(suf)) + suf;
			if (!exists(used_map, alt)) {
				used_map[alt] = true;
				return alt;
			}
		}
		return cand;
	}

	function build_route_iface(rs, l2_dev) {
		let ifname = sprintf('%s%s', MANAGED_PREFIX, rs.id);
		let uses_policy_table = !!rs.defaultroute;
		let iface = {
			id: ifname,
			proto: rs.mode,
			device: l2_dev,
			auto: '1',
			metric: '' + (100 + rs.priority),
			defaultroute: rs.defaultroute ? '1' : '0',
			peerdns: rs.peerdns ? '1' : '0',
			[MANAGED_TAG]: '1'
		};
		if (uses_policy_table) {
			iface.ip4table = '' + rs.table_id;
			iface.ip6table = '' + rs.table_id;
		}
		let l3_dev = l2_dev;
		let iface6 = null;

		if (rs.mode == 'pppoe') {
			iface.username = rs.username;
			iface.password = rs.password;
			iface.ipv6 = rs.ipv6;
			if (rs.mtu != '')
				iface.mtu = rs.mtu;
			let def_ppp = 'pppoe-' + ifname;
			if (length(def_ppp) <= 15 && !exists(used_ppp_names, def_ppp)) {
				used_ppp_names[def_ppp] = true;
				l3_dev = def_ppp;
			} else {
				l3_dev = alloc_unique_netdev('ppp-' + rs.id, used_ppp_names);
				iface.pppname = l3_dev;
			}
		} else if (rs.mode == 'static') {
			iface.ipaddr = rs.ipaddr;
			iface.netmask = rs.netmask;
			if (rs.gateway != '')
				iface.gateway = rs.gateway;
			if (length(rs.dns) > 0)
				iface.dns = rs.dns;
			if (rs.mtu != '')
				iface.mtu = rs.mtu;
		} else if (rs.mode == 'dhcp') {
			if (rs.mtu != '')
				iface.mtu = rs.mtu;
			if (rs.dhcp_sendclientid != '')
				iface.sendclientid = rs.dhcp_sendclientid;
			else if (rs.dhcp_clientid_hex != '')
				iface.clientid = rs.dhcp_clientid_hex;
			if (rs.dhcp_opt60_hex != '')
				iface.sendopts = ['0x3c:' + rs.dhcp_opt60_hex];
			else if (rs.dhcp_vendorid != '')
				iface.vendorid = rs.dhcp_vendorid;
			if (rs.dhcp_hostname != '')
				iface.hostname = rs.dhcp_hostname;
			if (rs.dhcp_reqopts != '')
				iface.reqopts = rs.dhcp_reqopts;
			if (rs.dhcp_broadcast)
				iface.broadcast = '1';
			if (rs.dhcp_customroutes != '')
				iface.customroutes = rs.dhcp_customroutes;
			if (rs.ipv6 != '0' && rs.ipv6 != 'none') {
				let ifname6 = ifname + '_6';
				iface6 = {
					id: ifname6,
					proto: 'dhcpv6',
					device: l2_dev,
					auto: '1',
					reqaddress: 'try',
					reqprefix: 'auto',
					metric: '' + (100 + rs.priority),
					defaultroute: rs.defaultroute ? '1' : '0',
					peerdns: rs.peerdns ? '1' : '0',
					[MANAGED_TAG]: '1'
				};
				if (uses_policy_table)
					iface6.ip6table = '' + rs.table_id;
			}
		}
		return { iface: iface, iface6: iface6, ifname: ifname, l3_dev: l3_dev, uses_policy_table: uses_policy_table };
	}

	for (let gk in group_order) {
		let grp = groups[gk];
		let phys_up = grp.uplink_dev;
		let dev_slug = replace(phys_up, /[^a-zA-Z0-9]/g, '_');
		let base_dev = phys_up;

		/* Create uplink 802.1Q VLAN device once per (uplink_dev, VID), unless an already-active
		 * bound existing interface owns the canonical VLAN device.
		 */
		let existing_on_base = false;
		if (grp.vid != null) {
			base_dev = sprintf('%s.%d', phys_up, grp.vid);
			existing_on_base = exists(existing_base_owners, base_dev);
			let vk = sprintf('%s:%d', phys_up, grp.vid);
			if (unmanaged_net.vlan_by_key && exists(unmanaged_net.vlan_by_key, vk)) {
				push(errors, {
					code: 'UNMANAGED_VLAN_CONFLICT',
					uplink_dev: phys_up,
					vid: grp.vid,
					conflict_device: unmanaged_net.vlan_by_key[vk],
					message: sprintf('Unmanaged 802.1Q device %s already uses %s VLAN %d in /etc/config/network; delete or rename it to avoid DEVICE_CLAIM_FAILED',
						unmanaged_net.vlan_by_key[vk], phys_up, grp.vid)
				});
			}
			let vlan_already_present = existing_on_base &&
				((unmanaged_net.existing_vlans && exists(unmanaged_net.existing_vlans, base_dev)) ||
				 (netdevs && exists(netdevs, base_dev)));
			if (!vlan_already_present) {
				let pcp_opt = '';
				for (let s in [...grp.routes, ...grp.bridges]) {
					if (s.pcp != '') {
						pcp_opt = s.pcp;
						break;
					}
				}
				let vopts = {
					type: '8021q',
					ifname: phys_up,
					vid: '' + grp.vid,
					name: base_dev
				};
				if (pcp_opt != '')
					vopts.egress_qos_mapping = [sprintf('0:%s', pcp_opt)];
				let vsec = grp.is_default_uplink
					? sprintf('%sv_%d', MANAGED_PREFIX, grp.vid)
					: sprintf('%sv_%s_%d', MANAGED_PREFIX, dev_slug, grp.vid);
				add_device(vsec, vopts);
			}
		} else {
			existing_on_base = exists(existing_base_owners, base_dev);
		}

		/* Collect all downstream ports bound to bridge services in this (uplink_dev, VID) group. */
		let br_down_devs = [];
		let br_down_seen = {};
		let need_isolate = false;
		for (let bs in grp.bridges) {
			if (bs.isolate)
				need_isolate = true;
			let mems = bridge_members_by_svc[bs.id] || [];
			if (length(mems) == 0) {
				push(warnings, {
					code: 'BRIDGE_NO_PORTS',
					service: bs.id,
					message: sprintf('Bridge service %s has no LAN port bound yet', bs.id)
				});
			}
			for (let m in mems) {
				if (m.tagged) {
					add_device(sprintf('%spv_%s_%d', MANAGED_PREFIX, m.port, m.vid), {
						type: '8021q',
						ifname: m.port,
						vid: '' + m.vid,
						name: m.dev
					});
				}
				if (!exists(br_down_seen, m.dev)) {
					br_down_seen[m.dev] = true;
					push(br_down_devs, m.dev);
				}
			}
		}

		let n_br = length(grp.bridges);
		let n_rt = length(grp.routes);
		let shared_br_name = null;
		let need_macvlan = (n_rt >= 2) || (n_rt >= 1 && existing_on_base);

		if (existing_on_base && n_br > 0) {
			push(errors, {
				code: 'EXISTING_WAN_BRIDGE_CONFLICT',
				uplink_dev: phys_up,
				vid: grp.vid,
				device: base_dev,
				owners: existing_base_owners[base_dev],
				message: sprintf('Bound existing interface service (%s) directly uses %s and cannot share an L2 bridge; use "Import as Managed Line" instead to enable same-VLAN bridge pass-through',
					join(', ', existing_base_owners[base_dev]), base_dev)
			});
		}

		/* Pre-flight: detect unmanaged bridge enslaving base_dev, which causes kernel -EBUSY (DEVICE_CLAIM_FAILED)
		 * when stacking macvlan (need_macvlan) or enslaving base_dev into our own shared bridge (n_br > 0).
		 */
		if (need_macvlan || n_br > 0) {
			let br_owner = (unmanaged_net.bridged_ports && unmanaged_net.bridged_ports[base_dev]) || '';
			if (br_owner == '' && netdevs && netdevs[base_dev] && netdevs[base_dev].master != '') {
				let m = netdevs[base_dev].master;
				let is_managed_br = (unmanaged_net.managed_bridges && exists(unmanaged_net.managed_bridges, m)) ||
					substr(m, 0, 5) == 'br-mw';
				let is_auto_detach_lan = (m == lan_bridge && index(present_ports, base_dev) >= 0);
				if (!is_managed_br && !is_auto_detach_lan)
					br_owner = m;
			}
			if (br_owner != '') {
				push(errors, {
					code: 'UNMANAGED_BRIDGE_CONFLICT',
					uplink_dev: phys_up,
					vid: grp.vid,
					bridge: br_owner,
					device: base_dev,
					message: sprintf('Device %s is already enslaved in unmanaged bridge %s, blocking %s creation (DEVICE_CLAIM_FAILED); remove %s from %s first',
						base_dev, br_owner, n_br > 0 ? 'bridge' : 'macvlan', base_dev, br_owner)
				});
			}
		}

		/* Whenever any bridge service exists in this group, create ONE non-VLAN-filtering bridge.
		 * fe_bridge.c:142 requires vlan_filtering=0 for mcast_hw hardware multicast offload.
		 */
		if (n_br > 0) {
			if (existing_wans) {
				let conflict_native = [];
				for (let ifn in keys(existing_wans)) {
					let ew = existing_wans[ifn];
					if (!ew || ew.disabled || ew.bound_mode == 'import' || ew.bound_mode == 'bind')
						continue;
					if (ew.device == base_dev)
						push(conflict_native, ifn);
				}
				if (length(conflict_native) > 0) {
					push(warnings, {
						code: 'NATIVE_WAN_SHARES_BRIDGE_UPLINK',
						uplink_dev: phys_up,
						vid: grp.vid,
						device: base_dev,
						ifaces: conflict_native,
						message: sprintf('Unmanaged OpenWrt interface (%s) still uses %s; for pure L2 bridge mode disable or delete it in Network -> Interfaces (or Import as Managed for mixed dial + bridge)',
							join(', ', conflict_native), base_dev)
					});
				}
			}

			let raw_br_name = grp.is_default_uplink
				? sprintf('br-mw%s', grp.vid != null ? ('' + grp.vid) : '0')
				: sprintf('br-%s-%s', substr(replace(phys_up, /[^a-zA-Z0-9]/g, ''), 0, 5), grp.vid != null ? ('' + grp.vid) : '0');
			shared_br_name = alloc_unique_netdev(raw_br_name, used_br_names);
			let br_ports = [base_dev, ...br_down_devs];
			let br_opts = {
				type: 'bridge',
				name: shared_br_name,
				ports: br_ports,
				vlan_filtering: '0',
				igmp_snooping: grp.has_iptv ? '1' : '0'
			};
			/* Mixed 1-route + N-bridge: apply single route service's custom MAC on the bridge. */
			if (n_rt == 1 && grp.routes[0].macaddr != '')
				br_opts.macaddr = grp.routes[0].macaddr;

			let br_sec = grp.is_default_uplink
				? sprintf('%sbr_%s', MANAGED_PREFIX, grp.vid_key)
				: sprintf('%sbr_%s_%s', MANAGED_PREFIX, dev_slug, grp.vid_key);
			add_device(br_sec, br_opts);

			/* Unmanaged bridge interface so netifd brings up the bridge even with 0 route services.
			 * Also register it in firewall zone "wan" (when manage_firewall=1) so firewall4 resolves
			 * its lower physical ports (pon0 + bridged LAN ports) into the hardware flowtable:
			 * rtl_fe_port_ready() requires port->bindings > 0 on BOTH ingress and egress ports
			 * before fe_bridge.c can install L3FE hardware bridge flows.
			 */
			let bri_sec = '';
			if (n_rt != 1) {
				bri_sec = grp.is_default_uplink
					? sprintf('%sbri_%s', MANAGED_PREFIX, grp.vid_key)
					: sprintf('%sbri_%s_%s', MANAGED_PREFIX, dev_slug, grp.vid_key);
				push(interfaces, {
					id: bri_sec,
					proto: 'none',
					device: shared_br_name,
					auto: '1',
					[MANAGED_TAG]: '1'
				});
				push(wan_iface_names, bri_sec);
			}

			if (!is_truthy(g.manage_firewall ?? '1')) {
				push(warnings, {
					code: 'BRIDGE_FW_ZONE_UNMANAGED',
					bridge: shared_br_name,
					iface: bri_sec,
					message: sprintf('Firewall zone auto-binding is disabled; ensure %s (or %s) is assigned to a firewall zone with Hardware Flow Offloading enabled, otherwise AN7581 L2 bridge falls back to CPU',
						shared_br_name, bri_sec != '' ? bri_sec : shared_br_name)
				});
			}

			if (need_isolate && length(br_down_devs) >= 2) {
				for (let d in br_down_devs)
					push(isolated_ports, d);
			}

			for (let bs in grp.bridges) {
				service_meta[bs.id] = {
					id: bs.id,
					name: bs.name,
					type: bs.type,
					mode: bs.mode,
					phys_uplink: phys_up,
					vid: bs.vid,
					device: shared_br_name,
					bridge_iface: bri_sec,
					uplink_dev: base_dev,
					uses_macvlan: false,
					accel_expected: 'hw_bridge',
					members: br_down_devs
				};
			}
		}

		/* Compile route services (pppoe / dhcp / static) in this (uplink_dev, VID) group. */
		if (n_rt == 1 && !need_macvlan) {
			let rs = grp.routes[0];
			let l2_dev = shared_br_name || base_dev;
			if (!shared_br_name && rs.macaddr != '') {
				/* Apply custom MAC on the VLAN or raw physical port device directly; no macvlan needed. */
				let applied = false;
				for (let d in devices) {
					if (d.name == l2_dev) {
						d.macaddr = rs.macaddr;
						applied = true;
					}
				}
				if (!applied) {
					add_device(sprintf('%sdev_%s', MANAGED_PREFIX, dev_slug), {
						name: l2_dev,
						macaddr: rs.macaddr
					});
				}
			}
			let built = build_route_iface(rs, l2_dev);
			push(interfaces, built.iface);
			push(wan_iface_names, built.ifname);
			if (built.iface6) {
				push(interfaces, built.iface6);
				push(wan_iface_names, built.iface6.id);
			}

			service_meta[rs.id] = {
				id: rs.id,
				name: rs.name,
				type: rs.type,
				mode: rs.mode,
				phys_uplink: phys_up,
				vid: rs.vid,
				iface: built.ifname,
				iface6: built.iface6 ? built.iface6.id : '',
				device: l2_dev,
				l3_device: built.l3_dev,
				uplink_dev: base_dev,
				defaultroute: rs.defaultroute,
				peerdns: rs.peerdns,
				uses_policy_table: built.uses_policy_table,
				clientid: rs.dhcp_clientid_hex || rs.dhcp_sendclientid || '',
				table_id: built.uses_policy_table ? rs.table_id : null,
				mark_id: built.uses_policy_table ? rs.mark_id : null,
				mark_hex: built.uses_policy_table ? mark_hex(rs.mark_id) : '',
				uses_macvlan: false,
				accel_expected: 'hw_nat'
			};
		} else if (need_macvlan) {
			/* >=2 routed services sharing one (uplink_dev, VID): stack macvlan (mode=vepa) on top of
			 * shared_br_name (if mixed with bridge) or base_dev (pon0.<vid> / lan4.<vid> / lan4).
			 * Never place macvlan as a bridge port; mode=vepa avoids bridge-mode sibling hairpin blackhole.
			 */
			if (!has_kmod_macvlan) {
				push(errors, {
					code: 'KMOD_MACVLAN_MISSING',
					uplink_dev: phys_up,
					vid: grp.vid,
					message: sprintf('Same-VLAN multi-dial on %s (%s) requires kernel module kmod-macvlan (macvlan.ko missing); install kmod-macvlan or use separate VLAN IDs to avoid DEVICE_CLAIM_FAILED',
						phys_up, grp.vid != null ? ('VLAN ' + grp.vid) : 'untagged')
				});
			}
			let lower_dev = shared_br_name || base_dev;
			let parent_mac = (netdevs && netdevs[phys_up] && netdevs[phys_up].mac) ? netdevs[phys_up].mac : '';
			let seen_group_macs = {};
			for (let rs in grp.routes) {
				if (rs.macaddr != '') {
					if (exists(seen_group_macs, rs.macaddr)) {
						push(errors, {
							code: 'DUP_GROUP_MAC',
							service: rs.id,
							uplink_dev: phys_up,
							vid: grp.vid,
							message: sprintf('Services %s and %s share the same custom MAC %s on %s (%s); macvlan requires unique MAC addresses per session',
								seen_group_macs[rs.macaddr], rs.id, rs.macaddr, phys_up, grp.vid != null ? ('VLAN ' + grp.vid) : 'untagged')
						});
					} else {
						seen_group_macs[rs.macaddr] = rs.id;
					}
					if (parent_mac != '' && rs.macaddr == parent_mac) {
						push(errors, {
							code: 'MACVLAN_PARENT_MAC_CONFLICT',
							service: rs.id,
							uplink_dev: phys_up,
							vid: grp.vid,
							message: sprintf('Service %s custom MAC %s matches parent device %s MAC; kernel macvlan rejects duplicate lowerdev MAC (-EADDRINUSE), pick a distinct MAC',
								rs.id, rs.macaddr, phys_up)
						});
					}
				}
				let mv_name = alloc_unique_netdev(sprintf('mv_%s', substr(rs.id, 0, 12)), used_mv_names);
				let mv_opts = {
					type: 'macvlan',
					ifname: lower_dev,
					name: mv_name,
					mode: 'vepa'
				};
				if (rs.macaddr != '') {
					mv_opts.macaddr = rs.macaddr;
					if (parent_mac != '' && substr(rs.macaddr, 0, 8) != substr(parent_mac, 0, 8)) {
						push(warnings, {
							code: 'AN7581_MACVLAN_OUI_MISMATCH',
							service: rs.id,
							uplink_dev: phys_up,
							message: sprintf('Service %s custom MAC %s has a different 3-byte OUI than parent %s (%s); AN7581 FE LMIN..LMAX hardware ingress offload requires sharing the parent OUI (%s:xx:xx:xx)',
								rs.id, rs.macaddr, phys_up, parent_mac, substr(parent_mac, 0, 8))
						});
					}
				} else if (parent_mac != '') {
					let auto_mac = derive_parent_oui_mac(parent_mac, seen_group_macs);
					if (auto_mac != '') {
						mv_opts.macaddr = auto_mac;
						seen_group_macs[auto_mac] = rs.id;
					}
				}
				add_device(sprintf('%smv_%s', MANAGED_PREFIX, rs.id), mv_opts);

				let built = build_route_iface(rs, mv_name);
				push(interfaces, built.iface);
				push(wan_iface_names, built.ifname);
				if (built.iface6) {
					push(interfaces, built.iface6);
					push(wan_iface_names, built.iface6.id);
				}
				push(macvlan_services, rs.id);

				service_meta[rs.id] = {
					id: rs.id,
					name: rs.name,
					type: rs.type,
					mode: rs.mode,
					phys_uplink: phys_up,
					vid: rs.vid,
					iface: built.ifname,
					iface6: built.iface6 ? built.iface6.id : '',
					device: mv_name,
					l3_device: built.l3_dev,
					lower_dev: lower_dev,
					uplink_dev: base_dev,
					defaultroute: rs.defaultroute,
					peerdns: rs.peerdns,
					uses_policy_table: built.uses_policy_table,
					clientid: rs.dhcp_clientid_hex || rs.dhcp_sendclientid || '',
					table_id: built.uses_policy_table ? rs.table_id : null,
					mark_id: built.uses_policy_table ? rs.mark_id : null,
					mark_hex: built.uses_policy_table ? mark_hex(rs.mark_id) : '',
					uses_macvlan: true,
					accel_expected: macvlan_hw_offload ? 'hw_nat' : 'sw_offload'
				};
			}
			if (!macvlan_hw_offload) {
				push(warnings, {
					code: 'MACVLAN_HW_OFFLOAD_PR28',
					vid: grp.vid,
					uplink_dev: phys_up,
					message: sprintf('Same-VLAN multi-dial on %s (%s) uses macvlan (%s); hardware NAT offload requires kernel macvlan ndo_fill_forward_path (PR #28), otherwise traffic falls back cleanly to software offload',
						phys_up,
						grp.vid != null ? ('VLAN ' + grp.vid) : 'untagged',
						join(', ', map(grp.routes, r => r.id)))
				});
			}
		}
	}

	/* 5. Validate pools, ipsets, and policy rules. */
	let pool_by_id = {};
	for (let p in (raw_cfg.pools || [])) {
		let pid = valid_id(p.id);
		if (!pid) {
			push(errors, { code: 'BAD_POOL_ID', message: sprintf('Invalid pool id: %s', '' + (p.id ?? '')) });
			continue;
		}
		if (index(VALID_POOL_POLICIES, p.policy) < 0) {
			push(errors, { code: 'BAD_POOL_POLICY', pool: pid, message: sprintf('Pool %s has invalid policy: %s', pid, '' + p.policy) });
			continue;
		}
		let parsed_members = [];
		for (let m in as_list(p.members)) {
			let parts = split(trim('' + m), ':');
			let msid = parts[0];
			let msvc = svc_by_id[msid];
			if (!msvc || !is_route_mode(msvc.mode)) {
				push(errors, { code: 'BAD_POOL_MEMBER', pool: pid, message: sprintf('Pool %s member %s is not a routed WAN service', pid, '' + msid) });
				continue;
			}
			if (!msvc.defaultroute) {
				push(warnings, { code: 'POOL_MEMBER_NO_DEFAULTROUTE', pool: pid, service: msid, message: sprintf('Pool %s member %s has defaultroute=0 (intranet mode) and is excluded from Multi-WAN pool dispatch', pid, msid) });
			}
			push(parsed_members, {
				service_id: msid,
				priority: clamp_int(parts[1] ?? msvc.priority, 1, 1000, 10),
				weight: clamp_int(parts[2] ?? msvc.weight, 1, 100, 1)
			});
		}
		let eff_policy = normalize_pool_policy(p.policy);
		let odir = (index(VALID_OVERFLOW_DIRS, p.overflow_dir || 'any') >= 0) ? (p.overflow_dir || 'any') : 'any';
		pool_by_id[pid] = {
			id: pid,
			enabled: is_truthy(p.enabled ?? '1'),
			name: trim('' + (p.name || pid)),
			policy: eff_policy,
			raw_policy: p.policy,
			members: parsed_members,
			fallback: p.fallback || 'default',
			sticky_timeout: clamp_int(p.sticky_timeout, 30, 86400, 600),
			overflow_pct: clamp_int(p.overflow_pct, 30, 98, 80),
			overflow_dir: odir,
			latency_hysteresis_ms: clamp_int(p.latency_hysteresis_ms, 1, 500, 5)
		};
		if (eff_policy == 'overflow') {
			let any_bw = false;
			for (let pm in parsed_members) {
				let ms = svc_by_id[pm.service_id];
				if (ms && ((ms.down_mbps || 0) > 0 || (ms.up_mbps || 0) > 0))
					any_bw = true;
			}
			if (!any_bw) {
				push(warnings, {
					code: 'OVERFLOW_NO_BANDWIDTH',
					pool: pid,
					message: sprintf('Pool %s uses Bandwidth Overflow mode but member services have down_mbps/up_mbps=0; configure nominal line speeds in Services so overflow threshold (%d%%) can trigger', pid, pool_by_id[pid].overflow_pct)
				});
			}
		}
	}

	let ipset_by_id = {};
	for (let iset in (raw_cfg.ipsets || [])) {
		let isid = valid_id(iset.id);
		if (!isid) {
			push(errors, { code: 'BAD_IPSET_ID', message: sprintf('Invalid ipset id: %s', '' + (iset.id ?? '')) });
			continue;
		}
		let fam = (iset.family == 'ipv6') ? 'ipv6' : 'ipv4';
		let valid_entries = [];
		let seen_ent = {};
		for (let raw_ent in as_list(iset.entries)) {
			let ent = trim('' + (raw_ent ?? ''));
			if (ent == '' || substr(ent, 0, 1) == '#')
				continue;
			let v = (fam == 'ipv6') ? valid_ipv6_cidr(ent) : valid_ipv4_cidr(ent);
			if (!v) {
				push(errors, { code: 'BAD_IPSET_ENTRY', ipset: isid, message: sprintf('IPSet %s has invalid %s entry: %s', isid, fam, ent) });
			} else if (!exists(seen_ent, v)) {
				seen_ent[v] = true;
				push(valid_entries, v);
			}
		}
		ipset_by_id[isid] = { id: isid, enabled: is_truthy(iset.enabled ?? '1'), name: iset.name || isid, family: fam, entries: valid_entries };
	}

	for (let r in (raw_cfg.rules || [])) {
		if (!is_truthy(r.enabled ?? '1'))
			continue;
		let rid = valid_id(r.id) || 'rule';
		if (index(VALID_RULE_FAMILIES, r.family || 'ipv4') < 0)
			push(errors, { code: 'BAD_RULE_FAMILY', rule: rid, message: sprintf('Rule %s has invalid family: %s', rid, '' + r.family) });
		if (index(VALID_RULE_PROTOS, r.proto || 'any') < 0)
			push(errors, { code: 'BAD_RULE_PROTO', rule: rid, message: sprintf('Rule %s has invalid protocol: %s', rid, '' + r.proto) });
		if (trim('' + (r.in_port ?? '')) != '' && exists(wan_uplink_port_owners, trim('' + r.in_port))) {
			push(warnings, {
				code: 'RULE_IN_PORT_IS_WAN_UPLINK',
				rule: rid,
				port: trim('' + r.in_port),
				message: sprintf('Rule %s matches ingress port %s, which is currently used as a WAN uplink port', rid, trim('' + r.in_port))
			});
		}
		if (trim('' + (r.src_mac ?? '')) != '' && !valid_mac(r.src_mac))
			push(errors, { code: 'BAD_RULE_MAC', rule: rid, message: sprintf('Rule %s has invalid src_mac: %s', rid, '' + r.src_mac) });
		if (trim('' + (r.dst_port ?? '')) != '') {
			if (!valid_port_spec(r.dst_port))
				push(errors, { code: 'BAD_RULE_PORT', rule: rid, message: sprintf('Rule %s has invalid dst_port: %s', rid, '' + r.dst_port) });
			if ((r.proto || 'any') == 'any' || (r.proto || 'any') == 'icmp')
				push(errors, { code: 'RULE_PORT_NEEDS_L4', rule: rid, message: sprintf('Rule %s specifies dst_port but proto is %s (use tcp/udp/tcpudp)', rid, '' + (r.proto || 'any')) });
		}
		let fam = r.family || 'ipv4';
		if (trim('' + (r.src_ip ?? '')) != '') {
			let ok_ip = (fam == 'ipv6') ? valid_ipv6_cidr(r.src_ip) : valid_ipv4_cidr(r.src_ip);
			if (!ok_ip)
				push(errors, { code: 'BAD_RULE_SRC_IP', rule: rid, message: sprintf('Rule %s has invalid src_ip: %s', rid, '' + r.src_ip) });
		}
		if (trim('' + (r.dst_ip ?? '')) != '') {
			let ok_ip = (fam == 'ipv6') ? valid_ipv6_cidr(r.dst_ip) : valid_ipv4_cidr(r.dst_ip);
			if (!ok_ip)
				push(errors, { code: 'BAD_RULE_DST_IP', rule: rid, message: sprintf('Rule %s has invalid dst_ip: %s', rid, '' + r.dst_ip) });
		}
		if (trim('' + (r.dst_ipset ?? '')) != '') {
			if (!exists(ipset_by_id, r.dst_ipset)) {
				push(errors, { code: 'BAD_RULE_IPSET', rule: rid, message: sprintf('Rule %s references unknown ipset: %s', rid, '' + r.dst_ipset) });
			} else if (fam != 'both' && ipset_by_id[r.dst_ipset].family != fam) {
				push(errors, { code: 'RULE_IPSET_FAMILY_MISMATCH', rule: rid, message: sprintf('Rule %s family (%s) mismatches ipset %s family (%s)', rid, fam, r.dst_ipset, ipset_by_id[r.dst_ipset].family) });
			}
		}
		let risp = lc(trim('' + (r.match_isp ?? '')));
		if (risp != '') {
			if (index(VALID_ISPS, risp) < 0)
				push(errors, { code: 'BAD_RULE_ISP', rule: rid, message: sprintf('Rule %s has invalid ISP ID: %s (expected ct/cu/cm/cernet/cn)', rid, risp) });
			else if (fam == 'ipv6')
				push(errors, { code: 'RULE_ISP_FAMILY_MISMATCH', rule: rid, message: sprintf('Rule %s uses IPv4 ISP database (%s) but family is ipv6 (switch to ipv4 or both)', rid, risp) });
		}
		for (let raw_d in as_list(r.match_domains)) {
			for (let dtok in split('' + raw_d, /[ \t,\r\n]+/)) {
				let dn = lc(trim(dtok));
				if (dn == '')
					continue;
				dn = replace(dn, /^(domain:|full:|geosite:)/, '');
				dn = replace(dn, /^\*+/, '');
				dn = replace(dn, /^\.+/, '');
				dn = replace(dn, /\.+$/, '');
				let ok_dom = (dn != '' && length(dn) <= 253 && index(dn, '.') >= 0 && match(dn, /^[a-z0-9.-]+$/) && !valid_ipv4(dn));
				if (ok_dom) {
					let labs = split(dn, '.');
					if (length(labs) < 2)
						ok_dom = false;
					for (let lab in labs) {
						let ll = length(lab);
						if (ll < 1 || ll > 63 || substr(lab, 0, 1) == '-' || substr(lab, ll - 1, 1) == '-')
							ok_dom = false;
					}
				}
				if (!ok_dom)
					push(errors, { code: 'BAD_RULE_DOMAIN', rule: rid, message: sprintf('Rule %s has invalid domain suffix: %s', rid, dtok) });
			}
		}
		let tgt = trim('' + (r.target ?? ''));
		let pm = match(tgt, /^pool:([a-z][a-z0-9_]{0,19})$/);
		if (pm) {
			if (!exists(pool_by_id, pm[1]))
				push(errors, { code: 'BAD_RULE_TARGET', rule: rid, message: sprintf('Rule %s references unknown pool: %s', rid, pm[1]) });
		} else {
			let tsvc = svc_by_id[tgt];
			if (!tsvc || !is_route_mode(tsvc.mode))
				push(errors, { code: 'BAD_RULE_TARGET', rule: rid, message: sprintf('Rule %s target %s is not a routed WAN service or pool:<id>', rid, tgt) });
			else if (!tsvc.defaultroute)
				push(warnings, { code: 'RULE_TARGET_NO_POLICY_TABLE', rule: rid, service: tgt, message: sprintf('Rule %s targets intranet service %s (defaultroute=0); enable Default Route / Policy Table on %s if you want to steer traffic to its gateway', rid, tgt, tgt) });
		}
	}

	/* Validate optional P2P acceleration pool and transparent-proxy outbound pinning. */
	if (is_truthy(g.p2p_accel_enabled ?? '0')) {
		let p2p_pid = trim('' + (g.p2p_accel_pool || ''));
		if (p2p_pid == '' || !exists(pool_by_id, p2p_pid) || !pool_by_id[p2p_pid].enabled) {
			push(warnings, {
				code: 'P2P_POOL_MISSING',
				message: 'P2P / multi-thread acceleration is enabled, but p2p_accel_pool is unset or disabled; select an enabled per-connection aggregation pool'
			});
		}
	}
	let raw_pmark = trim('' + (g.proxy_outbound_mark ?? ''));
	if (raw_pmark != '') {
		let pm_ok = valid_fwmark_val(raw_pmark);
		if (!pm_ok) {
			push(errors, {
				code: 'BAD_PROXY_MARK',
				message: sprintf('proxy_outbound_mark (%s) must be a valid lower-16-bit mark (1..0xffff, e.g. 0x19a2 or 6666)', raw_pmark)
			});
		}
	}
	let raw_ptgt = trim('' + (g.proxy_outbound_target ?? ''));
	if (raw_ptgt != '' && (!exists(svc_by_id, raw_ptgt) || !is_route_mode(svc_by_id[raw_ptgt].mode))) {
		push(warnings, {
			code: 'BAD_PROXY_TARGET',
			message: sprintf('proxy_outbound_target (%s) is not a routed WAN service', raw_ptgt)
		});
	}

	/* Warn if global.default_pool references a deleted/unknown pool or enabled pools are completely unused. */
	let def_pool = trim('' + (g.default_pool || ''));
	if (def_pool != '' && !exists(pool_by_id, def_pool)) {
		push(warnings, {
			code: 'STALE_DEFAULT_POOL',
			pool: def_pool,
			message: sprintf('Default Multi-WAN pool "%s" does not exist; select an active pool in Policy & Load Balancing or traffic will only follow main table metric', def_pool)
		});
	} else if (def_pool == '') {
		let enabled_pools = [];
		for (let pid in keys(pool_by_id)) {
			if (pool_by_id[pid].enabled)
				push(enabled_pools, pid);
		}
		if (length(enabled_pools) > 0) {
			let any_rule_uses_pool = false;
			for (let r in (raw_cfg.rules || [])) {
				if (is_truthy(r.enabled ?? '1') && match(trim('' + (r.target ?? '')), /^pool:/)) {
					any_rule_uses_pool = true;
					break;
				}
			}
			if (!any_rule_uses_pool) {
				push(warnings, {
					code: 'POOL_UNUSED',
					message: sprintf('Pool(s) %s configured but not set as Default Multi-WAN Pool or referenced by any steering rule; set Default Pool to activate load balancing', join(', ', enabled_pools))
				});
			}
		}
	}

	/* 6. AN7581 FE hardware table budget estimate. */
	let distinct_smacs = 1; /* br-lan */
	let counted_uplink_smacs = {};
	let eif_needed = 1; /* br-lan */
	for (let sid in keys(service_meta)) {
		let m = service_meta[sid];
		if (!is_route_mode(m.mode))
			continue;
		eif_needed++;
		let phys = m.phys_uplink || uplink_dev;
		if (m.uses_macvlan || svc_by_id[sid].macaddr != '')
			distinct_smacs++;
		else if (!exists(counted_uplink_smacs, phys)) {
			counted_uplink_smacs[phys] = true;
			distinct_smacs++;
		}
	}

	if (distinct_smacs > FE_SOURCE_MACS_MAX) {
		push(warnings, {
			code: 'FE_SMAC_OVER_BUDGET',
			message: sprintf('Estimated router SMACs (%d) exceed AN7581 FE_SOURCE_MACS (%d); extra WANs will gracefully fall back to software offload', distinct_smacs, FE_SOURCE_MACS_MAX)
		});
	}
	if (eif_needed > FE_EIF_USABLE_MAX) {
		push(warnings, {
			code: 'FE_EIF_OVER_BUDGET',
			message: sprintf('Estimated L3 EIF rows (%d) exceed %d (32 minus 8 tunnel-reserved); extra flows will fall back to software offload', eif_needed, FE_EIF_USABLE_MAX)
		});
	}

	let fe_budget = {
		smac_est: distinct_smacs,
		smac_max: FE_SOURCE_MACS_MAX,
		eif_est: eif_needed,
		eif_max: FE_EIF_USABLE_MAX,
		eif_total: FE_EIF_MAX,
		qos_v2_mark_compatible: true,
		qos_v2_installed: qos_v2.installed,
		qos_v2_enabled: qos_v2.enabled
	};

	return {
		ok: length(errors) == 0,
		errors: errors,
		warnings: warnings,
		services: svcs,
		service_meta: service_meta,
		pools: pool_by_id,
		ipsets: ipset_by_id,
		plan: {
			uplink_dev: uplink_dev,
			lan_bridge: lan_bridge,
			lan_ports: lan_ports,
			wan_uplink_ports: wan_uplink_ports,
			wan_uplink_port_owners: wan_uplink_port_owners,
			devices: devices,
			interfaces: interfaces,
			wan_iface_names: wan_iface_names,
			replace_ifaces: replace_ifaces,
			isolated_ports: isolated_ports,
			macvlan_services: macvlan_services,
			port_steering_auto: port_steering_auto,
			fe_budget: fe_budget
		}
	};
}
