// SPDX-License-Identifier: GPL-2.0-or-later
// Pure topology compiler, validator & hardware-offload telemetry parser for Airoha AN7581/AN7583 PON L2 Bridge.
'use strict';

export const MANAGED_TAG       = '_airoha_pb';
export const MANAGED_PREFIX    = 'pb_';
export const BACKUP_DIR        = '/etc/airoha-pon-bridge';
export const SNAPSHOT_PATH     = '/etc/airoha-pon-bridge/snapshot.json';
export const MCAST_HW_SYSFS    = '/sys/module/airoha_ppe_ext/parameters/mcast_hw';

export function as_list(v) {
	if (type(v) == 'array')
		return v;
	if (type(v) == 'string' && trim(v) != '')
		return [trim(v)];
	return [];
}

export function is_truthy(v) {
	if (v === true || v === 1)
		return true;
	let s = lc(trim('' + (v ?? '')));
	return s == '1' || s == 'true' || s == 'yes' || s == 'on';
}

export function valid_id(val) {
	let s = trim('' + (val ?? ''));
	return match(s, /^[a-z][a-z0-9_]{0,9}$/) ? s : null;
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

export function valid_iface_name(val) {
	let s = trim('' + (val ?? ''));
	return match(s, /^[a-zA-Z0-9][a-zA-Z0-9._-]{0,14}$/) ? s : null;
}

/**
 * Parse a tagged port token like "lan1:43" or "lan1" (falling back to default_vid).
 */
export function parse_tagged_port(raw, default_vid) {
	let s = trim('' + (raw ?? ''));
	if (s == '')
		return null;
	let parts = split(s, ':');
	if (length(parts) == 1) {
		let p = trim(parts[0]);
		if (!match(p, /^lan[1-5]$/))
			return null;
		return { port: p, vid: default_vid };
	}
	if (length(parts) == 2) {
		let p = trim(parts[0]);
		let v = valid_vid(parts[1]);
		if (!match(p, /^lan[1-5]$/) || v == null)
			return null;
		return { port: p, vid: v };
	}
	return null;
}

/**
 * Parse /sys/bus/platform/devices/*.pon/data_path output.
 */
export function parse_pon_data_path(text) {
	let res = {
		available: false,
		configured: false,
		paths: 0,
		unicast_paths: 0,
		mcast_paths: 0,
		vlans: [],
		has_dscp_unmarked: false,
		entries: []
	};
	if (!text || trim(text) == '')
		return res;

	res.available = true;
	let seen_vid = {};
	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		let hm = match(line, /^configured=([01])[ \t]+error=(-?[0-9]+)[ \t]+epoch=([0-9]+)[ \t]+paths=([0-9]+)/);
		if (hm) {
			res.configured = hm[1] == '1';
			res.paths = int(hm[4]);
			continue;
		}
		if (substr(line, 0, 4) == 'gem=') {
			let gm = match(line, /gem=([0-9]+)/);
			let im = match(line, /index=([0-9]+)/);
			let tm = match(line, /tcont=([0-9]+)/);
			let vm = match(line, /vlan=([0-9]+)/);
			let mm = match(line, /multicast=([01])/);
			let um = match(line, /unmarked=([0-9]+)/);
			let vid = vm ? int(vm[1]) : 65535;
			let is_mc = mm ? (mm[1] == '1') : false;
			let unmarked = um ? int(um[1]) : 0;
			if (is_mc)
				res.mcast_paths++;
			else {
				res.unicast_paths++;
				if (unmarked == 1)
					res.has_dscp_unmarked = true;
			}
			if (vid >= 1 && vid <= 4094 && !exists(seen_vid, '' + vid)) {
				seen_vid['' + vid] = true;
				push(res.vlans, vid);
			}
			push(res.entries, {
				gem: gm ? int(gm[1]) : 0,
				index: im ? int(im[1]) : 0,
				tcont: tm ? int(tm[1]) : 0,
				vlan: vid,
				multicast: is_mc,
				unmarked: unmarked
			});
		}
	}
	sort(res.vlans, (a, b) => a - b);
	return res;
}

/**
 * Parse /sys/kernel/debug/<dev>.ethernet/state output.
 */
export function parse_fe_state(text) {
	let res = {
		available: false,
		enabled: false,
		prepared: false,
		pon_attached: false,
		bindings: 0,
		error: 0,
		flows: 0,
		bridge_flows: 0,
		installs: 0,
		deletes: 0,
		raw: text ? trim(text) : ''
	};
	if (!text || trim(text) == '')
		return res;

	let s = trim(text);
	if (index(s, 'available=1') >= 0)
		res.available = true;
	let m;
	if ((m = match(s, /(^|[ \t])enabled=([01])([ \t]|$)/)))
		res.enabled = m[2] == '1';
	if ((m = match(s, /(^|[ \t])prepared=([01])([ \t]|$)/)))
		res.prepared = m[2] == '1';
	if ((m = match(s, /(^|[ \t])pon_attached=([01])([ \t]|$)/)))
		res.pon_attached = m[2] == '1';
	if ((m = match(s, /(^|[ \t])bindings=([0-9]+)([ \t]|$)/)))
		res.bindings = int(m[2]);
	if ((m = match(s, /(^|[ \t])error=(-?[0-9]+)([ \t]|$)/)))
		res.error = int(m[2]);
	if ((m = match(s, /(^|[ \t])flows=([0-9]+)([ \t]|$)/)))
		res.flows = int(m[2]);
	if ((m = match(s, /(^|[ \t])bridge_flows=([0-9]+)([ \t]|$)/)))
		res.bridge_flows = int(m[2]);
	if ((m = match(s, /(^|[ \t])installs=([0-9]+)([ \t]|$)/)))
		res.installs = int(m[2]);
	if ((m = match(s, /(^|[ \t])deletes=([0-9]+)([ \t]|$)/)))
		res.deletes = int(m[2]);
	return res;
}

/**
 * Parse /sys/kernel/debug/<dev>.ethernet/flows and return active L2 bridge hardware entries.
 */
export function parse_fe_bridge_flows(text) {
	let res = {
		available: false,
		total: 0,
		bridge_count: 0,
		entries: []
	};
	if (text == null)
		return res;
	res.available = true;
	for (let raw in split(text, '\n')) {
		let line = trim(raw);
		if (line == '')
			continue;
		let km = match(line, /^(ipv4|ipv6|bridge)[ \t]+/);
		if (!km)
			continue;
		res.total++;
		if (km[1] != 'bridge')
			continue;
		res.bridge_count++;
		if (length(res.entries) >= 64)
			continue;
		let im = match(line, /(^|[ \t])in=([^ \t]+)/);
		let om = match(line, /(^|[ \t])out=([^ \t]+)/);
		let hm = match(line, /(^|[ \t])hash=([0-9]+)/);
		let pm = match(line, /(^|[ \t])proto=([0-9]+)/);
		let mm = match(line, /(^|[ \t])mce=([0-9]+)/);
		let sm = match(line, /(^|[ \t])hsrc=([0-9a-fA-F:]{17})/);
		let dm = match(line, /(^|[ \t])dst=([0-9a-fA-F:]{17})/);
		let dq = index(line, ' deepq=1') >= 0;
		push(res.entries, {
			in_dev: im ? im[2] : '',
			out_dev: om ? om[2] : '',
			hash: hm ? int(hm[2]) : 0,
			proto: pm ? int(pm[2]) : 0,
			mcast: mm != null,
			mce: mm ? int(mm[2]) : null,
			deepq: dq,
			src_mac: sm ? lc(sm[2]) : '',
			dst_mac: dm ? lc(dm[2]) : ''
		});
	}
	return res;
}

/**
 * Parse `nft --terse --json list flowtables inet` with fallback detection for nftables 1.1.x
 * JSON omission of "flags": ["offload"].
 */
export function parse_flowtables(json_raw, fe_state, text_raw) {
	let res = {
		available: false,
		hw_offload: false,
		devices: [],
		flowtables: []
	};
	if (json_raw && trim(json_raw) != '') {
		try {
			let parsed = json(json_raw);
			if (parsed && type(parsed.nftables) == 'array') {
				res.available = true;
				let seen = {};
				for (let item in parsed.nftables) {
					if (!item || type(item.flowtable) != 'object')
						continue;
					let ft = item.flowtable;
					let flags = as_list(ft.flags);
					let hw = index(flags, 'offload') >= 0;
					if (hw)
						res.hw_offload = true;
					let devs = as_list(ft.dev);
					for (let d in devs) {
						if (!exists(seen, d)) {
							seen[d] = true;
							push(res.devices, d);
						}
					}
					push(res.flowtables, {
						table: ft.table || '',
						name: ft.name || '',
						hw_offload: hw,
						devices: devs
					});
				}
			}
		} catch (e) {}
	}
	if (res.available && !res.hw_offload) {
		if ((fe_state && fe_state.bindings > 0) || (text_raw && index(text_raw, 'flags offload') >= 0)) {
			res.hw_offload = true;
			for (let f in res.flowtables)
				f.hw_offload = true;
		}
	}
	return res;
}

/**
 * Verify all kernel prerequisites for Airoha PPE L2 bridge hardware offload on a bridge rule:
 *  - fe_bridge.c:246 -> rtl_fe_is_enabled() && rtl_fe_has_bindings()
 *  - fe_main.c:2707  -> airoha_ppe_offload() checks port->bindings > 0 on BOTH ingress and egress ports
 *                       and pon_attached == 1 when pon0 is involved.
 */
export function detect_bridge_hw_offload(fe_state, ft, meta) {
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
		add_phys(meta.uplink_dev);
		for (let m in (meta.physical_ports || []))
			add_phys(m);
	}

	if (!ft || !ft.hw_offload) {
		return {
			supported: false,
			reason: 'hw_flowtable_inactive',
			required_ports: req_ports,
			missing_ports: req_ports
		};
	}
	if (fe_state && fe_state.available && !fe_state.enabled) {
		return {
			supported: false,
			reason: 'fe_disabled',
			required_ports: req_ports,
			missing_ports: req_ports
		};
	}
	if (fe_state && fe_state.available && index(req_ports, 'pon0') >= 0 && !fe_state.pon_attached) {
		return {
			supported: false,
			reason: 'pon_not_attached',
			required_ports: req_ports,
			missing_ports: ['pon0']
		};
	}

	let ft_devs = ft.devices || [];
	let missing = [];
	for (let p in req_ports) {
		if (index(ft_devs, p) < 0)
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
		reason: 'flowtable_bound',
		required_ports: req_ports,
		missing_ports: []
	};
}

/**
 * Load /etc/config/airoha_pon_bridge via UCI cursor.
 */
export function load_config(u) {
	let cfg = {
		global: {
			enabled: false,
			manage_firewall: true,
			ensure_hw_offload: true,
			disable_native_wan: true,
			allow_lan_lockout: false
		},
		bridges: []
	};
	if (!u || !u.load('airoha_pon_bridge'))
		return cfg;

	let g = u.get_all('airoha_pon_bridge', 'global') || {};
	cfg.global.enabled = is_truthy(g.enabled ?? '0');
	cfg.global.manage_firewall = is_truthy(g.manage_firewall ?? '1');
	cfg.global.ensure_hw_offload = is_truthy(g.ensure_hw_offload ?? '1');
	cfg.global.disable_native_wan = is_truthy(g.disable_native_wan ?? '1');
	cfg.global.allow_lan_lockout = is_truthy(g.allow_lan_lockout ?? '0');

	u.foreach('airoha_pon_bridge', 'bridge', function(s) {
		let id = s['.name'] || '';
		if (id == '')
			return;
		push(cfg.bridges, {
			id: id,
			enabled: is_truthy(s.enabled ?? '1'),
			name: trim('' + (s.name || id)),
			uplink_dev: trim('' + (s.uplink_dev || 'pon0')),
			vid: trim('' + (s.vid ?? '')),
			pcp: trim('' + (s.pcp ?? '')),
			untagged_ports: as_list(s.untagged_ports),
			tagged_ports: as_list(s.tagged_ports),
			isolate: is_truthy(s.isolate ?? '1'),
			igmp_snooping: is_truthy(s.igmp_snooping ?? '0')
		});
	});
	return cfg;
}

export function inspect_multiwan(u) {
	let res = { installed: false, enabled: false };
	if (!u || !u.load('airoha_multiwan'))
		return res;
	res.installed = true;
	let g = u.get_all('airoha_multiwan', 'global') || {};
	res.enabled = is_truthy(g.enabled ?? '0');
	return res;
}

export function inspect_iptv_v2(u) {
	let res = { installed: false, active: false, upstream_vid: null, mcast_vid: null, downstream_ports: [] };
	if (!u || !u.load('airoha_iptv_v2'))
		return res;
	res.installed = true;
	let g = u.get_all('airoha_iptv_v2', 'global') || {};
	let up = u.get_all('airoha_iptv_v2', 'uplink') || {};
	let mode = trim('' + (g.mode || 'off'));
	res.active = is_truthy(g.enabled ?? '0') && mode != 'off';
	res.upstream_vid = is_truthy(up.upstream_tagged ?? '1') ? valid_vid(up.upstream_vid) : null;
	res.mcast_vid = valid_vid(up.mcast_vid);
	res.downstream_ports = as_list(up.lan_ports || up.downstream_ports);
	return res;
}

export function inspect_network(u) {
	let res = {
		br_lan_section: null,
		br_lan_ports: [],
		bridged_ports: {},
		vlan_by_key: {},
		managed_bridges: {},
		native_wans: [],
		pon_vlans: [],
		pon_vlan_items: []
	};
	let seen_pon_vid = {};
	let dev_pon_vlans = [];
	function record_pon_vid(dev, iface) {
		let m = match(trim('' + (dev || '')), /^pon0\.([0-9]+)$/);
		if (m) {
			let v = valid_vid(m[1]);
			if (v != null && !exists(seen_pon_vid, '' + v)) {
				seen_pon_vid['' + v] = true;
				push(res.pon_vlans, v);
				push(res.pon_vlan_items, { vid: v, source: 'uci_iface', iface: iface || '' });
			}
		}
	}
	if (!u || !u.load('network'))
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
		if (s.type == 'bridge' && dname == 'br-lan') {
			res.br_lan_section = sec;
			res.br_lan_ports = as_list(s.ports);
			for (let p in res.br_lan_ports) {
				let pn = trim('' + p);
				if (pn != '' && !match(pn, /^lan[1-5]$/))
					res.bridged_ports[pn] = dname;
			}
			return;
		}
		if (s.type == 'bridge' && dname != '') {
			for (let p in as_list(s.ports)) {
				let pn = trim('' + p);
				if (pn != '')
					res.bridged_ports[pn] = dname;
			}
		} else if (s.type == '8021q' && dname != '') {
			let parent = trim('' + (s.ifname || ''));
			let vid = valid_vid(s.vid);
			if (parent == 'pon0' && vid != null)
				push(dev_pon_vlans, vid);
			if (parent != '' && vid != null) {
				let canon = sprintf('%s.%d', parent, vid);
				if (dname != canon)
					res.vlan_by_key[sprintf('%s:%d', parent, vid)] = dname;
			}
		}
	});

	u.foreach('network', 'interface', function(s) {
		let sec = s['.name'] || '';
		if (sec == '' || sec == 'loopback' || sec == 'lan')
			return;
		if (s[MANAGED_TAG] == '1' || substr(sec, 0, length(MANAGED_PREFIX)) == MANAGED_PREFIX)
			return;
		let dev = trim('' + (s.device || s.ifname || ''));
		if (dev == '' || dev == 'lo' || dev == 'br-lan' || substr(dev, 0, 1) == '@')
			return;
		record_pon_vid(dev, sec);
		push(res.native_wans, {
			iface: sec,
			proto: lc(trim('' + (s.proto || ''))),
			device: dev,
			disabled: is_truthy(s.disabled ?? '0')
		});
	});
	for (let dv in dev_pon_vlans) {
		if (!exists(seen_pon_vid, '' + dv)) {
			seen_pon_vid['' + dv] = true;
			push(res.pon_vlans, dv);
			push(res.pon_vlan_items, { vid: dv, source: 'uci_dev', iface: '' });
		}
	}
	return res;
}

export function inspect_firewall(u) {
	let res = {
		available: false,
		defaults_section: null,
		flow_offloading: false,
		flow_offloading_hw: false,
		wan_zone_section: null,
		wan_zone_networks: []
	};
	if (!u || !u.load('firewall'))
		return res;
	res.available = true;
	u.foreach('firewall', 'defaults', function(s) {
		if (!res.defaults_section) {
			res.defaults_section = s['.name'];
			res.flow_offloading = is_truthy(s.flow_offloading ?? '0');
			res.flow_offloading_hw = is_truthy(s.flow_offloading_hw ?? '0');
		}
	});
	u.foreach('firewall', 'zone', function(s) {
		if (!res.wan_zone_section && s.name == 'wan') {
			res.wan_zone_section = s['.name'];
			res.wan_zone_networks = as_list(s.network);
		}
	});
	return res;
}

/**
 * Compile validated UCI device / interface / firewall / sysfs plan from config + environment.
 */
export function compile_plan(raw_cfg, env) {
	let errors = [];
	let warnings = [];
	let g = (raw_cfg && raw_cfg.global) || {};
	let enabled = is_truthy(g.enabled ?? '0');
	let manage_fw = is_truthy(g.manage_firewall ?? '1');
	let ensure_hw = is_truthy(g.ensure_hw_offload ?? '1');
	let disable_native = is_truthy(g.disable_native_wan ?? '1');
	let allow_lockout = is_truthy(g.allow_lan_lockout ?? '0');

	let e = env || {};
	let present_ports = e.present_ports || ['lan1', 'lan2', 'lan3', 'lan4'];
	let net_info = e.network || { br_lan_ports: [], bridged_ports: {}, vlan_by_key: {}, managed_bridges: {}, native_wans: [] };
	let fw_info = e.firewall || { available: true, flow_offloading: true, flow_offloading_hw: true };
	let mwan_info = e.multiwan || { installed: false, enabled: false };
	let iptv_info = e.iptv_v2 || { installed: false, active: false, upstream_vid: null, mcast_vid: null, downstream_ports: [] };
	let pon_dp = e.pon_data_path || null;

	if (enabled && mwan_info.enabled) {
		push(errors, {
			code: 'MULTIWAN_ACTIVE',
			message: 'luci-app-airoha-multiwan is currently enabled; disable Multi-WAN or configure L2 bridging inside Multi-WAN to avoid conflicting br-lan / pon0 management'
		});
	}

	let devices = [];
	let interfaces = [];
	let wan_zone_ifaces = [];
	let isolated_ports = [];
	let disable_ifaces = [];
	let disable_seen = {};
	let created_devs = {};
	let bridge_meta = {};

	let seen_ids = {};
	let seen_uplinks = {};
	let transparent_uplinks = {};
	let tagged_uplinks = {};
	let claimed_untagged = {};
	let claimed_tagged = {};
	let active_bridges = 0;
	let need_mcast_hw = false;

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

	for (let raw_b in ((raw_cfg && raw_cfg.bridges) || [])) {
		let bid = valid_id(raw_b.id);
		if (!bid) {
			push(errors, {
				code: 'BAD_BRIDGE_ID',
				message: sprintf('Invalid bridge ID "%s" (use 1-10 lowercase letters, digits, or underscore starting with a letter)', '' + (raw_b.id ?? ''))
			});
			continue;
		}
		if (exists(seen_ids, bid)) {
			push(errors, { code: 'DUP_BRIDGE_ID', bridge: bid, message: sprintf('Duplicate bridge ID "%s"', bid) });
			continue;
		}
		seen_ids[bid] = true;

		let b_en = is_truthy(raw_b.enabled ?? '1');
		if (!b_en)
			continue;
		active_bridges++;

		let uplink = valid_iface_name(raw_b.uplink_dev || 'pon0');
		if (!uplink) {
			push(errors, { code: 'BAD_UPLINK', bridge: bid, message: sprintf('Bridge %s has invalid uplink device', bid) });
			continue;
		}
		let raw_vid = trim('' + (raw_b.vid ?? ''));
		let vid = (raw_vid == '') ? null : valid_vid(raw_vid);
		if (raw_vid != '' && vid == null) {
			push(errors, { code: 'BAD_VID', bridge: bid, message: sprintf('Bridge %s has invalid VLAN ID "%s" (expected 1-4094 or blank)', bid, raw_vid) });
			continue;
		}
		let pcp = valid_pcp(raw_b.pcp ?? '');
		if (pcp == null) {
			push(errors, { code: 'BAD_PCP', bridge: bid, message: sprintf('Bridge %s has invalid 802.1p PCP "%s" (expected 0-7 or blank)', bid, '' + raw_b.pcp) });
			continue;
		}

		let up_key = sprintf('%s:%s', uplink, vid != null ? ('' + vid) : 'raw');
		if (exists(seen_uplinks, up_key)) {
			push(errors, {
				code: 'DUP_UPLINK_BRIDGE',
				bridge: bid,
				uplink: up_key,
				message: sprintf('Bridges %s and %s share the same uplink %s; combine their LAN ports into a single bridge rule to avoid kernel -EBUSY', seen_uplinks[up_key], bid, up_key)
			});
			continue;
		}
		seen_uplinks[up_key] = bid;
		if (vid == null)
			transparent_uplinks[uplink] = bid;
		else
			tagged_uplinks[uplink] = bid;

		if (iptv_info.active && vid != null && (vid == iptv_info.upstream_vid || vid == iptv_info.mcast_vid)) {
			push(errors, {
				code: 'IPTV_V2_CONFLICT',
				bridge: bid,
				vid: vid,
				message: sprintf('Bridge %s uses VLAN %d which is managed by active IPTV v2', bid, vid)
			});
		}

		let dev_slug = replace(uplink, /[^a-zA-Z0-9]/g, '_');
		let base_dev = (vid != null) ? sprintf('%s.%d', uplink, vid) : uplink;

		if (vid != null) {
			let vk = sprintf('%s:%d', uplink, vid);
			if (net_info.vlan_by_key && exists(net_info.vlan_by_key, vk)) {
				push(errors, {
					code: 'UNMANAGED_VLAN_CONFLICT',
					bridge: bid,
					device: net_info.vlan_by_key[vk],
					message: sprintf('Unmanaged 802.1Q device %s already uses %s VLAN %d; remove it in Network -> Interfaces -> Devices first', net_info.vlan_by_key[vk], uplink, vid)
				});
			}
			let vopts = {
				type: '8021q',
				ifname: uplink,
				vid: '' + vid,
				name: base_dev
			};
			if (pcp != '')
				vopts.egress_qos_mapping = [sprintf('0:%s', pcp)];
			add_device(sprintf('%sv_%s_%d', MANAGED_PREFIX, dev_slug, vid), vopts);
		}

		if (net_info.bridged_ports && exists(net_info.bridged_ports, base_dev)) {
			push(errors, {
				code: 'UNMANAGED_BRIDGE_CONFLICT',
				bridge: bid,
				device: base_dev,
				owner: net_info.bridged_ports[base_dev],
				message: sprintf('Uplink device %s is already enslaved in unmanaged bridge %s; remove %s from %s first', base_dev, net_info.bridged_ports[base_dev], base_dev, net_info.bridged_ports[base_dev])
			});
		}

		/* Check native WAN interfaces using the same uplink device (or any pon0.<vid> when transparent). */
		let up_dot = uplink + '.';
		for (let nw in (net_info.native_wans || [])) {
			if (nw.disabled)
				continue;
			let shares = (nw.device == base_dev)
				|| (vid == null && (nw.device == uplink || substr(nw.device, 0, length(up_dot)) == up_dot));
			if (!shares)
				continue;
			if (disable_native) {
				if (!exists(disable_seen, nw.iface)) {
					disable_seen[nw.iface] = true;
					push(disable_ifaces, nw.iface);
				}
			} else {
				push(warnings, {
					code: 'NATIVE_WAN_CONFLICT',
					bridge: bid,
					iface: nw.iface,
					device: nw.device,
					message: sprintf('Active OpenWrt interface "%s" still uses %s; enable "Auto-disable conflicting native WAN" or disable it manually to avoid DHCP/PPPoE interference', nw.iface, nw.device)
				});
			}
		}

		let down_devs = [];
		let down_seen = {};
		let phys_ports = [];
		let phys_seen = {};
		let b_untagged = [];
		let b_tagged = [];

		for (let raw_p in as_list(raw_b.untagged_ports)) {
			let p = trim('' + raw_p);
			if (p == '')
				continue;
			if (index(present_ports, p) < 0) {
				push(errors, { code: 'BAD_PORT', bridge: bid, port: p, message: sprintf('Bridge %s references unavailable LAN port "%s"', bid, p) });
				continue;
			}
			if (exists(claimed_untagged, p)) {
				push(errors, { code: 'DUP_PORT_UNTAGGED', bridge: bid, port: p, message: sprintf('LAN port %s is assigned untagged to both %s and %s', p, claimed_untagged[p], bid) });
				continue;
			}
			if (iptv_info.active && index(iptv_info.downstream_ports, p) >= 0) {
				push(errors, { code: 'IPTV_V2_CONFLICT', bridge: bid, port: p, message: sprintf('LAN port %s is already used by active IPTV v2', p) });
				continue;
			}
			if (net_info.bridged_ports && exists(net_info.bridged_ports, p)) {
				push(errors, {
					code: 'UNMANAGED_BRIDGE_CONFLICT',
					bridge: bid,
					device: p,
					owner: net_info.bridged_ports[p],
					message: sprintf('LAN port %s is already enslaved in unmanaged bridge %s; remove it from %s first', p, net_info.bridged_ports[p], net_info.bridged_ports[p])
				});
				continue;
			}
			claimed_untagged[p] = bid;
			push(b_untagged, p);
			if (!exists(down_seen, p)) {
				down_seen[p] = true;
				push(down_devs, p);
			}
			if (!exists(phys_seen, p)) {
				phys_seen[p] = true;
				push(phys_ports, p);
			}
		}

		for (let raw_t in as_list(raw_b.tagged_ports)) {
			let parsed = parse_tagged_port(raw_t, vid);
			if (!parsed) {
				push(errors, { code: 'BAD_TAGGED_PORT', bridge: bid, token: '' + raw_t, message: sprintf('Bridge %s has invalid tagged port entry "%s" (use <lanX>:<vid>)', bid, '' + raw_t) });
				continue;
			}
			if (parsed.vid == null) {
				push(errors, { code: 'TAGGED_NEEDS_VID', bridge: bid, port: parsed.port, message: sprintf('Bridge %s tagged port %s requires an explicit VLAN ID when uplink is transparent', bid, parsed.port) });
				continue;
			}
			if (index(present_ports, parsed.port) < 0) {
				push(errors, { code: 'BAD_PORT', bridge: bid, port: parsed.port, message: sprintf('Bridge %s references unavailable LAN port "%s"', bid, parsed.port) });
				continue;
			}
			let tk = sprintf('%s:%d', parsed.port, parsed.vid);
			if (exists(claimed_tagged, tk)) {
				push(errors, { code: 'DUP_PORT_TAGGED', bridge: bid, token: tk, message: sprintf('Tagged VLAN %s is assigned to both %s and %s', tk, claimed_tagged[tk], bid) });
				continue;
			}
			claimed_tagged[tk] = bid;
			let tdev = sprintf('%s.%d', parsed.port, parsed.vid);
			if (net_info.vlan_by_key && exists(net_info.vlan_by_key, tk)) {
				push(errors, {
					code: 'UNMANAGED_VLAN_CONFLICT',
					bridge: bid,
					device: net_info.vlan_by_key[tk],
					message: sprintf('Unmanaged 802.1Q device %s already uses %s VLAN %d; remove it first', net_info.vlan_by_key[tk], parsed.port, parsed.vid)
				});
			}
			if (net_info.bridged_ports && exists(net_info.bridged_ports, tdev)) {
				push(errors, {
					code: 'UNMANAGED_BRIDGE_CONFLICT',
					bridge: bid,
					device: tdev,
					owner: net_info.bridged_ports[tdev],
					message: sprintf('Tagged device %s is already enslaved in unmanaged bridge %s; remove it first', tdev, net_info.bridged_ports[tdev])
				});
			}
			push(b_tagged, tk);
			add_device(sprintf('%sdv_%s_%d', MANAGED_PREFIX, parsed.port, parsed.vid), {
				type: '8021q',
				ifname: parsed.port,
				vid: '' + parsed.vid,
				name: tdev
			});
			if (!exists(down_seen, tdev)) {
				down_seen[tdev] = true;
				push(down_devs, tdev);
			}
			if (!exists(phys_seen, parsed.port)) {
				phys_seen[parsed.port] = true;
				push(phys_ports, parsed.port);
			}
		}

		if (length(down_devs) == 0) {
			push(errors, {
				code: 'BRIDGE_NO_PORTS',
				bridge: bid,
				message: sprintf('Bridge %s (%s) must have at least one downstream LAN port selected', bid, raw_b.name || bid)
			});
			continue;
		}

		let br_name = sprintf('br-pb_%s', substr(bid, 0, 9));
		let iface_id = sprintf('%s%s', MANAGED_PREFIX, bid);
		let igmp = is_truthy(raw_b.igmp_snooping ?? '0');
		let iso = is_truthy(raw_b.isolate ?? '1');
		if (igmp)
			need_mcast_hw = true;

		add_device(sprintf('%sbr_%s', MANAGED_PREFIX, bid), {
			type: 'bridge',
			name: br_name,
			ports: [base_dev, ...down_devs],
			vlan_filtering: '0',
			igmp_snooping: igmp ? '1' : '0'
		});
		push(interfaces, {
			id: iface_id,
			proto: 'none',
			device: br_name,
			auto: '1',
			[MANAGED_TAG]: '1'
		});
		push(wan_zone_ifaces, iface_id);

		if (iso && length(down_devs) >= 2) {
			for (let dd in down_devs)
				push(isolated_ports, dd);
		}

		bridge_meta[bid] = {
			id: bid,
			name: raw_b.name || bid,
			uplink_dev: uplink,
			base_dev: base_dev,
			vid: vid,
			pcp: pcp,
			bridge_dev: br_name,
			iface_id: iface_id,
			untagged_ports: b_untagged,
			tagged_ports: b_tagged,
			down_devs: down_devs,
			physical_ports: phys_ports,
			isolate: iso,
			igmp_snooping: igmp
		};
	}

	for (let up in keys(transparent_uplinks)) {
		if (exists(tagged_uplinks, up)) {
			push(warnings, {
				code: 'UPLINK_TRANSPARENT_MIX',
				uplink: up,
				message: sprintf('Uplink %s mixes a transparent bridge (%s) with a VLAN-tagged bridge (%s); prefer separate VLAN bridges when possible', up, transparent_uplinks[up], tagged_uplinks[up])
			});
		}
	}

	/* Compute remaining br-lan physical ports (only untagged-bridged ports are detached from br-lan;
	 * never reclaim ports belonging to an unmanaged bridge). */
	let lan_ports = [];
	for (let p in present_ports) {
		if (!exists(claimed_untagged, p) && !(net_info.bridged_ports && exists(net_info.bridged_ports, p)))
			push(lan_ports, p);
	}

	if (enabled && active_bridges == 0) {
		push(warnings, {
			code: 'NO_ACTIVE_BRIDGES',
			message: 'PON L2 Bridge is enabled but no bridge rules are enabled yet'
		});
	}

	if (enabled && active_bridges > 0 && length(lan_ports) == 0 && !allow_lockout) {
		push(errors, {
			code: 'LAN_LOCKOUT',
			message: 'At least one LAN port must stay in br-lan so you are not locked out of LuCI/SSH (leave one gigabit port free or enable "Allow removing all management ports")'
		});
	}

	if (enabled && active_bridges > 0 && !manage_fw) {
		push(warnings, {
			code: 'BRIDGE_FW_ZONE_UNMANAGED',
			message: 'Firewall wan-zone auto-binding is off; make sure every pb_* bridge interface is in a firewall zone with Hardware Flow Offloading enabled, otherwise L2 bridging falls back to CPU'
		});
	}

	if (enabled && active_bridges > 0 && !ensure_hw && fw_info.available && (!fw_info.flow_offloading || !fw_info.flow_offloading_hw)) {
		push(warnings, {
			code: 'HW_OFFLOAD_DISABLED',
			message: 'Firewall Software/Hardware Flow Offloading is currently disabled; enable it (or check "Auto-enable Firewall HW Flow Offloading") for 0% CPU hardware L2 bridging'
		});
	}

	if (pon_dp && pon_dp.available && pon_dp.has_dscp_unmarked && active_bridges > 0) {
		push(warnings, {
			code: 'ITU_DSCP_UNMARKED',
			message: 'OLT OMCI configured DSCP-to-Pbit mapping (unmarked=1) on a unicast GEM; upstream L2 bridge flows may safely fall back to CPU while downstream remains hardware-offloaded'
		});
	}

	return {
		ok: length(errors) == 0,
		errors: errors,
		warnings: warnings,
		active_bridges: active_bridges,
		bridge_meta: bridge_meta,
		plan: {
			devices: devices,
			interfaces: interfaces,
			wan_zone_ifaces: wan_zone_ifaces,
			lan_ports: lan_ports,
			disable_ifaces: disable_ifaces,
			isolated_ports: isolated_ports,
			need_mcast_hw: need_mcast_hw,
			manage_firewall: manage_fw,
			ensure_hw_offload: ensure_hw
		}
	};
}
