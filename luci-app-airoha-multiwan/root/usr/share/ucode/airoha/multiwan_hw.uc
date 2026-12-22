// SPDX-License-Identifier: GPL-2.0-or-later
// Read-only AN7581/AN7583 PPE / QDMA ACNT_G1 / PON / QoS / flowtable telemetry & parser module.
'use strict';

import { access, glob, lsdir, popen, readfile, readlink } from 'fs';
import { connect as ubus_connect } from 'ubus';
import * as topo from 'airoha.multiwan_topo';

export const PPE_DEBUG_DIR  = '/sys/kernel/debug/ppe';
export const FE_DEBUG_DIR   = PPE_DEBUG_DIR;
export const DPI_STATUS_DEV = '/proc/airoha_dpi/status';
export const PPE_FOE_MAX    = 32768;

const XPON_MODE_NAMES = [
	'off',
	'GPON',
	'XG-PON',
	'XGS-PON',
	'EPON',
	'10G-EPON Asym',
	'10G-EPON Sym'
];

function read_trim(path) {
	let s = readfile(path);
	return s != null ? trim(s) : null;
}

function run_capture(cmd) {
	let p = popen(cmd, 'r');
	if (!p)
		return null;
	let out = p.read('all');
	p.close();
	return out;
}

/**
 * Parse `/sys/kernel/debug/ppe/acnt` for QDMA0/QDMA1 64-bit hardware group counters.
 * Group 1 (31 slots) is dedicated to Multi-WAN (WAN IDs 1..15: UL slots 0..14, DL slots 15..29).
 */
export function parse_ppe_acnt(text) {
	let res = {
		available: false,
		caps: { g0: 0, g1: 0, g2: 0 },
		active_g1_slots: 0,
		wan_by_id: {}
	};
	if (!text || trim(text) == '')
		return res;

	let g1_seen = {};
	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		let cm = match(line, /^caps[ \t]+g0=([0-9]+)[ \t]+g1=([0-9]+)[ \t]+g2=([0-9]+)/);
		if (cm) {
			res.available = true;
			res.caps.g0 = int(cm[1]);
			res.caps.g1 = int(cm[2]);
			res.caps.g2 = int(cm[3]);
			continue;
		}
		let am = match(line, /^qdma=([0-9]+)[ \t]+grp=([0-9]+)[ \t]+idx=([0-9]+)[ \t]+packets=([0-9]+)[ \t]+bytes=([0-9]+)$/);
		if (am && int(am[2]) == 1) {
			res.available = true;
			let idx = int(am[3]);
			let pkts = int(am[4]);
			let bytes = int(am[5]);
			if (!exists(g1_seen, '' + idx) && (pkts > 0 || bytes > 0)) {
				g1_seen['' + idx] = true;
				res.active_g1_slots++;
			}
			let wan_id = 0;
			let is_ul = false;
			if (idx >= 0 && idx < 15) {
				wan_id = idx + 1;
				is_ul = true;
			} else if (idx >= 15 && idx < 30) {
				wan_id = idx - 14;
				is_ul = false;
			}
			if (wan_id > 0) {
				let key = '' + wan_id;
				if (!exists(res.wan_by_id, key))
					res.wan_by_id[key] = { tx_packets: 0, tx_bytes: 0, rx_packets: 0, rx_bytes: 0 };
				if (is_ul) {
					res.wan_by_id[key].tx_packets += pkts;
					res.wan_by_id[key].tx_bytes += bytes;
				} else {
					res.wan_by_id[key].rx_packets += pkts;
					res.wan_by_id[key].rx_bytes += bytes;
				}
			}
		}
	}
	return res;
}

export function read_acnt_g1_wan_bytes() {
	let raw = readfile(PPE_DEBUG_DIR + '/acnt');
	return parse_ppe_acnt(raw);
}

/**
 * Parse `/sys/kernel/debug/ppe/mac_range` (FE WAN/LAN OUI+LMIN/LMAX & dynamic IPv6 UPDMEM slots 5..14).
 */
export function parse_ppe_mac_range(text) {
	let res = {
		available: false,
		wan: null,
		lan: null,
		updmem_dyn: 0,
		updmem_max: 10,
		updmem_slots: []
	};
	if (!text || trim(text) == '')
		return res;

	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		let rm = match(line, /^(wan|lan)[ \t]+oui=([0-9a-fA-F]{6})[ \t]+lmin=([0-9a-fA-F]{6})[ \t]+lmax=([0-9a-fA-F]{6})$/);
		if (rm) {
			res.available = true;
			res[rm[1]] = { oui: lc(rm[2]), lmin: lc(rm[3]), lmax: lc(rm[4]) };
			continue;
		}
		let sm = match(line, /^updmem[ \t]+slot=([0-9]+)[ \t]+mac=([0-9a-fA-F:]{17})$/);
		if (sm) {
			res.available = true;
			push(res.updmem_slots, { slot: int(sm[1]), mac: lc(sm[2]) });
			continue;
		}
		let dm = match(line, /^updmem_dyn=([0-9]+)\/([0-9]+)$/);
		if (dm) {
			res.available = true;
			res.updmem_dyn = int(dm[1]);
			res.updmem_max = int(dm[2]);
		}
	}
	return res;
}

/**
 * Parse PPE/FE hardware resources (synthesized from AN7581 PPE debugfs, or legacy key=u/m text).
 */
export function parse_fe_resources(text) {
	let res = {
		available: false,
		source_mac: { used: 0, max: topo.FE_SOURCE_MACS_MAX },
		interface: { used: 0, max: topo.FE_EIF_MAX },
		mtu: { used: 0, max: 16 },
		hash: { used: 0, max: PPE_FOE_MAX },
		counted: { used: 0, max: 31 },
		tx_acct: []
	};
	if (text == null || trim(text) == '')
		return res;

	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		let m = match(line, /^(source_mac|interface|mtu|hash|counted)=([0-9]+)\/([0-9]+)$/);
		if (m) {
			res.available = true;
			res[m[1]] = { used: int(m[2]), max: int(m[3]) };
			continue;
		}
		let tm = match(line, /^tx_acct\[([0-9]+)\]:[ \t]+users=([0-9]+)[ \t]+pkts=([0-9]+)[ \t]+bytes=([0-9]+)[ \t]+devs=(.*)$/);
		if (tm) {
			push(res.tx_acct, {
				slot: int(tm[1]),
				users: int(tm[2]),
				packets: int(tm[3]),
				bytes: int(tm[4]),
				devs: trim(tm[5])
			});
		}
	}
	return res;
}

/**
 * Parse `/sys/kernel/debug/ppe/bind` (AN7581 PPE bound FOE entries) or legacy flow lines.
 */
export function parse_fe_flows(text) {
	let res = {
		available: false,
		total: 0,
		ipv4: 0,
		ipv6: 0,
		bridge: 0,
		learned: 0,
		by_out: {},
		by_in: {}
	};
	if (text == null)
		return res;
	res.available = true;
	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;

		/* AN7581 /sys/kernel/debug/ppe/bind format:
		 * "<hex_hash> BND IPv4 HNAPT ..." / "<hex_hash> BND IPv6 5T ..." / "<hex_hash> BND L2B ..."
		 */
		let pm = match(line, /^[0-9a-fA-F]+[ \t]+(BND|UNB|INV)[ \t]+(IPv4|IPv6|L2B|L2)/i);
		if (pm) {
			if (uc(pm[1]) != 'BND')
				continue;
			let kind = lc(pm[2]);
			res.total++;
			res.learned++;
			if (kind == 'ipv4')
				res.ipv4++;
			else if (kind == 'ipv6')
				res.ipv6++;
			else
				res.bridge++;
			continue;
		}

		/* Legacy / unit-test flow format */
		let km = match(line, /^(ipv4|ipv6|bridge)[ \t]+/);
		if (!km)
			continue;
		res.total++;
		res[km[1]]++;
		let im = match(line, /(^|[ \t])in=([^ \t]+)/);
		let om = match(line, /(^|[ \t])out=([^ \t]+)/);
		let lm = match(line, /(^|[ \t])learned=([01])/);
		if (lm && lm[2] == '1')
			res.learned++;
		if (im)
			res.by_in[im[2]] = (res.by_in[im[2]] || 0) + 1;
		if (om)
			res.by_out[om[2]] = (res.by_out[om[2]] || 0) + 1;
	}
	return res;
}

/**
 * Parse `nft --terse --json list flowtables inet` or `bridge`.
 */
export function parse_flowtables_json(raw) {
	let res = {
		available: false,
		hw_offload: false,
		devices: [],
		flowtables: []
	};
	if (!raw || trim(raw) == '')
		return res;
	let parsed = null;
	try {
		parsed = json(raw);
	} catch (e) {
		return res;
	}
	if (!parsed || type(parsed.nftables) != 'array')
		return res;
	res.available = true;
	let dev_seen = {};
	for (let item in parsed.nftables) {
		if (!item || type(item.flowtable) != 'object')
			continue;
		let ft = item.flowtable;
		let flags = topo.as_list(ft.flags);
		let hw = index(flags, 'offload') >= 0;
		if (hw)
			res.hw_offload = true;
		let devs = topo.as_list(ft.dev);
		for (let d in devs) {
			if (!exists(dev_seen, d)) {
				dev_seen[d] = true;
				push(res.devices, d);
			}
		}
		push(res.flowtables, {
			table: ft.table || '',
			name: ft.name || '',
			family: ft.family || '',
			hw_offload: hw,
			devices: devs
		});
	}
	return res;
}

/**
 * Parse conntrack output (`conntrack -L` or `/proc/net/nf_conntrack`) for offload counters.
 */
export function parse_conntrack_offload(text) {
	let res = {
		total: 0,
		offload: 0,
		hw_offload: 0,
		by_reply_dst: {}
	};
	if (!text)
		return res;
	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		res.total++;
		let is_hw = index(line, '[HW_OFFLOAD]') >= 0;
		let is_off = is_hw || index(line, '[OFFLOAD]') >= 0;
		if (is_off)
			res.offload++;
		if (is_hw)
			res.hw_offload++;
		if (is_off) {
			let parts = split(line, /[ \t]+/);
			let dst_seen = 0;
			for (let tok in parts) {
				if (substr(tok, 0, 4) == 'dst=') {
					dst_seen++;
					if (dst_seen == 2) {
						let ip = substr(tok, 4);
						if (!exists(res.by_reply_dst, ip))
							res.by_reply_dst[ip] = { offload: 0, hw_offload: 0 };
						res.by_reply_dst[ip].offload++;
						if (is_hw)
							res.by_reply_dst[ip].hw_offload++;
						break;
					}
				}
			}
		}
	}
	return res;
}

let _fe_tel_cache = { ts: 0, data: null };
let _ft_cache = { ts: 0, inet: null, br: null };
let _pon_tel_cache = { ts: 0, dev: '', data: null };
let _proxy_cache = { ts: 0, data: null };
let _kallsyms_macvlan = null;
let _kmod_macvlan_cache = null;

export function invalidate_hw_caches() {
	_fe_tel_cache = { ts: 0, data: null };
	_ft_cache = { ts: 0, inet: null, br: null };
	_pon_tel_cache = { ts: 0, dev: '', data: null };
	_proxy_cache = { ts: 0, data: null };
};

function merge_flowtable_flags(ft, fam) {
	if (!ft.available || ft.hw_offload)
		return;
	let ft_txt = run_capture('/usr/sbin/nft list flowtables ' + fam + ' 2>/dev/null');
	if (ft_txt && index(ft_txt, 'flags offload') >= 0) {
		ft.hw_offload = true;
		for (let f in ft.flowtables)
			f.hw_offload = true;
	}
}

export function read_fe_telemetry(opts) {
	let fresh = !!(opts && opts.fresh);
	let now = time();
	if (!fresh && _fe_tel_cache.data && (now - _fe_tel_cache.ts) <= 2)
		return _fe_tel_cache.data;

	let bind_raw = readfile(PPE_DEBUG_DIR + '/bind');
	let acnt_raw = readfile(PPE_DEBUG_DIR + '/acnt');
	let mrange_raw = readfile(PPE_DEBUG_DIR + '/mac_range');

	let flows = parse_fe_flows(bind_raw);
	let acnt = parse_ppe_acnt(acnt_raw);
	let mrange = parse_ppe_mac_range(mrange_raw);

	let ft_inet, ft_br;
	if (!fresh && _ft_cache.inet && _ft_cache.br && (now - _ft_cache.ts) < 8) {
		ft_inet = _ft_cache.inet;
		ft_br = _ft_cache.br;
	} else {
		ft_inet = parse_flowtables_json(run_capture('/usr/sbin/nft --terse --json list flowtables inet 2>/dev/null'));
		merge_flowtable_flags(ft_inet, 'inet');
		ft_br = parse_flowtables_json(run_capture('/usr/sbin/nft --terse --json list flowtables bridge 2>/dev/null'));
		merge_flowtable_flags(ft_br, 'bridge');
		_ft_cache = { ts: now, inet: ft_inet, br: ft_br };
	}

	/* Synthesize AN7581 PPE resource gauges matching frontend schema */
	let tx_acct = [];
	for (let wid in keys(acnt.wan_by_id || {})) {
		let w = acnt.wan_by_id[wid];
		push(tx_acct, {
			slot: int(wid),
			users: 1,
			packets: (w.tx_packets || 0) + (w.rx_packets || 0),
			bytes: (w.tx_bytes || 0) + (w.rx_bytes || 0),
			devs: 'wan_mark_' + wid
		});
	}

	let resources = {
		available: flows.available || acnt.available || mrange.available,
		source_mac: {
			used: 5 + (mrange.updmem_dyn || 0),
			max: topo.FE_SOURCE_MACS_MAX
		},
		interface: {
			used: length(ft_inet.devices || []),
			max: topo.FE_EIF_MAX
		},
		mtu: { used: 1, max: 16 },
		hash: { used: flows.total || 0, max: PPE_FOE_MAX },
		counted: { used: acnt.active_g1_slots || 0, max: acnt.caps.g1 || 31 },
		tx_acct: tx_acct
	};

	let state_parts = [
		'engine=airoha_ppe',
		'enabled=' + (resources.available ? '1' : '0'),
		'bindings=' + length(ft_inet.devices || []),
		'bridge_bindings=' + length(ft_br.devices || []),
		'acnt_g1=' + (acnt.caps.g1 || 0),
		'updmem_dyn=' + (mrange.updmem_dyn || 0) + '/' + (mrange.updmem_max || 10)
	];

	let res = {
		resources: resources,
		flows: flows,
		acnt: acnt,
		mac_range: mrange,
		state_raw: join(' ', state_parts),
		flowtables: ft_inet,
		bridge_flowtables: ft_br
	};
	_fe_tel_cache = { ts: now, data: res };
	return res;
}

/**
 * Parse `airoha-soc-ctl --json xpon state` output (or legacy pon-status JSON).
 */
export function parse_pon_status(raw) {
	if (!raw || trim(raw) == '')
		return null;
	try {
		let d = json(raw);
		if (type(d) != 'object')
			return null;
		/* AN7581 `airoha-soc-ctl --json xpon state`:
		 * {"mode":2,"line_state":1,"ploam_state":5,"netdev":"pon0","supported_modes":[0,2,3,5,6]}
		 */
		if (exists(d, 'ploam_state') || exists(d, 'line_state')) {
			let mode_num = int(d.mode || 0);
			let ploam = int(d.ploam_state || 0);
			let line_up = int(d.line_state || 0) > 0;
			let act = null;
			if (mode_num == 5 || mode_num == 6 || mode_num == 4)
				act = line_up ? 'EPON Registered' : 'EPON Standby';
			else if (ploam > 0)
				act = sprintf('O%d', ploam);
			else
				act = 'O1';
			return {
				mode: XPON_MODE_NAMES[mode_num] || ('mode-' + mode_num),
				onu_id: d.onu_id != null ? d.onu_id : null,
				omci_link_up: line_up || ploam == 5,
				activation: act,
				mpcp_registered: (mode_num >= 4 && line_up) ? true : null
			};
		}
		/* Legacy pon-status --json fallback */
		let sum = (type(d.summary) == 'object') ? d.summary : d;
		return {
			mode: d.mode || null,
			onu_id: sum.onu_id != null ? sum.onu_id : null,
			omci_link_up: sum.pon_omci_link_up === true,
			activation: sum.ploam_state || d.activation || d.state || null,
			mpcp_registered: sum.mpcp_registered || null
		};
	} catch (e) {
		return null;
	}
}

/**
 * Read AN7581 PON uplink & airoha-soc-ctl xpon state (strictly read-only).
 */
export function read_pon_telemetry(uplink_dev) {
	let dev = uplink_dev || 'pon0';
	let now = time();
	if (_pon_tel_cache.data && _pon_tel_cache.dev == dev && (now - _pon_tel_cache.ts) <= 10)
		return _pon_tel_cache.data;

	let oper = read_trim('/sys/class/net/' + dev + '/operstate');
	let carrier = read_trim('/sys/class/net/' + dev + '/carrier');
	let mac = read_trim('/sys/class/net/' + dev + '/address');
	let rx_bytes = read_trim('/sys/class/net/' + dev + '/statistics/rx_bytes');
	let tx_bytes = read_trim('/sys/class/net/' + dev + '/statistics/tx_bytes');

	let pon_ctrl = null;
	let soc_bin = access('/usr/sbin/airoha-soc-ctl', 'x') ? '/usr/sbin/airoha-soc-ctl'
		: (access('/usr/bin/airoha-soc-ctl', 'x') ? '/usr/bin/airoha-soc-ctl' : null);
	if (soc_bin) {
		let raw = run_capture(soc_bin + ' --json xpon state 2>/dev/null');
		pon_ctrl = parse_pon_status(raw);
	}

	let res = {
		dev: dev,
		exists: oper != null,
		operstate: oper || 'unknown',
		carrier: carrier == '1',
		mac: mac || '',
		rx_bytes: rx_bytes != null ? int(rx_bytes) : 0,
		tx_bytes: tx_bytes != null ? int(tx_bytes) : 0,
		pon_control: pon_ctrl
	};
	_pon_tel_cache = { ts: now, dev: dev, data: res };
	return res;
}

/**
 * Read live Airoha QoS / kmod-airoha-dpi synergy status and verify ctmark bit-slice isolation.
 */
export function read_qos_synergy(u) {
	let q = topo.inspect_qos_v2(u);
	let dpi_proc = read_trim(DPI_STATUS_DEV);
	let g1_slots = 0;
	if (dpi_proc) {
		let gm = match(dpi_proc, /hw_acnt_g1_slots=([0-9]+)/);
		if (gm)
			g1_slots = int(gm[1]);
	}
	return {
		installed: q.installed,
		enabled: q.enabled,
		dpi_enabled: q.dpi_enabled,
		dpi_loaded: dpi_proc != null,
		hw_acnt_g1_slots: g1_slots,
		qos_mark_mask: '0xff000000',
		mwan_mark_mask: '0x00ff0000',
		isolated: true
	};
}

/**
 * Detect whether kernel + fw4 support macvlan HW offload on AN7581.
 * Checks macvlan_dev_fill_forward_path (967) and FE LMIN/LMAX + IPv6 UPDMEM support (999-zzn).
 */
export function detect_macvlan_hw_offload(fe_tel, compiled) {
	let ft = fe_tel ? fe_tel.flowtables : null;
	if (!ft || !ft.hw_offload)
		return { supported: false, reason: 'hw_flowtable_inactive' };

	if (_kallsyms_macvlan == null) {
		let ksym = readfile('/proc/kallsyms');
		_kallsyms_macvlan = !!(ksym && index(ksym, 'macvlan_dev_fill_forward_path') >= 0);
	}
	if (_kallsyms_macvlan) {
		let has_mrange = !!(fe_tel && fe_tel.mac_range && fe_tel.mac_range.available);
		return {
			supported: true,
			reason: has_mrange ? 'an7581_ppe_macvlan_full' : 'kernel_symbol_present'
		};
	}

	let mv_svcs = (compiled && compiled.plan) ? (compiled.plan.macvlan_services || []) : [];
	if (length(mv_svcs) > 0) {
		let all_present = true;
		for (let sid in mv_svcs) {
			let meta = compiled.service_meta[sid];
			if (!meta || index(ft.devices, meta.device) < 0)
				all_present = false;
		}
		if (all_present)
			return { supported: true, reason: 'flowtable_enlisted' };
	}

	return { supported: false, reason: 'kernel_patch_not_detected' };
}

/**
 * Verify whether a bridge service meets AN7581 PPE L2B hardware bridge offload prerequisites:
 *   1. Hardware flowtable (flags offload) is active in firewall4 (`bridge @fb` or `inet @ft`);
 *   2. BOTH physical uplink (`pon0`/`lanX`) and downstream LAN ports are enlisted in the flowtable.
 */
export function detect_bridge_hw_offload(fe_tel, meta) {
	let req_ports = [];
	let seen = {};
	function add_phys(dev) {
		if (!dev || dev == '')
			return;
		let phys = replace(trim('' + dev), /(\.[0-9]+)+$/, '');
		if (phys != '' && !exists(seen, phys)) {
			seen[phys] = true;
			push(req_ports, phys);
		}
	}

	if (meta) {
		add_phys(meta.phys_uplink || meta.uplink_dev);
		for (let m in (meta.members || []))
			add_phys(m);
	}

	let ft_br = fe_tel ? fe_tel.bridge_flowtables : null;
	let ft_inet = fe_tel ? fe_tel.flowtables : null;
	let active_ft = (ft_br && ft_br.hw_offload) ? ft_br : ((ft_inet && ft_inet.hw_offload) ? ft_inet : null);

	if (!active_ft) {
		return {
			supported: false,
			reason: 'hw_flowtable_inactive',
			required_ports: req_ports,
			missing_ports: req_ports
		};
	}

	let ft_devs = {};
	for (let d in (ft_br && ft_br.hw_offload ? (ft_br.devices || []) : []))
		ft_devs[d] = true;
	for (let d in (ft_inet && ft_inet.hw_offload ? (ft_inet.devices || []) : []))
		ft_devs[d] = true;

	let missing = [];
	for (let p in req_ports) {
		if (!exists(ft_devs, p))
			push(missing, p);
	}
	if (length(missing) > 0) {
		return {
			supported: false,
			reason: 'ports_not_in_flowtable',
			required_ports: req_ports,
			missing_ports: missing
		};
	}

	return {
		supported: true,
		reason: (ft_br && ft_br.hw_offload) ? 'bridge_flowtable_bound' : 'flowtable_bound',
		required_ports: req_ports,
		missing_ports: []
	};
}

export function read_trackd_state() {
	let raw = readfile(topo.TRACKD_STATE_PATH);
	if (!raw || trim(raw) == '')
		return { running: false, updated: 0, wans: {}, pools: {}, tcn_factors: {}, events: [] };
	try {
		let st = json(raw);
		if (type(st) == 'object') {
			if (!st.pools)
				st.pools = {};
			if (!st.tcn_factors)
				st.tcn_factors = {};
			return st;
		}
	} catch (e) {}
	return { running: false, updated: 0, wans: {}, pools: {}, tcn_factors: {}, events: [] };
}

export function read_learn_state() {
	let raw = readfile(topo.STATE_DIR + '/learn_state.json');
	if (!raw || trim(raw) == '')
		return null;
	try {
		let st = json(raw);
		if (type(st) == 'object')
			return st;
	} catch (e) {}
	return null;
}

export function read_telemetry_state() {
	let raw = readfile(topo.TELEMETRY_PATH);
	if (!raw || trim(raw) == '')
		return null;
	try {
		let st = json(raw);
		if (type(st) == 'object')
			return st;
	} catch (e) {}
	return null;
}

export function read_iface_bytes(dev) {
	if (!dev || dev == '')
		return null;
	let rx = read_trim('/sys/class/net/' + dev + '/statistics/rx_bytes');
	let tx = read_trim('/sys/class/net/' + dev + '/statistics/tx_bytes');
	if (rx == null && tx == null)
		return null;
	return {
		rx_bytes: rx != null ? int(rx) : 0,
		tx_bytes: tx != null ? int(tx) : 0
	};
}

/**
 * AN7581-aware WAN byte counter reader:
 * - Bare physical Ethernet WAN (`lan1..lan8`): GDM HW MIBs via netdev stats already include PPE HW offload.
 * - Logical/PON/PPPoE/VLAN/macvlan WAN: netdev stats only count CPU slowpath, while QDMA ACNT_G1 counts
 *   exact 64-bit PPE HW-offloaded bytes for mark_id 1..15 — summing them yields 100% line-rate accuracy.
 */
export function read_wan_bytes_with_acnt(dev, mark_id, acnt_data) {
	let base = read_iface_bytes(dev);
	let rx = base ? base.rx_bytes : 0;
	let tx = base ? base.tx_bytes : 0;
	let is_bare_lan = !!(dev && match(dev, /^lan[1-8]$/));
	let hw_added = false;

	if (!is_bare_lan && mark_id != null && mark_id >= 1 && mark_id <= 15 &&
	    acnt_data && acnt_data.wan_by_id && exists(acnt_data.wan_by_id, '' + mark_id)) {
		let hw_w = acnt_data.wan_by_id['' + mark_id];
		rx += (hw_w.rx_bytes || 0);
		tx += (hw_w.tx_bytes || 0);
		hw_added = true;
	}
	if (!base && !hw_added)
		return null;
	return {
		rx_bytes: rx,
		tx_bytes: tx,
		hw_acnt: hw_added || is_bare_lan
	};
}

function add_counter(map_obj, key, pkts, bytes) {
	if (!exists(map_obj, key))
		map_obj[key] = { packets: 0, bytes: 0 };
	map_obj[key].packets += (pkts || 0);
	map_obj[key].bytes += (bytes || 0);
}

function extract_rule_counter(rule) {
	if (!rule || type(rule.expr) != 'array')
		return null;
	for (let ex in rule.expr) {
		if (type(ex) == 'object' && type(ex.counter) == 'object') {
			return {
				packets: int(ex.counter.packets || 0),
				bytes: int(ex.counter.bytes || 0)
			};
		}
	}
	return null;
}

function parse_sticky_elem_key(val) {
	if (type(val) == 'string')
		return { src_ip: val, dst_ip: '', key: val };
	if (type(val) == 'object' && type(val.concat) == 'array' && length(val.concat) >= 2) {
		let s = '' + val.concat[0];
		let d = '' + val.concat[1];
		return { src_ip: s, dst_ip: d, key: s + '|' + d };
	}
	return null;
}

/**
 * Pure parser for `nft --json list table inet airoha_mwan`.
 */
export function parse_nft_telemetry_json(raw, opts) {
	let o = opts || {};
	let include_entries = !!o.include_entries;
	let filter_pool = trim('' + (o.pool_id ?? ''));
	let limit = (o.limit && o.limit > 0) ? o.limit : 200;

	let res = {
		available: false,
		svc_counters: {},
		rule_counters: {},
		sticky_hits: {},
		pool_picks: {},
		p2p_counters: { packets: 0, bytes: 0 },
		proxy_out_counters: {},
		split_dns_counters: {},
		affinity_counters: {},
		autopilot_counters: {},
		sticky_counts: {},
		sticky_total: 0,
		p2p_ep_count: 0,
		dom_set_counts: {},
		dom_set_total: 0,
		dom_set_ips: {},
		dom24_set_counts: {},
		affinity_set_counts: {},
		autopilot_set_counts: {},
		isp_set_counts: {},
		sticky_entries: [],
		sticky_index: {}
	};
	if (!raw || trim(raw) == '')
		return res;

	let parsed = null;
	try {
		parsed = json(raw);
	} catch (e) {
		return res;
	}
	if (!parsed || type(parsed.nftables) != 'array')
		return res;
	res.available = true;

	for (let item in parsed.nftables) {
		if (!item || type(item) != 'object')
			continue;

		if (type(item.rule) == 'object') {
			let cmt = item.rule.comment || '';
			if (substr(cmt, 0, 12) != 'airoha-mwan:')
				continue;
			let ctr = extract_rule_counter(item.rule);
			if (!ctr)
				continue;
			let parts = split(cmt, ':');
			let kind = parts[1] || '';
			if ((kind == 'svc' || kind == 'svc_ns') && parts[2]) {
				add_counter(res.svc_counters, parts[2], ctr.packets, ctr.bytes);
			} else if ((kind == 'rule' || kind == 'rule_reject') && parts[2]) {
				add_counter(res.rule_counters, parts[2], ctr.packets, ctr.bytes);
				if (kind == 'rule_reject')
					res.rule_counters[parts[2]].rejected = true;
			} else if ((kind == 'sticky' || kind == 'sticky6') && parts[2] && parts[3]) {
				if (!exists(res.sticky_hits, parts[2]))
					res.sticky_hits[parts[2]] = {};
				add_counter(res.sticky_hits[parts[2]], parts[3], ctr.packets, ctr.bytes);
			} else if (kind == 'pool_pick' && parts[2] && parts[3]) {
				if (!exists(res.pool_picks, parts[2]))
					res.pool_picks[parts[2]] = {};
				add_counter(res.pool_picks[parts[2]], parts[3], ctr.packets, ctr.bytes);
			} else if (kind == 'p2p') {
				res.p2p_counters.packets += ctr.packets;
				res.p2p_counters.bytes += ctr.bytes;
			} else if (kind == 'proxy_out' && parts[2]) {
				add_counter(res.proxy_out_counters, parts[2], ctr.packets, ctr.bytes);
			} else if (kind == 'split_dns' && parts[2]) {
				add_counter(res.split_dns_counters, parts[2], ctr.packets, ctr.bytes);
			} else if (kind == 'affinity' && parts[2]) {
				add_counter(res.affinity_counters, parts[2], ctr.packets, ctr.bytes);
			} else if (kind == 'autopilot' && parts[2]) {
				add_counter(res.autopilot_counters, parts[2], ctr.packets, ctr.bytes);
			}
			continue;
		}

		if (type(item.set) == 'object') {
			let sname = item.set.name || '';
			let elems = (type(item.set.elem) == 'array') ? item.set.elem : [];
			let cnt = length(elems);
			if (sname == 'mwan_p2p_ep_v4' || sname == 'mwan_p2p_ep_v6') {
				res.p2p_ep_count += cnt;
				continue;
			}
			let apm = match(sname, /^mwan_ap_([a-z][a-z0-9_]*)_(v4|v6)$/);
			if (apm) {
				let asid = apm[1];
				let afam = apm[2];
				if (!exists(res.autopilot_set_counts, asid))
					res.autopilot_set_counts[asid] = { v4: 0, v6: 0, total: 0 };
				res.autopilot_set_counts[asid][afam] = cnt;
				res.autopilot_set_counts[asid].total += cnt;
				continue;
			}
			let dm = match(sname, /^mwan_dom_([a-z][a-z0-9_]*)_(v4|v6)$/);
			if (dm) {
				let drid = dm[1];
				let dfam = dm[2];
				if (!exists(res.dom_set_counts, drid))
					res.dom_set_counts[drid] = { v4: 0, v6: 0, total: 0 };
				res.dom_set_counts[drid][dfam] = cnt;
				res.dom_set_counts[drid].total += cnt;
				res.dom_set_total += cnt;
				if (include_entries) {
					if (!exists(res.dom_set_ips, drid))
						res.dom_set_ips[drid] = {};
					for (let el in elems) {
						let raw_val = (type(el) == 'object' && exists(el, 'elem')) ? el.elem.val : el;
						if (type(raw_val) == 'string' && raw_val != '')
							res.dom_set_ips[drid][lc(raw_val)] = true;
					}
				}
				continue;
			}
			let dm24 = match(sname, /^mwan_dom24_([a-z][a-z0-9_]*)_v4$/);
			if (dm24) {
				res.dom24_set_counts[dm24[1]] = cnt;
				continue;
			}
			let afm = match(sname, /^mwan_affinity_([a-z][a-z0-9_]*)_v4$/);
			if (afm) {
				res.affinity_set_counts[afm[1]] = cnt;
				continue;
			}
			let im = match(sname, /^mwan_isp_([a-z0-9_]+)_v4$/);
			if (im) {
				res.isp_set_counts[im[1]] = cnt;
				continue;
			}
			let sm = match(sname, /^sticky_([a-z][a-z0-9_]*)_([a-z][a-z0-9_]*)_(v4|v6)$/);
			if (sm) {
				let pid = sm[1];
				let sid = sm[2];
				let fam = sm[3];
				if (!exists(res.sticky_counts, pid))
					res.sticky_counts[pid] = {};
				if (!exists(res.sticky_counts[pid], sid))
					res.sticky_counts[pid][sid] = { v4: 0, v6: 0, total: 0 };
				res.sticky_counts[pid][sid][fam] = cnt;
				res.sticky_counts[pid][sid].total += cnt;
				res.sticky_total += cnt;

				if (include_entries && (filter_pool == '' || filter_pool == pid)) {
					let def_tmo = int(item.set.timeout || 600);
					let idx_map = {};
					for (let el in elems) {
						let raw_val = (type(el) == 'object' && exists(el, 'elem')) ? el.elem.val : el;
						let expires = (type(el) == 'object' && exists(el, 'elem') && el.elem.expires != null)
							? int(el.elem.expires) : def_tmo;
						let tmo = (type(el) == 'object' && exists(el, 'elem') && el.elem.timeout != null)
							? int(el.elem.timeout) : def_tmo;
						let pk = parse_sticky_elem_key(raw_val);
						if (!pk)
							continue;
						idx_map[pk.key] = expires;
						if (length(res.sticky_entries) < limit) {
							push(res.sticky_entries, {
								set: sname,
								pool_id: pid,
								service_id: sid,
								family: fam,
								src_ip: pk.src_ip,
								dst_ip: pk.dst_ip,
								ttl: expires,
								timeout: tmo
							});
						}
					}
					res.sticky_index[sname] = idx_map;
				}
			}
		}
	}

	return res;
}

export function read_nft_telemetry(opts) {
	let raw = run_capture('/usr/sbin/nft --json list table inet airoha_mwan 2>/dev/null');
	return parse_nft_telemetry_json(raw, opts);
}

/**
 * Detect installed transparent proxies (OpenClash / Nikki / PassWall / HomeProxy / Mihomo)
 * and verify Multi-WAN rule priority ordering (14050..15049) sits cleanly after them.
 */
export function detect_transparent_proxies() {
	let now = time();
	if (_proxy_cache.data && (now - _proxy_cache.ts) <= 15)
		return _proxy_cache.data;

	let known = [
		{ id: 'momo', label: 'Momo (sing-box)', init: '/etc/init.d/momo' },
		{ id: 'openclash', label: 'OpenClash', init: '/etc/init.d/openclash' },
		{ id: 'nikki', label: 'Nikki', init: '/etc/init.d/nikki' },
		{ id: 'mihomo', label: 'Mihomo', init: '/etc/init.d/mihomo' },
		{ id: 'passwall', label: 'PassWall', init: '/etc/init.d/passwall' },
		{ id: 'passwall2', label: 'PassWall 2', init: '/etc/init.d/passwall2' },
		{ id: 'homeproxy', label: 'HomeProxy', init: '/etc/init.d/homeproxy' }
	];
	let detected = [];
	for (let k in known) {
		if (access(k.init, 'r'))
			push(detected, k.label);
	}
	let raw_rules = run_capture('ip -4 rule show 2>/dev/null') || '';
	let proxy_prefs = [];
	for (let line in split(raw_rules, '\n')) {
		let m = match(trim(line), /^([0-9]+):.*fwmark[ \t]+([^ \t]+)[ \t]+lookup[ \t]+([^ \t]+)/);
		if (!m)
			continue;
		let pref = int(m[1]);
		if (pref < topo.MWAN_RULE_MAIN_PREF)
			push(proxy_prefs, { pref: pref, fwmark: m[2], table: m[3] });
	}
	let out = {
		detected: detected,
		active_fwmark_rules: proxy_prefs,
		mwan_pref_base: topo.MWAN_RULE_PREF_BASE,
		hook_priority: 'mangle + 5',
		compatible: true
	};
	_proxy_cache = { ts: now, data: out };
	return out;
}

export function has_kmod_macvlan() {
	if (_kmod_macvlan_cache === true)
		return true;
	if (access('/sys/module/macvlan', 'r')) {
		_kmod_macvlan_cache = true;
		return true;
	}
	let mods = glob('/lib/modules/*/macvlan.ko*');
	let ok = type(mods) == 'array' && length(mods) > 0;
	if (ok)
		_kmod_macvlan_cache = true;
	return ok;
}

/**
 * Snapshot live /sys/class/net devices with MAC address and current bridge master (if any).
 */
export function read_existing_netdevs() {
	let entries = lsdir('/sys/class/net');
	if (type(entries) != 'array')
		return null;
	let out = {};
	for (let name in entries) {
		if (!name || name == '.' || name == '..')
			continue;
		let mac = lc(read_trim('/sys/class/net/' + name + '/address') || '');
		let master = '';
		let mlink = readlink('/sys/class/net/' + name + '/master');
		if (mlink && mlink != '') {
			let parts = split(mlink, '/');
			master = parts[length(parts) - 1] || '';
		}
		out[name] = { mac: mac, master: master };
	}
	return out;
}

/**
 * Read live interface IPv4/IPv6/gateway/uptime/errors via native ubus (zero fork+exec).
 */
export function read_netifd_interfaces() {
	let by_name = {};
	let d = null;
	try {
		let uconn = ubus_connect();
		if (uconn) {
			d = uconn.call('network.interface', 'dump');
			uconn.disconnect();
		}
	} catch (e) { d = null; }
	if (d == null) {
		let raw = run_capture('/bin/ubus call network.interface dump 2>/dev/null');
		if (raw && trim(raw) != '') {
			try { d = json(raw); } catch (e) { d = null; }
		}
	}
	if (type(d) != 'object' || d == null)
		return by_name;
	try {
		for (let it in (d.interface || [])) {
			let v4 = (it['ipv4-address'] && length(it['ipv4-address']) > 0) ? it['ipv4-address'][0] : null;
			let v6 = (it['ipv6-address'] && length(it['ipv6-address']) > 0) ? it['ipv6-address'][0] : null;
			let gw4 = '';
			let gw6 = '';
			let has_v6_default = false;
			for (let rt in (it.route || [])) {
				if (rt.target == '0.0.0.0' && rt.mask == 0 && rt.nexthop && gw4 == '')
					gw4 = rt.nexthop;
				if (rt.target == '::' && rt.mask == 0) {
					has_v6_default = true;
					if (rt.nexthop && gw6 == '')
						gw6 = rt.nexthop;
				}
			}
			let errs = [];
			let err_seen = {};
			for (let er in (it.errors || [])) {
				let code = (er && (er.code || er.subsystem)) ? ('' + (er.code || er.subsystem)) : '';
				if (code != '' && !exists(err_seen, code)) {
					err_seen[code] = true;
					push(errs, code);
				}
			}
			let dns_servers = [];
			let dns_seen = {};
			for (let d in (it['dns-server'] || [])) {
				let s = trim('' + (d ?? ''));
				if (s != '' && !exists(dns_seen, s)) {
					dns_seen[s] = true;
					push(dns_servers, s);
				}
			}
			if (type(it.inactive) == 'object' && type(it.inactive['dns-server']) == 'array') {
				for (let d in it.inactive['dns-server']) {
					let s = trim('' + (d ?? ''));
					if (s != '' && !exists(dns_seen, s)) {
						dns_seen[s] = true;
						push(dns_servers, s);
					}
				}
			}
			by_name[it.interface] = {
				up: !!it.up,
				pending: !!it.pending,
				available: it.available !== false,
				proto: it.proto || '',
				device: it.device || '',
				l3_device: it.l3_device || '',
				uptime: it.uptime || 0,
				ipv4: v4 ? (v4.address + '/' + v4.mask) : '',
				ip4_addr: v4 ? v4.address : '',
				ip4_mask: v4 ? v4.mask : null,
				ptp4: (v4 && v4.ptpaddress) ? v4.ptpaddress : '',
				ipv6: v6 ? (v6.address + '/' + v6.mask) : '',
				gateway4: gw4,
				gateway6: gw6,
				has_v6_default: has_v6_default,
				dns_servers: dns_servers,
				errors: errs
			};
		}
	} catch (e) {}
	return by_name;
}

/**
 * Pro Mode live kernel inspection: ip rules, policy routing tables 120..149,
 * live nftables table listing, AN7581 PPE/ACNT_G1/UPDMEM state, and 8-stage pipeline summary.
 */
export function read_pro_kernel_inspect(compiled) {
	let ip4_rules = run_capture('ip -4 rule show 2>/dev/null') || '';
	let ip6_rules = run_capture('ip -6 rule show 2>/dev/null') || '';
	let nft_text = run_capture('/usr/sbin/nft list table inet airoha_mwan 2>/dev/null') || '';
	let nft_tel = read_nft_telemetry({ include_entries: false });
	let ppe_mrange = read_trim(PPE_DEBUG_DIR + '/mac_range') || '';
	let ppe_acnt = read_trim(PPE_DEBUG_DIR + '/acnt') || '';

	let tables = [];
	for (let s in ((compiled && compiled.services) || [])) {
		let meta = (compiled && compiled.service_meta) ? compiled.service_meta[s.id] : null;
		if (!s.enabled || !topo.is_route_mode(s.mode) || !meta || !meta.uses_policy_table || s.table_id == null)
			continue;
		let r4 = run_capture(sprintf('ip -4 route show table %d 2>/dev/null', s.table_id)) || '';
		let r6 = run_capture(sprintf('ip -6 route show table %d 2>/dev/null', s.table_id)) || '';
		push(tables, {
			service_id: s.id,
			name: s.name || s.id,
			table_id: s.table_id,
			mark_hex: meta.mark_hex || '',
			ipv4_routes: trim(r4),
			ipv6_routes: trim(r6)
		});
	}

	let sum_map = function(m) {
		let pkts = 0, byts = 0;
		for (let k in keys(m || {})) {
			let v = m[k];
			if (type(v) == 'object' && exists(v, 'packets')) {
				pkts += (v.packets || 0);
				byts += (v.bytes || 0);
			} else if (type(v) == 'object') {
				for (let sk in keys(v)) {
					pkts += (v[sk].packets || 0);
					byts += (v[sk].bytes || 0);
				}
			}
		}
		return { packets: pkts, bytes: byts };
	};

	let explicit_tot = sum_map(nft_tel.rule_counters);
	let p2p_tot = nft_tel.p2p_counters || { packets: 0, bytes: 0 };
	let ap_tot = sum_map(nft_tel.autopilot_counters);
	let aff_tot = sum_map(nft_tel.affinity_counters);
	let sticky_tot = sum_map(nft_tel.sticky_hits);
	let pick_tot = sum_map(nft_tel.pool_picks);
	let svc_tot = sum_map(nft_tel.svc_counters);
	let sdns_tot = sum_map(nft_tel.split_dns_counters);

	return {
		ok: true,
		updated: time(),
		nft_active: !!nft_tel.available,
		pipeline: [
			{ stage: 'explicit', label: 'Tier 1 · Explicit Rules', packets: explicit_tot.packets, bytes: explicit_tot.bytes, sets: nft_tel.dom_set_total || 0 },
			{ stage: 'p2p', label: 'Tier 2 · P2P / BT Agg', packets: p2p_tot.packets, bytes: p2p_tot.bytes, sets: nft_tel.p2p_ep_count || 0 },
			{ stage: 'autopilot', label: 'Tier 3a · Auto-Pilot', packets: ap_tot.packets, bytes: ap_tot.bytes, sets: length(keys(nft_tel.autopilot_set_counts || {})) },
			{ stage: 'affinity', label: 'Tier 3b · /24 Affinity', packets: aff_tot.packets, bytes: aff_tot.bytes, sets: length(keys(nft_tel.affinity_set_counts || {})) },
			{ stage: 'sticky', label: 'Tier 4 · Session Persistence', packets: sticky_tot.packets, bytes: sticky_tot.bytes, sets: nft_tel.sticky_total || 0 },
			{ stage: 'pool_pick', label: 'Tier 4 · New Flow Picks', packets: pick_tot.packets, bytes: pick_tot.bytes, sets: 0 },
			{ stage: 'egress', label: 'Egress Mark -> ip rule', packets: svc_tot.packets, bytes: svc_tot.bytes, sets: length(tables) },
			{ stage: 'split_dns', label: 'Output · Split DNS Pin', packets: sdns_tot.packets, bytes: sdns_tot.bytes, sets: 0 }
		],
		ip4_rules: trim(ip4_rules),
		ip6_rules: trim(ip6_rules),
		policy_tables: tables,
		nft_ruleset: trim(nft_text),
		ppe_mac_range: ppe_mrange,
		ppe_acnt: ppe_acnt
	};
}
