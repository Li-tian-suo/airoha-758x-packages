#!/usr/bin/env ucode
// SPDX-License-Identifier: GPL-2.0-or-later
// Host unit tests for luci-app-airoha-pon-bridge (pon_bridge.uc).
'use strict';

import * as pb from 'airoha.pon_bridge';

let total = 0;
let passed = 0;
let failed = 0;

function check(cond, msg) {
	total++;
	if (cond) {
		passed++;
	} else {
		failed++;
		warn(sprintf('FAIL: %s\n', msg));
	}
}

function has_code(list, code) {
	for (let it in (list || [])) {
		if (it.code == code)
			return true;
	}
	return false;
}

function find_by_id(list, id) {
	for (let it in (list || [])) {
		if (it.id == id)
			return it;
	}
	return null;
}

function mock_uci(store) {
	return {
		load: function(pkg) {
			return exists(store, pkg);
		},
		get_all: function(pkg, sec) {
			if (!exists(store, pkg))
				return null;
			for (let s in store[pkg]) {
				if (s['.name'] == sec)
					return s;
			}
			return null;
		},
		foreach: function(pkg, stype, cb) {
			if (!exists(store, pkg))
				return;
			for (let s in store[pkg]) {
				if (stype == null || s['.type'] == stype)
					cb(s);
			}
		}
	};
}

/* 1. parse_pon_data_path */
{
	let sample =
		'configured=1 error=0 epoch=42 paths=3 session=23 profiles=1\n' +
		'gem=65534 index=8 alloc=65535 tcont=0 queue=0 vlan=65535 pbits=ff multicast=1 upstream_aes=0 downstream_pbits=ff vlan_exclude=00 unmarked=0\n' +
		'gem=1024 index=0 alloc=256 tcont=1 queue=0 vlan=41 pbits=ff multicast=0 upstream_aes=0 downstream_pbits=ff vlan_exclude=00 unmarked=0\n' +
		'gem=1025 index=1 alloc=257 tcont=1 queue=0 vlan=43 pbits=ff multicast=0 upstream_aes=0 downstream_pbits=ff vlan_exclude=00 unmarked=1\n';
	let dp = pb.parse_pon_data_path(sample);
	check(dp.available === true, 'dp available');
	check(dp.configured === true, 'dp configured');
	check(dp.paths === 3, 'dp paths=3');
	check(dp.unicast_paths === 2, 'dp unicast_paths=2');
	check(dp.mcast_paths === 1, 'dp mcast_paths=1');
	check(dp.has_dscp_unmarked === true, 'dp detects unmarked=1 on unicast GEM');
	check(length(dp.vlans) === 2 && dp.vlans[0] === 41 && dp.vlans[1] === 43, 'dp discovered VLANs [41, 43]');

	let empty_dp = pb.parse_pon_data_path('');
	check(empty_dp.available === false && length(empty_dp.vlans) === 0, 'empty dp handled');
}

/* 2. parse_fe_state & parse_fe_bridge_flows */
{
	let st = pb.parse_fe_state('available=1 enabled=1 prepared=1 pon_attached=1 bindings=5 error=0 flows=4 bridge_flows=2 installs=12 deletes=8\n');
	check(st.available && st.enabled && st.prepared && st.pon_attached, 'fe state flags');
	check(st.bindings === 5 && st.flows === 4 && st.bridge_flows === 2, 'fe state counters');

	let fl = pb.parse_fe_bridge_flows(
		'ipv4 in=lan2 out=pon0 hash=101\n' +
		'bridge in=pon0 out=lan1 hash=512 proto=34916 hsrc=aa:bb:cc:dd:ee:01 dst=11:22:33:44:55:02 deepq=1\n' +
		'bridge in=pon0 out=lan2 hash=513 mce=3 hsrc=aa:bb:cc:dd:ee:01 dst=01:00:5e:00:01:02\n'
	);
	check(fl.available && fl.total === 3 && fl.bridge_count === 2, 'fe flows counts');
	check(fl.entries[0].in_dev === 'pon0' && fl.entries[0].out_dev === 'lan1' && fl.entries[0].deepq === true && !fl.entries[0].mcast, 'fe unicast bridge flow parsed');
	check(fl.entries[0].src_mac === 'aa:bb:cc:dd:ee:01' && fl.entries[0].dst_mac === '11:22:33:44:55:02', 'fe bridge MACs parsed');
	check(fl.entries[1].mcast === true && fl.entries[1].mce === 3 && !fl.entries[1].deepq, 'fe mcast bridge flow parsed');
}

/* 3. parse_flowtables & detect_bridge_hw_offload */
{
	let ft_explicit = pb.parse_flowtables(
		'{"nftables":[{"flowtable":{"table":"fw4","name":"ft","flags":["offload"],"dev":["lan1","lan2","pon0"]}}]}',
		null, ''
	);
	check(ft_explicit.available && ft_explicit.hw_offload && length(ft_explicit.devices) === 3, 'ft explicit offload flag');

	/* nftables 1.1.x omits flags in JSON; fallback via fe_state.bindings > 0 */
	let ft_nft11 = pb.parse_flowtables(
		'{"nftables":[{"flowtable":{"table":"fw4","name":"ft","dev":["lan1","pon0"]}}]}',
		{ available: true, enabled: true, pon_attached: true, bindings: 2 }, ''
	);
	check(ft_nft11.hw_offload === true, 'ft nftables 1.1.x bindings fallback');

	/* fallback via text_raw */
	let ft_text = pb.parse_flowtables(
		'{"nftables":[{"flowtable":{"table":"fw4","name":"ft","dev":["lan1","pon0"]}}]}',
		{ available: false, bindings: 0 },
		'table inet fw4 { flowtable ft { flags offload; devices = { lan1, pon0 }; } }'
	);
	check(ft_text.hw_offload === true, 'ft text fallback');

	let fe_ok = { available: true, enabled: true, pon_attached: true, bindings: 2 };
	let meta = { uplink_dev: 'pon0.41', physical_ports: ['lan1'] };

	let d1 = pb.detect_bridge_hw_offload(fe_ok, ft_nft11, meta);
	check(d1.supported === true && d1.reason === 'flowtable_bound', 'hw offload ready when pon0 & lan1 in ft');

	let d2 = pb.detect_bridge_hw_offload(fe_ok, { hw_offload: true, devices: ['pon0'] }, meta);
	check(!d2.supported && d2.reason === 'ports_not_in_flowtable' && d2.missing_ports[0] === 'lan1', 'detects missing lan1 in flowtable');

	let d3 = pb.detect_bridge_hw_offload(fe_ok, { hw_offload: false, devices: ['pon0', 'lan1'] }, meta);
	check(!d3.supported && d3.reason === 'hw_flowtable_inactive', 'detects inactive hw flowtable');

	let d4 = pb.detect_bridge_hw_offload({ available: true, enabled: false, pon_attached: true }, ft_nft11, meta);
	check(!d4.supported && d4.reason === 'fe_disabled', 'detects fe_disabled');

	let d5 = pb.detect_bridge_hw_offload({ available: true, enabled: true, pon_attached: false }, ft_nft11, meta);
	check(!d5.supported && d5.reason === 'pon_not_attached', 'detects pon_not_attached');
}

/* 4. UCI inspection helpers */
{
	let u = mock_uci({
		airoha_pon_bridge: [
			{ '.name': 'global', '.type': 'global', enabled: '1', manage_firewall: '1', ensure_hw_offload: '1', disable_native_wan: '1', allow_lan_lockout: '0' },
			{ '.name': 'internet', '.type': 'bridge', enabled: '1', name: 'Broadband', uplink_dev: 'pon0', vid: '41', pcp: '0', untagged_ports: ['lan1'], isolate: '1', igmp_snooping: '0' }
		],
		airoha_multiwan: [
			{ '.name': 'global', '.type': 'global', enabled: '0' }
		],
		airoha_iptv_v2: [
			{ '.name': 'global', '.type': 'global', enabled: '1', mode: 'bridge' },
			{ '.name': 'uplink', '.type': 'uplink', upstream_tagged: '1', upstream_vid: '43', mcast_vid: '45', lan_ports: ['lan3'] }
		],
		network: [
			{ '.name': 'cfg01', '.type': 'device', type: 'bridge', name: 'br-lan', ports: ['lan1', 'lan2', 'lan3', 'lan4'] },
			{ '.name': 'iptv_v', '.type': 'device', type: '8021q', ifname: 'pon0', vid: '3964', name: 'pon0.3964' },
			{ '.name': 'wan', '.type': 'interface', proto: 'pppoe', device: 'pon0.3961' },
			{ '.name': 'wan6', '.type': 'interface', proto: 'dhcpv6', device: 'pon0' }
		],
		firewall: [
			{ '.name': 'cfg01', '.type': 'defaults', flow_offloading: '1', flow_offloading_hw: '1' },
			{ '.name': 'cfg02', '.type': 'zone', name: 'wan', network: ['wan', 'wan6'] }
		]
	});

	let cfg = pb.load_config(u);
	check(cfg.global.enabled === true && length(cfg.bridges) === 1 && cfg.bridges[0].vid === '41', 'load_config parses global & bridges');
	let mw = pb.inspect_multiwan(u);
	check(mw.installed === true && mw.enabled === false, 'inspect_multiwan');
	let iptv = pb.inspect_iptv_v2(u);
	check(iptv.active === true && iptv.upstream_vid === 43 && iptv.mcast_vid === 45 && iptv.downstream_ports[0] === 'lan3', 'inspect_iptv_v2');
	let net = pb.inspect_network(u);
	check(net.br_lan_section === 'cfg01' && length(net.br_lan_ports) === 4 && length(net.native_wans) === 2, 'inspect_network');
	check(net.pon_vlans[0] === 3961 && net.pon_vlans[1] === 3964, 'inspect_network prioritizes WAN pon0.<vid> before device 8021q VLANs');
	check(length(net.pon_vlan_items) === 2 && net.pon_vlan_items[0].source === 'uci_iface' && net.pon_vlan_items[0].iface === 'wan' && net.pon_vlan_items[1].source === 'uci_dev', 'inspect_network tracks VLAN provenance');
	let fw = pb.inspect_firewall(u);
	check(fw.available && fw.flow_offloading && fw.flow_offloading_hw && fw.wan_zone_section === 'cfg02', 'inspect_firewall');
}

/* 5. compile_plan: PT1500 2.5G Broadband Pure Bridge */
{
	let cfg = {
		global: { enabled: true, manage_firewall: true, ensure_hw_offload: true, disable_native_wan: true, allow_lan_lockout: false },
		bridges: [{
			id: 'internet', enabled: true, name: 'Broadband', uplink_dev: 'pon0', vid: '41', pcp: '0',
			untagged_ports: ['lan1'], tagged_ports: [], isolate: true, igmp_snooping: false
		}]
	};
	let env = { present_ports: ['lan1', 'lan2', 'lan3', 'lan4'] };
	let r = pb.compile_plan(cfg, env);
	check(r.ok === true && length(r.errors) === 0, 'pure bridge compiles cleanly');
	let vdev = find_by_id(r.plan.devices, 'pb_v_pon0_41');
	check(vdev != null && vdev.type === '8021q' && vdev.name === 'pon0.41' && vdev.egress_qos_mapping[0] === '0:0', '8021q uplink device with PCP');
	let bdev = find_by_id(r.plan.devices, 'pb_br_internet');
	check(bdev != null && bdev.type === 'bridge' && bdev.name === 'br-pb_internet' && bdev.vlan_filtering === '0' && bdev.igmp_snooping === '0', 'bridge device with vlan_filtering=0');
	check(length(bdev.ports) === 2 && bdev.ports[0] === 'pon0.41' && bdev.ports[1] === 'lan1', 'bridge ports [pon0.41, lan1]');
	let iface = find_by_id(r.plan.interfaces, 'pb_internet');
	check(iface != null && iface.proto === 'none' && iface.device === 'br-pb_internet' && iface.auto === '1', 'proto=none bridge interface');
	check(length(r.plan.wan_zone_ifaces) === 1 && r.plan.wan_zone_ifaces[0] === 'pb_internet', 'registered in wan zone for airoha_ppe_offload');
	check(length(r.plan.lan_ports) === 3 && index(r.plan.lan_ports, 'lan1') < 0, 'lan1 detached from br-lan');
	check(r.plan.need_mcast_hw === false && length(r.plan.isolated_ports) === 0, 'no mcast_hw & no isolate for single port');
}

/* 6. compile_plan: Full Transparent Bridge disables native wan/wan6 */
{
	let cfg = {
		global: { enabled: true, manage_firewall: true, ensure_hw_offload: true, disable_native_wan: true, allow_lan_lockout: false },
		bridges: [{
			id: 'allpass', enabled: true, name: 'Transparent', uplink_dev: 'pon0', vid: '',
			untagged_ports: ['lan1'], tagged_ports: [], isolate: true, igmp_snooping: false
		}]
	};
	let env = {
		present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
		network: {
			br_lan_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
			bridged_ports: {}, vlan_by_key: {}, managed_bridges: {},
			native_wans: [
				{ iface: 'wan', proto: 'pppoe', device: 'pon0.3961', disabled: false },
				{ iface: 'wan6', proto: 'dhcpv6', device: 'pon0', disabled: false }
			]
		}
	};
	let r = pb.compile_plan(cfg, env);
	check(r.ok === true, 'transparent bridge valid');
	check(length(r.plan.devices) === 1 && r.plan.devices[0].ports[0] === 'pon0', 'no 8021q device created for transparent bridge');
	check(length(r.plan.disable_ifaces) === 2 && index(r.plan.disable_ifaces, 'wan') >= 0 && index(r.plan.disable_ifaces, 'wan6') >= 0, 'auto-disables native wan & wan6');

	cfg.global.disable_native_wan = false;
	let r2 = pb.compile_plan(cfg, env);
	check(r2.ok === true && length(r2.plan.disable_ifaces) === 0 && has_code(r2.warnings, 'NATIVE_WAN_CONFLICT'), 'warns NATIVE_WAN_CONFLICT when auto-disable off');
}

/* 7. compile_plan: Single-Line Multiplexing (Internet untag lan1 + IPTV tag lan1:43) & Tagged-only keeps port in br-lan */
{
	let cfg = {
		global: { enabled: true, manage_firewall: true, ensure_hw_offload: true, disable_native_wan: true, allow_lan_lockout: false },
		bridges: [
			{ id: 'internet', enabled: true, name: 'Net', uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan1'], tagged_ports: [], isolate: true, igmp_snooping: false },
			{ id: 'iptv', enabled: true, name: 'IPTV', uplink_dev: 'pon0', vid: '43', untagged_ports: [], tagged_ports: ['lan1:43', 'lan2:43'], isolate: true, igmp_snooping: true }
		]
	};
	let r = pb.compile_plan(cfg, { present_ports: ['lan1', 'lan2', 'lan3', 'lan4'] });
	check(r.ok === true, 'single-line mux compiles cleanly');
	check(find_by_id(r.plan.devices, 'pb_dv_lan1_43') != null, 'creates lan1.43 8021q device');
	check(find_by_id(r.plan.devices, 'pb_dv_lan2_43') != null, 'creates lan2.43 8021q device');
	let br_iptv = find_by_id(r.plan.devices, 'pb_br_iptv');
	check(br_iptv != null && br_iptv.igmp_snooping === '1' && length(br_iptv.ports) === 3, 'iptv bridge has igmp_snooping=1 and 3 ports');
	check(r.plan.need_mcast_hw === true, 'need_mcast_hw=true for IPTV bridge');
	check(length(r.plan.isolated_ports) === 2 && index(r.plan.isolated_ports, 'lan1.43') >= 0 && index(r.plan.isolated_ports, 'lan2.43') >= 0, 'multi-port bridge sets isolated_ports');
	check(index(r.plan.lan_ports, 'lan1') < 0 && index(r.plan.lan_ports, 'lan2') >= 0, 'lan1 detached, tagged-only lan2 kept in br-lan');
	check(length(r.plan.wan_zone_ifaces) === 2, 'both pb_internet & pb_iptv registered in wan zone');
}

/* 8. compile_plan: Validation guards & conflict detection */
{
	/* LAN_LOCKOUT */
	let lockout_cfg = {
		global: { enabled: true, allow_lan_lockout: false },
		bridges: [{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan1', 'lan2'] }]
	};
	let rl = pb.compile_plan(lockout_cfg, { present_ports: ['lan1', 'lan2'] });
	check(!rl.ok && has_code(rl.errors, 'LAN_LOCKOUT'), 'blocks LAN_LOCKOUT');
	lockout_cfg.global.allow_lan_lockout = true;
	let rl2 = pb.compile_plan(lockout_cfg, { present_ports: ['lan1', 'lan2'] });
	check(rl2.ok === true, 'allows lockout when override enabled');

	/* MULTIWAN_ACTIVE */
	let rmw = pb.compile_plan(
		{ global: { enabled: true }, bridges: [{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan1'] }] },
		{ present_ports: ['lan1', 'lan2'], multiwan: { installed: true, enabled: true } }
	);
	check(!rmw.ok && has_code(rmw.errors, 'MULTIWAN_ACTIVE'), 'blocks when Multi-WAN is active');

	/* DUP_UPLINK_BRIDGE */
	let rdup = pb.compile_plan(
		{
			global: { enabled: true },
			bridges: [
				{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan1'] },
				{ id: 'b2', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan2'] }
			]
		},
		{ present_ports: ['lan1', 'lan2', 'lan3'] }
	);
	check(!rdup.ok && has_code(rdup.errors, 'DUP_UPLINK_BRIDGE'), 'blocks duplicate uplink bridge');

	/* DUP_PORT_UNTAGGED & DUP_PORT_TAGGED */
	let rdupp = pb.compile_plan(
		{
			global: { enabled: true },
			bridges: [
				{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan1'], tagged_ports: ['lan2:43'] },
				{ id: 'b2', enabled: true, uplink_dev: 'pon0', vid: '42', untagged_ports: ['lan1'], tagged_ports: ['lan2:43'] }
			]
		},
		{ present_ports: ['lan1', 'lan2', 'lan3'] }
	);
	check(!rdupp.ok && has_code(rdupp.errors, 'DUP_PORT_UNTAGGED') && has_code(rdupp.errors, 'DUP_PORT_TAGGED'), 'blocks duplicate untagged & tagged ports');

	/* IPTV_V2_CONFLICT */
	let riptv = pb.compile_plan(
		{ global: { enabled: true }, bridges: [{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '43', untagged_ports: ['lan3'] }] },
		{ present_ports: ['lan1', 'lan2', 'lan3', 'lan4'], iptv_v2: { installed: true, active: true, upstream_vid: 43, mcast_vid: 45, downstream_ports: ['lan3'] } }
	);
	check(!riptv.ok && has_code(riptv.errors, 'IPTV_V2_CONFLICT'), 'blocks IPTV v2 VLAN & port conflict');

	/* UNMANAGED_BRIDGE_CONFLICT & UNMANAGED_VLAN_CONFLICT + preserves unmanaged port out of br-lan */
	let runm = pb.compile_plan(
		{ global: { enabled: true }, bridges: [{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '41', untagged_ports: ['lan3'] }] },
		{
			present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
			network: {
				br_lan_ports: ['lan1', 'lan2'],
				bridged_ports: { 'pon0.41': 'br-manual', 'lan3': 'br-manual', 'lan4': 'br-other' },
				vlan_by_key: { 'pon0:41': 'custom_v41' },
				managed_bridges: {},
				native_wans: []
			}
		}
	);
	check(!runm.ok && has_code(runm.errors, 'UNMANAGED_BRIDGE_CONFLICT') && has_code(runm.errors, 'UNMANAGED_VLAN_CONFLICT'), 'detects unmanaged bridge & vlan conflicts');
	check(index(runm.plan.lan_ports, 'lan4') < 0, 'never pulls port owned by unmanaged bridge into br-lan');

	/* TAGGED_NEEDS_VID & BRIDGE_NO_PORTS */
	let rbad = pb.compile_plan(
		{ global: { enabled: true }, bridges: [{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '', untagged_ports: [], tagged_ports: ['lan1'] }] },
		{ present_ports: ['lan1', 'lan2'] }
	);
	check(!rbad.ok && has_code(rbad.errors, 'TAGGED_NEEDS_VID') && has_code(rbad.errors, 'BRIDGE_NO_PORTS'), 'detects TAGGED_NEEDS_VID and BRIDGE_NO_PORTS');

	/* Warnings: BRIDGE_FW_ZONE_UNMANAGED, HW_OFFLOAD_DISABLED, ITU_DSCP_UNMARKED, UPLINK_TRANSPARENT_MIX */
	let rwarn = pb.compile_plan(
		{
			global: { enabled: true, manage_firewall: false, ensure_hw_offload: false },
			bridges: [
				{ id: 'b1', enabled: true, uplink_dev: 'pon0', vid: '', untagged_ports: ['lan1'] },
				{ id: 'b2', enabled: true, uplink_dev: 'pon0', vid: '43', untagged_ports: ['lan2'] }
			]
		},
		{
			present_ports: ['lan1', 'lan2', 'lan3'],
			firewall: { available: true, flow_offloading: false, flow_offloading_hw: false },
			pon_data_path: { available: true, has_dscp_unmarked: true }
		}
	);
	check(rwarn.ok === true, 'warning-only plan still ok');
	check(has_code(rwarn.warnings, 'BRIDGE_FW_ZONE_UNMANAGED'), 'warns BRIDGE_FW_ZONE_UNMANAGED');
	check(has_code(rwarn.warnings, 'HW_OFFLOAD_DISABLED'), 'warns HW_OFFLOAD_DISABLED');
	check(has_code(rwarn.warnings, 'ITU_DSCP_UNMARKED'), 'warns ITU_DSCP_UNMARKED');
	check(has_code(rwarn.warnings, 'UPLINK_TRANSPARENT_MIX'), 'warns UPLINK_TRANSPARENT_MIX');
}

printf('pon_bridge tests: %d/%d passed\n', passed, total);
if (failed > 0)
	exit(1);
exit(0);
