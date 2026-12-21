#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-or-later
// Comprehensive host unit test suite for luci-app-airoha-multiwan (Phases 1-3).
'use strict';

import * as topo from 'airoha.multiwan_topo';
import * as nft from 'airoha.multiwan_nft';
import * as hw from 'airoha.multiwan_hw';
import * as track from 'airoha.multiwan_track';
import * as catalog from 'airoha.multiwan_catalog';
import * as learn from 'airoha.multiwan_learn';
import * as autopilot from 'airoha.multiwan_autopilot';

let passed = 0, failed = 0;

function assert_eq(name, actual, expected) {
	if (actual === expected) {
		passed++;
	} else {
		failed++;
		warn(`FAIL [${name}]: expected ${sprintf('%J', expected)}, got ${sprintf('%J', actual)}\n`);
	}
}

function assert_true(name, cond) {
	if (cond) {
		passed++;
	} else {
		failed++;
		warn(`FAIL [${name}]: condition false\n`);
	}
}

function has_code(list, code) {
	for (let item in (list || []))
		if (item.code == code)
			return true;
	return false;
}

/* ===== 1. Validators ===== */
assert_eq('id_ok', topo.valid_id('wan_1'), 'wan_1');
assert_eq('id_upper_bad', topo.valid_id('WAN1'), null);
assert_eq('id_shell_bad', topo.valid_id('wan1;rm'), null);

assert_eq('vid_ok', topo.valid_vid('41'), 41);
assert_eq('vid_max', topo.valid_vid(4094), 4094);
assert_eq('vid_zero_bad', topo.valid_vid('0'), null);
assert_eq('vid_high_bad', topo.valid_vid('4095'), null);

assert_eq('pcp_empty', topo.valid_pcp(''), '');
assert_eq('pcp_4', topo.valid_pcp('4'), '4');
assert_eq('pcp_8_bad', topo.valid_pcp('8'), null);

assert_eq('mac_unicast_ok', topo.valid_mac('AA:BB:CC:DD:EE:FF'), 'aa:bb:cc:dd:ee:ff');
assert_eq('mac_zero_bad', topo.valid_mac('00:00:00:00:00:00'), null);
assert_eq('mac_bcast_bad', topo.valid_mac('ff:ff:ff:ff:ff:ff'), null);
assert_eq('mac_mcast_bad', topo.valid_mac('01:00:5e:00:00:01'), null);

assert_eq('ipv4_ok', topo.valid_ipv4('192.168.1.1'), '192.168.1.1');
assert_eq('ipv4_bad_lead0', topo.valid_ipv4('192.168.01.1'), null);
assert_eq('ipv4_cidr_ok', topo.valid_ipv4_cidr('10.0.0.0/8'), '10.0.0.0/8');
assert_eq('ipv4_cidr_bad', topo.valid_ipv4_cidr('10.0.0.0/33'), null);

assert_eq('ipv6_cidr_ok', topo.valid_ipv6_cidr('240e::/20'), '240e::/20');
assert_eq('ipv6_cidr_bad', topo.valid_ipv6_cidr('240e::/129'), null);

assert_eq('port_spec_ok', topo.valid_port_spec('80,443,7000-8000'), '80, 443, 7000-8000');
assert_eq('port_spec_inv_bad', topo.valid_port_spec('8000-7000'), null);
assert_eq('port_spec_zero_bad', topo.valid_port_spec('0'), null);

assert_eq('table_ok_120', topo.valid_table_id('120'), 120);
assert_eq('table_ok_149', topo.valid_table_id('149'), 149);
assert_eq('table_reject_iptv_108', topo.valid_table_id('108'), null);
assert_eq('table_reject_main_254', topo.valid_table_id('254'), null);

assert_eq('mark_ok', topo.valid_mark_id('1'), 1);
assert_eq('mark_hex_1', topo.mark_hex(1), '0x00010000');
assert_eq('mark_hex_254', topo.mark_hex(254), '0x00fe0000');
assert_eq('mark_zero_bad', topo.valid_mark_id('0'), null);
assert_eq('mark_255_bad', topo.valid_mark_id('255'), null);

assert_eq('probe_ip_ok', topo.valid_probe_target('223.5.5.5'), '223.5.5.5');
assert_eq('probe_host_port_ok', topo.valid_probe_target('dns.alidns.com:53'), 'dns.alidns.com:53');
assert_eq('probe_shell_bad', topo.valid_probe_target('223.5.5.5;id'), null);

let base_env = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	iptv_v2: { installed: true, mode: 'off', upstream_vid: null, mcast_vid: null, downstream_ports: [] },
	qos_v2: { installed: true, enabled: true, dpi_enabled: true },
	macvlan_hw_offload: false
};

/* ===== 2. Topology Compiler: Same-VLAN Mixed (1 Dial + 1 Bridge) + Single-Line IPTV ===== */
let cfg_mixed = {
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: true, allow_lan_lockout: false, default_pool: '' },
	services: [
		{ id: 'wan1', enabled: true, name: 'Dial 1', type: 'internet', mode: 'pppoe', vid: '41', username: 'u1', password: 'p1', priority: 10, weight: 1 },
		{ id: 'wan2_br', enabled: true, name: 'Bridge 2', type: 'internet', mode: 'bridge', vid: '41', isolate: true },
		{ id: 'iptv1', enabled: true, name: 'IPTV 43', type: 'iptv', mode: 'bridge', vid: '43', pcp: '4', isolate: true }
	],
	port_binds: [
		{ port: 'lan1', untagged: 'lan', tagged: ['43:iptv1'] },
		{ port: 'lan2', untagged: 'wan2_br', tagged: [] },
		{ port: 'lan3', untagged: 'iptv1', tagged: [] },
		{ port: 'lan4', untagged: 'lan', tagged: [] }
	],
	pools: [],
	rules: [],
	ipsets: []
};

let res_mixed = topo.compile_topology(cfg_mixed, base_env);
assert_true('mixed_ok', res_mixed.ok);
assert_eq('mixed_zero_macvlan', length(res_mixed.plan.macvlan_services), 0);
assert_eq('mixed_wan1_on_bridge', res_mixed.service_meta.wan1.device, 'br-mw41');
assert_eq('mixed_wan1_hw_nat', res_mixed.service_meta.wan1.accel_expected, 'hw_nat');
assert_eq('mixed_wan2_hw_bridge', res_mixed.service_meta.wan2_br.accel_expected, 'hw_bridge');
assert_eq('mixed_lan_ports_count', length(res_mixed.plan.lan_ports), 2);
/* Verify IPTV bridge has vlan_filtering=0 and igmp_snooping=1 + both lan1.43 & lan3 isolated. */
let iptv_br = null;
for (let d in res_mixed.plan.devices) {
	if (d.name == 'br-mw43')
		iptv_br = d;
}
assert_true('iptv_br_exists', iptv_br != null);
assert_eq('iptv_br_no_vlan_filtering', iptv_br.vlan_filtering, '0');
assert_eq('iptv_br_igmp_snooping', iptv_br.igmp_snooping, '1');
assert_true('iptv_br_has_pon43', index(iptv_br.ports, 'pon0.43') >= 0);
assert_true('iptv_br_has_lan1_43', index(iptv_br.ports, 'lan1.43') >= 0);
assert_true('iptv_br_has_lan3', index(iptv_br.ports, 'lan3') >= 0);
assert_true('iptv_isolated_lan1_43', index(res_mixed.plan.isolated_ports, 'lan1.43') >= 0);
assert_true('iptv_isolated_lan3', index(res_mixed.plan.isolated_ports, 'lan3') >= 0);

/* ===== 3. Topology Compiler: Same-VLAN Multi-Dial (>=2 PPPoE) + Bridge ===== */
let cfg_multidial = {
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: true, default_pool: 'p_main' },
	services: [
		{ id: 'wan1', enabled: true, name: 'Dial 1', type: 'internet', mode: 'pppoe', vid: '41', macaddr: '02:11:22:33:44:01', priority: 10, weight: 2 },
		{ id: 'wan2', enabled: true, name: 'Dial 2', type: 'internet', mode: 'pppoe', vid: '41', macaddr: '02:11:22:33:44:02', priority: 20, weight: 1 },
		{ id: 'br3', enabled: true, name: 'Bridge 3', type: 'internet', mode: 'bridge', vid: '41', isolate: true }
	],
	port_binds: [
		{ port: 'lan1', untagged: 'routed:wan1', tagged: [] },
		{ port: 'lan2', untagged: 'br3', tagged: [] },
		{ port: 'lan3', untagged: 'lan', tagged: [] },
		{ port: 'lan4', untagged: 'lan', tagged: [] }
	],
	pools: [
		{ id: 'p_main', enabled: true, name: 'Main Pool', policy: 'balanced', members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' },
		{ id: 'p_fo', enabled: true, name: 'Failover Pool', policy: 'failover', members: ['wan1:10:1', 'wan2:20:1'], fallback: 'unreachable' }
	],
	rules: [
		{ id: 'r_game', enabled: true, name: 'Game UDP', family: 'ipv4', in_port: 'lan3', proto: 'udp', dst_port: '7000-8000', target: 'pool:p_fo', sticky: true },
		{ id: 'r_isp', enabled: true, name: 'ISP CIDR', family: 'ipv4', dst_ipset: 'isp_ct', target: 'wan2', sticky: true }
	],
	ipsets: [
		{ id: 'isp_ct', enabled: true, name: 'China Telecom', family: 'ipv4', entries: ['114.114.114.0/24', '202.96.128.0/24'] }
	]
};

let res_md_no_pr28 = topo.compile_topology(cfg_multidial, base_env);
assert_true('md_ok', res_md_no_pr28.ok);
assert_eq('md_macvlan_count', length(res_md_no_pr28.plan.macvlan_services), 2);
assert_true('md_warns_pr28', has_code(res_md_no_pr28.warnings, 'MACVLAN_HW_OFFLOAD_PR28'));
assert_eq('md_wan1_lower_is_bridge', res_md_no_pr28.service_meta.wan1.lower_dev, 'br-mw41');
assert_eq('md_wan1_sw_fallback', res_md_no_pr28.service_meta.wan1.accel_expected, 'sw_offload');
/* Verify macvlan devices use mode=vepa and are NOT listed in bridge ports! */
let mv_ok = true;
for (let d in res_md_no_pr28.plan.devices) {
	if (d.type == 'macvlan' && d.mode != 'vepa')
		mv_ok = false;
	if (d.type == 'bridge') {
		for (let bp in (d.ports || []))
			if (substr(bp, 0, 3) == 'mv_')
				mv_ok = false;
	}
}
assert_true('md_macvlan_vepa_never_in_bridge', mv_ok);

/* With PR #28 HW offload active, warning disappears and accel upgrades to hw_nat. */
let env_pr28 = { ...base_env, macvlan_hw_offload: true };
let res_md_pr28 = topo.compile_topology(cfg_multidial, env_pr28);
assert_true('md_pr28_no_warn', !has_code(res_md_pr28.warnings, 'MACVLAN_HW_OFFLOAD_PR28'));
assert_eq('md_pr28_hw_nat', res_md_pr28.service_meta.wan1.accel_expected, 'hw_nat');

/* ===== 4. Conflict & Safety Guards (IPTV v2 VID, LAN Lockout, FE SMAC Budget) ===== */
let env_iptv_active = {
	...base_env,
	iptv_v2: { installed: true, mode: 'l3_fusion', upstream_vid: 43, mcast_vid: 45, downstream_ports: ['lan3'] }
};
let res_conflict = topo.compile_topology(cfg_mixed, env_iptv_active);
assert_true('iptv_vid_conflict_blocked', !res_conflict.ok);
assert_true('iptv_vid_conflict_code', has_code(res_conflict.errors, 'IPTV_V2_VID_CONFLICT'));

let cfg_lockout = {
	global: { enabled: true, uplink_dev: 'pon0', allow_lan_lockout: false },
	services: [ { id: 'br1', enabled: true, type: 'internet', mode: 'bridge', vid: '41' } ],
	port_binds: [
		{ port: 'lan1', untagged: 'br1', tagged: [] },
		{ port: 'lan2', untagged: 'br1', tagged: [] },
		{ port: 'lan3', untagged: 'br1', tagged: [] },
		{ port: 'lan4', untagged: 'br1', tagged: [] }
	]
};
let res_lockout = topo.compile_topology(cfg_lockout, base_env);
assert_true('lan_lockout_blocked', !res_lockout.ok);
assert_true('lan_lockout_code', has_code(res_lockout.errors, 'LAN_LOCKOUT'));

/* SMAC budget warning when >15 distinct router MACs */
let many_svcs = [];
for (let i = 1; i <= 16; i++) {
	push(many_svcs, {
		id: sprintf('w%d', i), enabled: true, type: 'internet', mode: 'pppoe', vid: '41',
		macaddr: sprintf('02:aa:bb:cc:dd:%02x', i)
	});
}
let res_smac = topo.compile_topology({ global: { enabled: true, uplink_dev: 'pon0' }, services: many_svcs, port_binds: [] }, base_env);
assert_true('smac_over_budget_warn', has_code(res_smac.warnings, 'FE_SMAC_OVER_BUDGET'));

/* ===== 5. nftables & Policy Routing Generator (ctmark 0x00ff0000 Isolation + Failover) ===== */
let nft_all_up = nft.render_nft_ruleset(res_md_pr28, cfg_multidial, { wan1: { status: 'online' }, wan2: { status: 'online' } });
assert_true('nft_has_table', index(nft_all_up, 'table inet airoha_mwan {') >= 0);
assert_true('nft_preserves_qos_upper_byte', index(nft_all_up, 'ct mark set ct mark & 0xff00ffff | 0x00010000') >= 0);
assert_true('nft_never_touches_qos_0xff000000', index(nft_all_up, '0xff000000') < 0);
assert_true('nft_balanced_numgen', index(nft_all_up, 'numgen inc mod 3 vmap { 0-1 : goto mark_wan1, 2 : goto mark_wan2 }') >= 0);
assert_true('nft_failover_picks_wan1', index(nft_all_up, 'chain pool_p_fo {\n\t\tcounter goto mark_wan1') >= 0);
assert_true('nft_has_ipset_def', index(nft_all_up, 'set mwan_set_isp_ct {') >= 0);
assert_true('nft_has_ipset_rule', index(nft_all_up, 'ip daddr @mwan_set_isp_ct counter goto mark_wan2') >= 0);
assert_true('nft_has_udp_port_rule', index(nft_all_up, 'iifname "lan3" udp dport { 7000-8000 } counter goto pool_p_fo') >= 0);
assert_true('nft_has_port_bind_steer', index(nft_all_up, 'iifname "lan1" counter goto mark_wan1') >= 0);

/* Failover simulation: wan1 goes OFFLINE -> restore_mark clears wan1 mark, pool_p_fo shifts to wan2, pool_p_main drops wan1! */
let nft_wan1_down = nft.render_nft_ruleset(res_md_pr28, cfg_multidial, { wan1: { status: 'offline' }, wan2: { status: 'online' } });
assert_true('nft_clears_dead_wan1_ctmark', index(nft_wan1_down, 'ct mark & 0x00ff0000 == 0x00010000 ct mark set ct mark & 0xff00ffff') >= 0);
assert_true('nft_failover_shifts_to_wan2', index(nft_wan1_down, 'chain pool_p_fo {\n\t\tcounter goto mark_wan2') >= 0);
assert_true('nft_balanced_drops_dead_wan1', index(nft_wan1_down, 'chain pool_p_main {\n\t\tcounter goto mark_wan2') >= 0);

/* All offline: pool_p_fo has fallback=unreachable -> reject */
let nft_all_down = nft.render_nft_ruleset(res_md_pr28, cfg_multidial, { wan1: { status: 'offline' }, wan2: { status: 'offline' } });
assert_true('nft_all_down_reject', index(nft_all_down, 'counter reject comment "airoha-mwan:pool_down:p_fo"') >= 0);

/* ip rules mapping */
let ip_rules = nft.build_ip_rules(res_md_pr28);
assert_eq('ip_rules_count', length(ip_rules), 2);
assert_eq('ip_rule_0_pref', ip_rules[0].pref, 15000);
assert_eq('ip_rule_0_table', ip_rules[0].table, 120);
assert_eq('ip_rule_0_fwmark', ip_rules[0].fwmark, '0x00010000/0x00ff0000');
assert_eq('ip_rule_1_table', ip_rules[1].table, 121);
assert_eq('ip_rule_1_fwmark', ip_rules[1].fwmark, '0x00020000/0x00ff0000');

/* ===== 6. AN7581 FE Debugfs, Flowtable & Conntrack Parsers ===== */
let fe_res_sample =
	'source_mac=4/15\n' +
	'interface=6/32\n' +
	'mtu=2/16\n' +
	'hash=128/65536\n' +
	'counted=6/32\n' +
	'tx_acct[0]: users=12 pkts=5000 bytes=7500000 devs=pon0.41 pppoe-wan\n';
let parsed_res = hw.parse_fe_resources(fe_res_sample);
assert_true('fe_res_avail', parsed_res.available);
assert_eq('fe_res_smac_used', parsed_res.source_mac.used, 4);
assert_eq('fe_res_smac_max', parsed_res.source_mac.max, 15);
assert_eq('fe_res_hash_used', parsed_res.hash.used, 128);
assert_eq('fe_res_tx_acct_len', length(parsed_res.tx_acct), 1);

let fe_flows_sample =
	'ipv4 cookie=1234 in=lan1 out=pon0 hash=10 counter=1 cos=0 cos_set=0 proto=6 packets=42 bytes=32000 learned=0 deleting=0 pol=-1 host=0\n' +
	'bridge cookie=5678 in=lan2 out=pon0 hash=11 counter=0 cos=0 cos_set=0 proto=0 packets=99 bytes=64000 learned=1 deleting=0 pol=-1 host=0\n';
let parsed_flows = hw.parse_fe_flows(fe_flows_sample);
assert_eq('fe_flows_total', parsed_flows.total, 2);
assert_eq('fe_flows_ipv4', parsed_flows.ipv4, 1);
assert_eq('fe_flows_bridge', parsed_flows.bridge, 1);
assert_eq('fe_flows_learned', parsed_flows.learned, 1);
assert_eq('fe_flows_out_pon0', parsed_flows.by_out.pon0, 2);

let ft_json_sample = '{"nftables":[{"flowtable":{"family":"inet","name":"ft","table":"fw4","flags":["offload"],"dev":["lan1","pon0","mv_wan1"]}}]}';
let parsed_ft = hw.parse_flowtables_json(ft_json_sample);
assert_true('ft_hw_offload', parsed_ft.hw_offload);
assert_eq('ft_dev_count', length(parsed_ft.devices), 3);

let ct_sample =
	'ipv4 2 tcp 6 src=192.168.1.50 dst=1.1.1.1 sport=51234 dport=443 [OFFLOAD] [HW_OFFLOAD] src=1.1.1.1 dst=100.64.1.2 sport=443 dport=51234\n' +
	'ipv4 2 udp 17 src=192.168.1.51 dst=8.8.8.8 sport=53000 dport=53 [OFFLOAD] src=8.8.8.8 dst=100.64.2.3 sport=53 dport=53000\n';
let parsed_ct = hw.parse_conntrack_offload(ct_sample);
assert_eq('ct_total', parsed_ct.total, 2);
assert_eq('ct_offload', parsed_ct.offload, 2);
assert_eq('ct_hw_offload', parsed_ct.hw_offload, 1);
assert_eq('ct_wan1_hw', parsed_ct.by_reply_dst['100.64.1.2'].hw_offload, 1);

/* ===== 7. Phase 2: Health Probe Parser & Failover Hysteresis State Machine ===== */
let ping_ok = track.parse_ping_output(
	'PING 223.5.5.5 (223.5.5.5): 56 data bytes\n' +
	'64 bytes from 223.5.5.5: seq=0 ttl=115 time=8.46 ms\n' +
	'--- 223.5.5.5 ping statistics ---\n' +
	'1 packets transmitted, 1 packets received, 0% packet loss\n', 0);
assert_true('ping_ok_flag', ping_ok.ok);
assert_eq('ping_ok_lat', ping_ok.latency_ms, 8.5);
assert_eq('ping_ok_loss', ping_ok.loss_pct, 0);

let ping_fail = track.parse_ping_output('1 packets transmitted, 0 packets received, 100% packet loss\n', 1);
assert_true('ping_fail_flag', !ping_fail.ok);
assert_eq('ping_fail_loss', ping_fail.loss_pct, 100);

let tcp_t1 = track.parse_tcp_target('1.1.1.1:53');
assert_eq('tcp_host', tcp_t1.host, '1.1.1.1');
assert_eq('tcp_port', tcp_t1.port, 53);
assert_eq('tcp_def_port', track.parse_tcp_target('dns.alidns.com').port, 443);

/* Simulate online -> 2 failures (degraded) -> 3rd failure (offline + evict_hw) -> recovery with failback=true */
let st = null;
let r0 = track.evaluate_wan_sample(st, { link_up: true, ok: true, latency_ms: 9.2, loss_pct: 0 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 100 });
st = r0.state;
assert_eq('trk_init_online', st.status, 'online');
assert_true('trk_init_no_evict', !r0.evict_hw);

let r1 = track.evaluate_wan_sample(st, { link_up: true, ok: false, latency_ms: null, loss_pct: 100 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 105 });
st = r1.state;
assert_eq('trk_fail1_degraded', st.status, 'degraded');
assert_true('trk_fail1_no_route_change', !r1.route_changed);
assert_true('trk_fail1_no_evict', !r1.evict_hw);

let r2 = track.evaluate_wan_sample(st, { link_up: true, ok: false, latency_ms: null, loss_pct: 100 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 110 });
st = r2.state;
assert_eq('trk_fail2_still_degraded', st.status, 'degraded');
assert_true('trk_fail2_no_route_change', !r2.route_changed);

let r3 = track.evaluate_wan_sample(st, { link_up: true, ok: false, latency_ms: null, loss_pct: 100 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 115 });
st = r3.state;
assert_eq('trk_fail3_offline', st.status, 'offline');
assert_true('trk_fail3_route_changed', r3.route_changed);
assert_true('trk_fail3_fakeup_evict_hw', r3.evict_hw);

/* Recovery requires up_threshold=2 consecutive successes */
let r4 = track.evaluate_wan_sample(st, { link_up: true, ok: true, latency_ms: 10.0, loss_pct: 0 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 120 });
st = r4.state;
assert_eq('trk_rec1_still_offline', st.status, 'offline');
assert_true('trk_rec1_no_route_change', !r4.route_changed);

let r5 = track.evaluate_wan_sample(st, { link_up: true, ok: true, latency_ms: 9.8, loss_pct: 0 }, { down_threshold: 3, up_threshold: 2, recover_failback: true, now: 125 });
st = r5.state;
assert_eq('trk_rec2_online', st.status, 'online');
assert_true('trk_rec2_route_changed', r5.route_changed);

/* Recovery with recover_failback=false enters standby without disrupting active backup WAN2 */
let st_nf = { status: 'offline', fail_streak: 3, ok_streak: 1, latency_ms: null, loss_pct: 100, last_change: 115 };
let r_nf = track.evaluate_wan_sample(st_nf, { link_up: true, ok: true, latency_ms: 11.0, loss_pct: 0 }, { down_threshold: 3, up_threshold: 2, recover_failback: false, now: 130 });
assert_eq('trk_nofailback_standby', r_nf.state.status, 'standby');
assert_true('trk_nofailback_no_route_flip', !r_nf.route_changed);

let nft_standby = nft.render_nft_ruleset(res_md_pr28, cfg_multidial, { wan1: { status: 'standby' }, wan2: { status: 'online' } });
assert_true('nft_standby_keeps_wan2_active', index(nft_standby, 'chain pool_p_fo {\n\t\tcounter goto mark_wan2') >= 0);

let evs = [];
for (let i = 0; i < 10; i++)
	evs = track.append_event(evs, 'wan1', { ts: i, event: 'online', detail: 'ok' }, 5);
assert_eq('trk_event_cap', length(evs), 5);
assert_eq('trk_event_oldest_kept', evs[0].ts, 5);

/* ===== 8. Phase 3: IP-Set Dedup/IPv6/Family-Guard, PON Status & PR #28 Detection ===== */
let cfg_p3 = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' }
	],
	port_binds: [],
	pools: [],
	rules: [
		{ id: 'r_v6', enabled: true, family: 'ipv6', dst_ipset: 'isp_v6', target: 'wan1', sticky: true }
	],
	ipsets: [
		{ id: 'isp_v6', enabled: true, name: 'ISP v6', family: 'ipv6', entries: ['# comment', '240e::/20', '240e::/20', '2409:8000::/20'] }
	]
};
let res_p3 = topo.compile_topology(cfg_p3, base_env);
assert_true('p3_v6_ok', res_p3.ok);
assert_eq('p3_v6_dedup_count', length(res_p3.ipsets.isp_v6.entries), 2);
let nft_p3 = nft.render_nft_ruleset(res_p3, cfg_p3, {});
assert_true('p3_nft_v6_set', index(nft_p3, 'set mwan_set_isp_v6 {\n\t\ttype ipv6_addr') >= 0);
assert_true('p3_nft_v6_rule', index(nft_p3, 'ip6 daddr @mwan_set_isp_v6 counter goto mark_wan1') >= 0);

/* Mismatched IPv4 rule -> IPv6 ipset must fail validation */
let cfg_mismatch = {
	...cfg_p3,
	rules: [ { id: 'r_bad', enabled: true, family: 'ipv4', dst_ipset: 'isp_v6', target: 'wan1' } ]
};
let res_mismatch = topo.compile_topology(cfg_mismatch, base_env);
assert_true('p3_family_mismatch_blocked', !res_mismatch.ok);
assert_true('p3_family_mismatch_code', has_code(res_mismatch.errors, 'RULE_IPSET_FAMILY_MISMATCH'));

/* PON status parser (nested summary format from real /usr/sbin/pon-status --json) */
let pon_parsed = hw.parse_pon_status('{"mode":"xgpon","summary":{"onu_id":12,"pon_omci_link_up":true,"ploam_state":"O5"}}');
assert_eq('p3_pon_mode', pon_parsed.mode, 'xgpon');
assert_eq('p3_pon_onu_id', pon_parsed.onu_id, 12);
assert_true('p3_pon_omci_up', pon_parsed.omci_link_up);
assert_eq('p3_pon_act', pon_parsed.activation, 'O5');
let pon_epon = hw.parse_pon_status('{"mode":"epon-d10g","summary":{"mpcp_registered":"00000001","onu_id":null,"pon_omci_link_up":null}}');
assert_eq('p3_pon_epon_mode', pon_epon.mode, 'epon-d10g');
assert_eq('p3_pon_epon_mpcp', pon_epon.mpcp_registered, '00000001');

/* macvlan HW offload detector */
let mv_det_ok = hw.detect_macvlan_hw_offload(
	{ flowtables: { hw_offload: true, devices: ['lan1', 'pon0', 'mv_wan1', 'mv_wan2'] } },
	res_md_no_pr28
);
assert_true('p3_mv_det_enlisted', mv_det_ok.supported);
let mv_det_off = hw.detect_macvlan_hw_offload(
	{ flowtables: { hw_offload: false, devices: ['lan1', 'pon0'] } },
	res_md_no_pr28
);
assert_true('p3_mv_det_inactive', !mv_det_off.supported);

/* ===== 9. Per-Service Ethernet WAN Uplink & Hybrid PON + Ethernet Multi-Uplink ===== */
let cfg_hybrid = {
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: true, allow_lan_lockout: false, default_pool: 'p_hyb' },
	services: [
		{ id: 'wan_pon', enabled: true, name: 'Optical PPPoE', type: 'internet', mode: 'pppoe', uplink_dev: '', vid: '41', username: 'pon_u', password: 'pon_p', priority: 10, weight: 2 },
		{ id: 'wan_cpe', enabled: true, name: 'LAN4 DHCP CPE', type: 'internet', mode: 'dhcp', uplink_dev: 'lan4', vid: '', macaddr: '02:33:44:55:66:04', ipv6: 'auto', priority: 20, weight: 1 },
		{ id: 'wan_ext_modem', enabled: true, name: 'LAN3 Bridged ONT PPPoE', type: 'internet', mode: 'pppoe', uplink_dev: 'lan3', vid: '', username: 'ext_u', password: 'ext_p', priority: 30, weight: 1 }
	],
	port_binds: [
		{ port: 'lan1', untagged: 'lan', tagged: [] },
		{ port: 'lan2', untagged: 'lan', tagged: [] },
		/* Default untouched lan3/lan4 entries should auto-detach without spurious error */
		{ port: 'lan3', untagged: 'lan', tagged: [] },
		{ port: 'lan4', untagged: 'lan', tagged: [] }
	],
	pools: [
		{ id: 'p_hyb', enabled: true, name: 'Hybrid Pool', policy: 'failover', members: ['wan_pon:10:2', 'wan_cpe:20:1', 'wan_ext_modem:30:1'], fallback: 'default' }
	],
	rules: [
		{ id: 'r_lan4_warn', enabled: true, family: 'ipv4', in_port: 'lan4', target: 'wan_pon', sticky: true }
	],
	ipsets: []
};

let res_hyb = topo.compile_topology(cfg_hybrid, base_env);
assert_true('hyb_ok', res_hyb.ok);
assert_eq('hyb_zero_macvlan', length(res_hyb.plan.macvlan_services), 0);
assert_eq('hyb_lan_ports_count', length(res_hyb.plan.lan_ports), 2);
assert_true('hyb_lan3_detached', index(res_hyb.plan.lan_ports, 'lan3') < 0);
assert_true('hyb_lan4_detached', index(res_hyb.plan.lan_ports, 'lan4') < 0);
assert_eq('hyb_wan_uplink_ports_count', length(res_hyb.plan.wan_uplink_ports), 2);
assert_eq('hyb_wan_pon_dev', res_hyb.service_meta.wan_pon.device, 'pon0.41');
assert_eq('hyb_wan_cpe_dev', res_hyb.service_meta.wan_cpe.device, 'lan4');
assert_eq('hyb_wan_cpe_iface6', res_hyb.service_meta.wan_cpe.iface6, 'mwan_wan_cpe_6');
assert_eq('hyb_wan_cpe_hw_nat', res_hyb.service_meta.wan_cpe.accel_expected, 'hw_nat');
assert_eq('hyb_wan_ext_dev', res_hyb.service_meta.wan_ext_modem.device, 'lan3');
assert_true('hyb_long_pppoe_pppname_fits_15', length(res_hyb.service_meta.wan_ext_modem.l3_device) <= 15);
assert_eq('hyb_long_pppoe_pppname', res_hyb.service_meta.wan_ext_modem.l3_device, 'ppp-wan_ext_mod');
assert_true('hyb_in_port_wan_warn', has_code(res_hyb.warnings, 'RULE_IN_PORT_IS_WAN_UPLINK'));
assert_eq('hyb_smac_est', res_hyb.plan.fe_budget.smac_est, 4);

/* Custom MAC on untagged physical Ethernet port lan4 must emit a config device section */
let lan4_mac_dev = null;
let ext_pppoe_iface = null;
let cpe_dhcp6_iface = null;
for (let d in res_hyb.plan.devices) {
	if (d.name == 'lan4')
		lan4_mac_dev = d;
}
for (let it in res_hyb.plan.interfaces) {
	if (it.id == 'mwan_wan_ext_modem')
		ext_pppoe_iface = it;
	if (it.id == 'mwan_wan_cpe_6')
		cpe_dhcp6_iface = it;
}
assert_true('hyb_lan4_mac_device_created', lan4_mac_dev != null && lan4_mac_dev.macaddr == '02:33:44:55:66:04');
assert_true('hyb_ext_pppoe_sets_pppname', ext_pppoe_iface != null && ext_pppoe_iface.pppname == 'ppp-wan_ext_mod');
assert_true('hyb_cpe_dhcp6_created', cpe_dhcp6_iface != null && cpe_dhcp6_iface.proto == 'dhcpv6' && cpe_dhcp6_iface.device == 'lan4');
assert_true('hyb_wan_zone_has_dhcp6', index(res_hyb.plan.wan_iface_names, 'mwan_wan_cpe_6') >= 0);

/* nftables iifname skips both Ethernet DHCP lan4 and short pppname */
let nft_hyb = nft.render_nft_ruleset(res_hyb, cfg_hybrid, {});
assert_true('hyb_nft_skips_lan4', index(nft_hyb, '"lan4"') >= 0);
assert_true('hyb_nft_skips_short_ppp', index(nft_hyb, '"ppp-wan_ext_mod"') >= 0);

/* Same VID 43 on Ethernet lan4 must NOT conflict with IPTV v2 on pon0, whereas lan3 downstream port DOES conflict */
let cfg_eth_iptv = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'eth_v43', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan4', vid: '43', ipv6: '0' }
	],
	port_binds: []
};
let res_eth_no_vid_conflict = topo.compile_topology(cfg_eth_iptv, env_iptv_active);
assert_true('eth_vid43_no_pon_iptv_conflict', res_eth_no_vid_conflict.ok);
assert_eq('eth_ipv6_disabled_no_iface6', res_eth_no_vid_conflict.service_meta.eth_v43.iface6, '');

let cfg_eth_port_conflict = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'eth_on_iptv_port', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan3', vid: '' }
	],
	port_binds: []
};
let res_eth_iptv_port_err = topo.compile_topology(cfg_eth_port_conflict, env_iptv_active);
assert_true('eth_iptv_port_conflict_blocked', !res_eth_iptv_port_err.ok);
assert_true('eth_iptv_port_conflict_code', has_code(res_eth_iptv_port_err.errors, 'IPTV_V2_UPLINK_PORT_CONFLICT'));

/* Conflicting downstream port_bind on a WAN uplink port must fail validation */
let cfg_uplink_bind_err = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan_eth', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan4' },
		{ id: 'br_pon', enabled: true, type: 'internet', mode: 'bridge', vid: '41' }
	],
	port_binds: [
		{ port: 'lan4', untagged: 'br_pon', tagged: [] }
	]
};
let res_uplink_bind_err = topo.compile_topology(cfg_uplink_bind_err, base_env);
assert_true('uplink_bind_conflict_blocked', !res_uplink_bind_err.ok);
assert_true('uplink_bind_conflict_code', has_code(res_uplink_bind_err.errors, 'UPLINK_PORT_BIND_CONFLICT'));

/* All 4 LAN ports claimed as Ethernet WAN uplinks must trigger LAN_LOCKOUT unless override enabled */
let cfg_all_eth_wan = {
	global: { enabled: true, uplink_dev: 'pon0', allow_lan_lockout: false },
	services: [
		{ id: 'w1', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan1' },
		{ id: 'w2', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan2' },
		{ id: 'w3', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan3' },
		{ id: 'w4', enabled: true, type: 'internet', mode: 'dhcp', uplink_dev: 'lan4' }
	],
	port_binds: []
};
let res_all_eth_lockout = topo.compile_topology(cfg_all_eth_wan, base_env);
assert_true('all_eth_wan_lockout_blocked', !res_all_eth_lockout.ok);
assert_true('all_eth_wan_lockout_code', has_code(res_all_eth_lockout.errors, 'LAN_LOCKOUT'));

/* Ethernet uplink bridge pass-through creates distinct br-lan4-0 without colliding with pon0 br-mw0 */
let cfg_eth_bridge = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'br_pon0', enabled: true, type: 'internet', mode: 'bridge', vid: '' },
		{ id: 'br_lan4', enabled: true, type: 'internet', mode: 'bridge', uplink_dev: 'lan4', vid: '' }
	],
	port_binds: [
		{ port: 'lan2', untagged: 'br_pon0', tagged: [] },
		{ port: 'lan3', untagged: 'br_lan4', tagged: [] }
	]
};
let res_eth_br = topo.compile_topology(cfg_eth_bridge, base_env);
assert_true('eth_bridge_ok', res_eth_br.ok);
assert_eq('eth_bridge_pon_name', res_eth_br.service_meta.br_pon0.device, 'br-mw0');
assert_eq('eth_bridge_lan4_name', res_eth_br.service_meta.br_lan4.device, 'br-lan4-0');
assert_eq('eth_bridge_lan1_kept', length(res_eth_br.plan.lan_ports), 1);

/* ===== 10. MAC-Bound IPTV DHCP (Option 60/61/12/55, DUID Bypass & Safe Intranet Routing) ===== */
assert_eq('hex_norm_opt60', topo.normalize_hex('0x3c:43:54:43'), '435443');
assert_eq('hex_norm_bad_odd', topo.normalize_hex('435'), null);
assert_eq('ascii_hex_ctc', topo.ascii_to_hex('CTC'), '435443');
assert_eq('vendorid_ok', topo.valid_vendorid('CTCIPTV'), 'CTCIPTV');
assert_eq('vendorid_shell_bad', topo.valid_vendorid('CTC;id$x'), null);
assert_eq('dhcp_host_star', topo.valid_dhcp_hostname('*'), '*');
assert_eq('dhcp_host_ok', topo.valid_dhcp_hostname('STB-HG680'), 'STB-HG680');
assert_eq('reqopts_ok', topo.valid_reqopts('1, 3, 6, 33, 121, 121, 249'), '1 3 6 33 121 249');
assert_eq('reqopts_bad', topo.valid_reqopts('0 999'), null);
assert_eq('customroutes_ok', topo.valid_customroutes('10.0.0.0/8, 182.138.0.0/16'), '10.0.0.0/8 182.138.0.0/16');
assert_eq('customroutes_no_mask_bad', topo.valid_customroutes('10.0.0.1'), null);

/* Option 61 Client-ID resolution */
assert_eq('cid_auto_mac', topo.build_dhcp_clientid('auto', '', 'AA:BB:CC:DD:EE:FF', 'iptv').clientid, '01aabbccddeeff');
assert_eq('cid_auto_iptv_hw', topo.build_dhcp_clientid('auto', '', '', 'iptv').sendclientid, 'hardware');
assert_eq('cid_none', topo.build_dhcp_clientid('none', '', 'aa:bb:cc:dd:ee:ff', 'iptv').sendclientid, 'none');
assert_eq('cid_custom_ascii', topo.build_dhcp_clientid('custom', 'STB01', '', 'iptv').clientid, '5354423031');
assert_true('cid_custom_empty_err', !topo.build_dhcp_clientid('custom', '', '', 'iptv').ok);

/* Telecom MAC-bound IPTV DHCP alongside Broadband PPPoE */
let cfg_iptv_dhcp = {
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: true, default_pool: '' },
	services: [
		{ id: 'wan1', enabled: true, name: 'Broadband', type: 'internet', mode: 'pppoe', vid: '41', username: 'u1', password: 'p1', priority: 10, weight: 1 },
		{
			id: 'iptv_mac', enabled: true, name: 'Telecom IPTV', type: 'iptv', mode: 'dhcp',
			vid: '43', pcp: '4', macaddr: 'aa:bb:cc:dd:ee:01',
			dhcp_clientid_mode: 'auto', dhcp_vendorid: 'CTCIPTV',
			dhcp_hostname: 'STB-01', dhcp_broadcast: true,
			dhcp_customroutes: '10.0.0.0/8 182.138.0.0/16'
		},
		{
			id: 'iptv_hex', enabled: true, name: 'Unicom IPTV Hex', type: 'iptv', mode: 'dhcp',
			uplink_dev: 'lan4', vid: '', macaddr: 'aa:bb:cc:dd:ee:02',
			dhcp_vendorid: 'IGNORED', dhcp_opt60_hex: '0x3c:435549505456'
		}
	],
	port_binds: [],
	pools: [],
	rules: [],
	ipsets: []
};
let res_iptv_dhcp = topo.compile_topology(cfg_iptv_dhcp, base_env);
assert_true('iptv_dhcp_ok', res_iptv_dhcp.ok);
assert_eq('iptv_dhcp_defaultroute_off', res_iptv_dhcp.service_meta.iptv_mac.defaultroute, false);
assert_eq('iptv_dhcp_peerdns_off', res_iptv_dhcp.service_meta.iptv_mac.peerdns, false);
assert_eq('iptv_dhcp_no_policy_table', res_iptv_dhcp.service_meta.iptv_mac.uses_policy_table, false);
assert_eq('iptv_dhcp_no_iface6', res_iptv_dhcp.service_meta.iptv_mac.iface6, '');
assert_eq('iptv_dhcp_clientid_meta', res_iptv_dhcp.service_meta.iptv_mac.clientid, '01aabbccddee01');

let if_iptv_mac = null, if_iptv_hex = null, dev_pon43 = null, dev_lan4_iptv = null;
for (let it in res_iptv_dhcp.plan.interfaces) {
	if (it.id == 'mwan_iptv_mac') if_iptv_mac = it;
	if (it.id == 'mwan_iptv_hex') if_iptv_hex = it;
}
for (let d in res_iptv_dhcp.plan.devices) {
	if (d.name == 'pon0.43') dev_pon43 = d;
	if (d.name == 'lan4') dev_lan4_iptv = d;
}
assert_true('iptv_mac_vlan_cloned', dev_pon43 != null && dev_pon43.macaddr == 'aa:bb:cc:dd:ee:01' && type(dev_pon43.egress_qos_mapping) == 'array' && dev_pon43.egress_qos_mapping[0] == '0:4');
assert_true('iptv_mac_if_opts', if_iptv_mac != null && if_iptv_mac.auto == '1' && if_iptv_mac.defaultroute == '0' && if_iptv_mac.peerdns == '0' && !exists(if_iptv_mac, 'ip4table'));
assert_eq('iptv_mac_if_clientid', if_iptv_mac.clientid, '01aabbccddee01');
assert_eq('iptv_mac_if_vendorid', if_iptv_mac.vendorid, 'CTCIPTV');
assert_eq('iptv_mac_if_hostname', if_iptv_mac.hostname, 'STB-01');
assert_eq('iptv_mac_if_reqopts', if_iptv_mac.reqopts, '1 3 6 15 28 33 121 249');
assert_eq('iptv_mac_if_broadcast', if_iptv_mac.broadcast, '1');
assert_eq('iptv_mac_if_customroutes', if_iptv_mac.customroutes, '10.0.0.0/8 182.138.0.0/16');
assert_true('iptv_hex_lan4_mac', dev_lan4_iptv != null && dev_lan4_iptv.macaddr == 'aa:bb:cc:dd:ee:02');
assert_true('iptv_hex_sendopts_precedence', if_iptv_hex != null && !exists(if_iptv_hex, 'vendorid') && if_iptv_hex.sendopts[0] == '0x3c:435549505456');

/* Only wan1 gets fwmark ip_rule; intranet IPTV interfaces stay in main & are skipped by nft iifname */
let iptv_ip_rules = nft.build_ip_rules(res_iptv_dhcp);
assert_eq('iptv_ip_rules_only_wan1', length(iptv_ip_rules), 1);
assert_eq('iptv_ip_rules_svc', iptv_ip_rules[0].service_id, 'wan1');
let nft_iptv = nft.render_nft_ruleset(res_iptv_dhcp, cfg_iptv_dhcp, {});
assert_true('iptv_nft_skips_pon43', index(nft_iptv, '"pon0.43"') >= 0);
assert_true('iptv_nft_skips_lan4', index(nft_iptv, '"lan4"') >= 0);
assert_true('iptv_nft_no_mark_chain_for_intranet', index(nft_iptv, 'chain mark_iptv_mac') < 0);

/* Same-VLAN Internet PPPoE + MAC-bound IPTV DHCP uses separate macvlan (mode=vepa) with STB MAC */
let cfg_samevid_iptv = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' },
		{ id: 'iptv1', enabled: true, type: 'iptv', mode: 'dhcp', vid: '41', macaddr: 'aa:bb:cc:dd:ee:41', dhcp_vendorid: 'CTCIPTV' }
	],
	port_binds: []
};
let res_sv_iptv = topo.compile_topology(cfg_samevid_iptv, base_env);
assert_true('samevid_iptv_ok', res_sv_iptv.ok);
assert_eq('samevid_iptv_macvlan_dev', res_sv_iptv.service_meta.iptv1.device, 'mv_iptv1');
let mv_iptv_dev = null;
for (let d in res_sv_iptv.plan.devices)
	if (d.name == 'mv_iptv1') mv_iptv_dev = d;
assert_true('samevid_iptv_mv_has_stb_mac', mv_iptv_dev != null && mv_iptv_dev.mode == 'vepa' && mv_iptv_dev.macaddr == 'aa:bb:cc:dd:ee:41');

/* ===== 11. DEVICE_CLAIM_FAILED Pre-Flight Guards (kmod-macvlan, Unmanaged Bridge/VLAN, MAC Collisions) ===== */
let cfg_2x_pppoe = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '66:66:66:66:66:01' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '66:66:66:66:66:02' }
	],
	port_binds: []
};

/* Missing kmod-macvlan blocks same-VLAN multi-dial cleanly before netifd DEVICE_CLAIM_FAILED */
let env_no_mv = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	iptv_v2: { installed: false, mode: 'off' },
	qos_v2: { installed: false, enabled: false },
	has_kmod_macvlan: false
};
let res_no_mv = topo.compile_topology(cfg_2x_pppoe, env_no_mv);
assert_true('guard_no_kmod_macvlan_blocked', !res_no_mv.ok);
assert_true('guard_no_kmod_macvlan_code', has_code(res_no_mv.errors, 'KMOD_MACVLAN_MISSING'));

/* Single-service on distinct VLANs still succeeds even without kmod-macvlan */
let cfg_1x_each = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' },
		{ id: 'wan3', enabled: true, type: 'iptv', mode: 'dhcp', vid: '46', macaddr: '66:66:66:66:66:66' }
	],
	port_binds: []
};
assert_true('guard_no_kmod_macvlan_allows_single_vlan', topo.compile_topology(cfg_1x_each, env_no_mv).ok);

/* Unmanaged bridge enslaving pon0.41 blocks macvlan with UNMANAGED_BRIDGE_CONFLICT */
let env_br_conflict = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	unmanaged_network: { bridged_ports: { 'pon0.41': 'br-wan' }, vlan_by_key: {}, managed_bridges: {} }
};
let res_br_conflict = topo.compile_topology(cfg_2x_pppoe, env_br_conflict);
assert_true('guard_unmanaged_bridge_blocked', !res_br_conflict.ok);
assert_true('guard_unmanaged_bridge_code', has_code(res_br_conflict.errors, 'UNMANAGED_BRIDGE_CONFLICT'));

/* Live kernel sysfs bridge master also triggers UNMANAGED_BRIDGE_CONFLICT, while managed br-mw41 does NOT */
let env_sysfs_br = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	netdevs: {
		pon0: { mac: '70:37:8e:3f:6d:b0', master: '' },
		'pon0.41': { mac: '70:37:8e:3f:6d:b0', master: 'br-exist' }
	}
};
assert_true('guard_sysfs_bridge_blocked', has_code(topo.compile_topology(cfg_2x_pppoe, env_sysfs_br).errors, 'UNMANAGED_BRIDGE_CONFLICT'));

let env_managed_br_ok = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	unmanaged_network: { bridged_ports: {}, vlan_by_key: {}, managed_bridges: { 'br-mw41': true } },
	netdevs: {
		pon0: { mac: '70:37:8e:3f:6d:b0', master: '' },
		'pon0.41': { mac: '70:37:8e:3f:6d:b0', master: 'br-mw41' }
	}
};
assert_true('guard_managed_br_no_false_positive', topo.compile_topology(cfg_2x_pppoe, env_managed_br_ok).ok);

/* Auto-detached lan4 currently in br-lan must NOT false-positive as unmanaged bridge conflict */
let cfg_lan4_2x = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'w1', enabled: true, type: 'internet', mode: 'pppoe', uplink_dev: 'lan4' },
		{ id: 'w2', enabled: true, type: 'internet', mode: 'pppoe', uplink_dev: 'lan4' }
	],
	port_binds: []
};
let env_lan4_in_brlan = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	netdevs: {
		pon0: { mac: '70:37:8e:3f:6d:b0', master: '' },
		lan4: { mac: '70:37:8e:3f:6d:b0', master: 'br-lan' }
	}
};
assert_true('guard_lan4_brlan_autodetach_ok', topo.compile_topology(cfg_lan4_2x, env_lan4_in_brlan).ok);

/* Unmanaged differently-named 802.1Q VLAN on same (pon0, 41) triggers UNMANAGED_VLAN_CONFLICT */
let env_vlan_conflict = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	unmanaged_network: { bridged_ports: {}, vlan_by_key: { 'pon0:41': 'wan_v41' }, managed_bridges: {} }
};
let res_vlan_conflict = topo.compile_topology(cfg_2x_pppoe, env_vlan_conflict);
assert_true('guard_unmanaged_vlan_blocked', !res_vlan_conflict.ok);
assert_true('guard_unmanaged_vlan_code', has_code(res_vlan_conflict.errors, 'UNMANAGED_VLAN_CONFLICT'));

/* Duplicate custom MAC in same macvlan group triggers DUP_GROUP_MAC */
let cfg_dup_mac = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '66:66:66:66:66:66' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '66:66:66:66:66:66' }
	],
	port_binds: []
};
let res_dup_mac = topo.compile_topology(cfg_dup_mac, base_env);
assert_true('guard_dup_group_mac_blocked', !res_dup_mac.ok);
assert_true('guard_dup_group_mac_code', has_code(res_dup_mac.errors, 'DUP_GROUP_MAC'));

/* Cloning parent uplink MAC onto a macvlan triggers MACVLAN_PARENT_MAC_CONFLICT */
let cfg_parent_mac = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '70:37:8e:3f:6d:b0' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: '66:66:66:66:66:02' }
	],
	port_binds: []
};
let env_pon_mac = {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	netdevs: { pon0: { mac: '70:37:8e:3f:6d:b0', master: '' } }
};
let res_parent_mac = topo.compile_topology(cfg_parent_mac, env_pon_mac);
assert_true('guard_parent_mac_blocked', !res_parent_mac.ok);
assert_true('guard_parent_mac_code', has_code(res_parent_mac.errors, 'MACVLAN_PARENT_MAC_CONFLICT'));

/* Non-existent uplink_dev triggers UPLINK_DEV_MISSING */
let cfg_bad_dev = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', uplink_dev: 'eth0', vid: '41' }
	],
	port_binds: []
};
let res_bad_dev = topo.compile_topology(cfg_bad_dev, env_pon_mac);
assert_true('guard_missing_uplink_blocked', !res_bad_dev.ok);
assert_true('guard_missing_uplink_code', has_code(res_bad_dev.errors, 'UPLINK_DEV_MISSING'));

/* Standalone table inet airoha_mwan must never live in /etc/nftables.d/ (fw4 includes that inside table inet fw4) */
assert_true('nft_path_outside_etc_nftables_d', index(topo.NFT_INCLUDE_PATH, '/etc/nftables.d/') < 0);

/* Inbound WAN port-forwarding connmark pinning must run BEFORE `fib daddr type { local` and output chain restores mark */
let pos_inbound = index(nft_all_up, 'iifname "pppoe-mwan_wan1" ct state new ct mark set ct mark & 0xff00ffff | 0x00010000');
let pos_fib_local = index(nft_all_up, 'fib daddr type { local, broadcast, multicast } return');
assert_true('nft_inbound_pin_present', pos_inbound >= 0);
assert_true('nft_inbound_pin_before_fib_local', pos_inbound >= 0 && pos_fib_local > pos_inbound);
assert_true('nft_output_restore_present', index(nft_all_up, 'type route hook output priority mangle + 10; policy accept;') >= 0);

/* Stale default_pool & unused pool warnings */
let cfg_stale_pool = {
	global: { enabled: true, uplink_dev: 'pon0', default_pool: 'wanplus' },
	services: [
		{ id: 'wan1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' }
	],
	port_binds: [],
	pools: [{ id: 'chinanet', enabled: true, name: 'chinanet', policy: 'balanced', members: ['wan1:1:1', 'wan2:1:1'], fallback: 'default' }],
	rules: []
};
let res_stale_pool = topo.compile_topology(cfg_stale_pool, base_env);
assert_true('stale_default_pool_ok_with_warn', res_stale_pool.ok && has_code(res_stale_pool.warnings, 'STALE_DEFAULT_POOL'));

let cfg_unused_pool = {
	global: { enabled: true, uplink_dev: 'pon0', default_pool: '' },
	services: [
		{ id: 'wan1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' }
	],
	port_binds: [],
	pools: [{ id: 'chinanet', enabled: true, name: 'chinanet', policy: 'balanced', members: ['wan1:1:1', 'wan2:1:1'], fallback: 'default' }],
	rules: []
};
assert_true('unused_pool_warns', has_code(topo.compile_topology(cfg_unused_pool, base_env).warnings, 'POOL_UNUSED'));

/* ---- Section 11: v2.0 Smart Session Persistence, Proxy Zero-Conflict, Overflow, Telemetry & Route Simulator ---- */

/* 11.1 Transparent proxy guardrails (mangle + 5, lower-16-bit mark skip, Fake-IP 198.18.0.0/15, TUN skip, pref 15000) */
assert_true('v2_prerouting_mangle_plus_5', index(nft_all_up, 'type filter hook prerouting priority mangle + 5; policy accept;') >= 0);
assert_true('v2_proxy_mark_bypass', index(nft_all_up, 'meta mark & 0x0000ffff != 0 return') >= 0);
assert_true('v2_fake_ip_bypass', index(nft_all_up, '198.18.0.0/15') >= 0);
assert_true('v2_tun_iface_bypass', index(nft_all_up, '"utun", "tun*", "mihomo*"') >= 0);
assert_eq('v2_rule_pref_after_openclash', topo.MWAN_RULE_PREF_BASE, 15000);

/* 11.2 Smart Session Persistence (src_dst_sticky + src_sticky), PCC jhash, P2P accel, rule on_offline=reject, proxy_outbound_mark */
let cfg_v2 = {
	global: {
		enabled: true,
		uplink_dev: 'pon0',
		default_pool: 'main_sp',
		proxy_compat: true,
		proxy_outbound_mark: '0x19a2',
		proxy_outbound_target: 'wan1',
		p2p_accel_enabled: true,
		p2p_accel_pool: 'p2p_agg'
	},
	services: [
		{ id: 'wan1', enabled: true, name: 'Telecom', type: 'internet', mode: 'pppoe', vid: '41', weight: 2, priority: 10, down_mbps: 1000, up_mbps: 100 },
		{ id: 'wan2', enabled: true, name: 'Unicom', type: 'internet', mode: 'pppoe', vid: '42', weight: 1, priority: 20, down_mbps: 500, up_mbps: 50 }
	],
	port_binds: [],
	pools: [
		{ id: 'main_sp', enabled: true, name: 'Main Smart Persistence', policy: 'src_dst_sticky', sticky_timeout: 600, members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' },
		{ id: 'office_src', enabled: true, name: 'Office Src Persistence', policy: 'src_sticky', sticky_timeout: 900, members: ['wan1:10:1', 'wan2:20:1'], fallback: 'default' },
		{ id: 'pcc_pool', enabled: true, name: 'ROS PCC', policy: 'pcc_src_dst', members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' },
		{ id: 'p2p_agg', enabled: true, name: 'P2P Per-Conn', policy: 'per_conn', members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' },
		{ id: 'ov_pool', enabled: true, name: 'Overflow', policy: 'overflow', overflow_pct: 80, overflow_dir: 'any', members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' },
		{ id: 'lat_pool', enabled: true, name: 'Lowest RTT', policy: 'lowest_latency', latency_hysteresis_ms: 5, members: ['wan1:10:1', 'wan2:20:1'], fallback: 'default' }
	],
	rules: [
		{ id: 'r_bank', enabled: true, name: 'Bank Strict', family: 'ipv4', src_ip: '192.168.1.50/32', proto: 'tcp', dst_port: '443', target: 'wan2', sticky: true, on_offline: 'reject' },
		{ id: 'r_office', enabled: true, name: 'Office', family: 'ipv4', src_ip: '192.168.1.200/32', target: 'pool:office_src', sticky: true, on_offline: 'fallback' }
	],
	ipsets: []
};
let c_v2 = topo.compile_topology(cfg_v2, base_env);
assert_true('v2_compile_ok', c_v2.ok);
assert_eq('v2_pool_main_sp_policy', c_v2.pools.main_sp.policy, 'src_dst_sticky');
assert_eq('v2_pool_main_sp_timeout', c_v2.pools.main_sp.sticky_timeout, 600);
assert_eq('v2_valid_fwmark', topo.valid_fwmark_val('6666'), '0x1a0a');
assert_eq('v2_valid_fwmark_bad', topo.valid_fwmark_val('0x10000'), null);

let nft_v2_full = nft.render_nft_ruleset(c_v2, cfg_v2, { wan1: { status: 'online', latency_ms: 15 }, wan2: { status: 'online', latency_ms: 9 } }, {
	hot_reload: false,
	pool_runtimes: { ov_pool: { overflow_active: false }, lat_pool: { active_svc: null } }
});
assert_true('v2_sticky_v4_set_defined', index(nft_v2_full, 'set sticky_main_sp_wan1_v4') >= 0);
assert_true('v2_sticky_v4_type_srcdst', index(nft_v2_full, 'type ipv4_addr . ipv4_addr') >= 0);
assert_true('v2_sticky_src_set_defined', index(nft_v2_full, 'set sticky_office_src_wan1_v4') >= 0);
assert_true('v2_sticky_sliding_update', index(nft_v2_full, 'update @sticky_main_sp_wan1_v4 { ip saddr . ip daddr timeout 600s } counter goto mark_wan1') >= 0);
assert_true('v2_pcc_jhash_rendered', index(nft_v2_full, 'jhash ip saddr . ip daddr mod 3 vmap') >= 0);
assert_true('v2_p2p_bt_mark_rendered', index(nft_v2_full, 'ct mark & 0x40000000 != 0 counter goto pool_p2p_agg') >= 0);
assert_true('v2_p2p_ep_rendered', index(nft_v2_full, 'ip saddr . th sport @mwan_p2p_ep_v4 counter goto pool_p2p_agg') >= 0);
assert_true('v2_proxy_out_pin_rendered', index(nft_v2_full, 'meta mark & 0x0000ffff == 0x19a2 counter goto mark_wan1') >= 0);
assert_true('v2_overflow_idle_only_primary', index(nft_v2_full, 'chain pool_ov_pool {\n\t\tcounter goto mark_wan1') >= 0);
assert_true('v2_lowest_lat_picks_wan2', index(nft_v2_full, 'chain pool_lat_pool {\n\t\tcounter goto mark_wan2') >= 0);

/* 11.3 Zero-wipe hot-reload when wan2 goes offline: NEVER deletes table, flushes ONLY wan2 sticky sets, rejects r_bank */
let nft_v2_hot = nft.render_nft_ruleset(c_v2, cfg_v2, { wan1: { status: 'online', latency_ms: 15 }, wan2: { status: 'offline', latency_ms: null } }, {
	hot_reload: true,
	pool_runtimes: { ov_pool: { overflow_active: true } }
});
assert_true('v2_hot_no_delete_table', index(nft_v2_hot, 'delete table') < 0);
assert_true('v2_hot_add_base_prerouting', index(nft_v2_hot, 'add chain inet airoha_mwan prerouting { type filter hook prerouting priority mangle + 5; policy accept; }') >= 0);
assert_true('v2_hot_flush_only_dead_wan2_sticky', index(nft_v2_hot, 'flush set inet airoha_mwan sticky_main_sp_wan2_v4') >= 0);
assert_true('v2_hot_keeps_healthy_wan1_sticky', index(nft_v2_hot, 'flush set inet airoha_mwan sticky_main_sp_wan1_v4') < 0);
assert_true('v2_rule_strict_reject_on_offline', index(nft_v2_hot, 'counter reject comment "airoha-mwan:rule_reject:r_bank"') >= 0);

/* 11.4 Overflow active spills to both wan1 & wan2; degraded WAN halves weight */
let ov_active_res = nft.resolve_pool_active(c_v2.pools.ov_pool, { wan1: c_v2.services[0], wan2: c_v2.services[1] },
	{ wan1: { status: 'online' }, wan2: { status: 'online' } }, { overflow_active: true });
assert_eq('v2_overflow_active_2_members', length(ov_active_res), 2);
let deg_res = nft.resolve_pool_active(c_v2.pools.p2p_agg, { wan1: c_v2.services[0], wan2: c_v2.services[1] },
	{ wan1: { status: 'degraded', loss_pct: 30 }, wan2: { status: 'online', loss_pct: 0 } }, {});
assert_eq('v2_degraded_weight_halved', deg_res[0].weight, 1);

/* 11.5 Overflow & lowest-latency hysteresis state machines */
let ov_s = track.evaluate_overflow_state(null, 85, 80);
assert_true('v2_ov_1st_tick_not_active', !ov_s.state.active && !ov_s.changed);
ov_s = track.evaluate_overflow_state(ov_s.state, 86, 80);
assert_true('v2_ov_2nd_tick_enters_active', ov_s.state.active && ov_s.changed);
ov_s = track.evaluate_overflow_state(ov_s.state, 75, 80); /* inside deadband (70..80) */
assert_true('v2_ov_deadband_stays_active', ov_s.state.active && !ov_s.changed);
ov_s = track.evaluate_overflow_state(ov_s.state, 65, 80);
ov_s = track.evaluate_overflow_state(ov_s.state, 60, 80);
ov_s = track.evaluate_overflow_state(ov_s.state, 55, 80);
assert_true('v2_ov_3_low_ticks_clears', !ov_s.state.active && ov_s.changed);

let ll_keep = track.evaluate_lowest_latency_choice('wan1', [
	{ service_id: 'wan1', latency_ms: 14 },
	{ service_id: 'wan2', latency_ms: 11 }
], 5);
assert_eq('v2_ll_hysteresis_holds_wan1', ll_keep.active_svc, 'wan1');
let ll_sw = track.evaluate_lowest_latency_choice('wan1', [
	{ service_id: 'wan1', latency_ms: 25 },
	{ service_id: 'wan2', latency_ms: 11 }
], 5);
assert_eq('v2_ll_switches_to_wan2', ll_sw.active_svc, 'wan2');

/* 11.6 parse_nft_telemetry_json (counters + dynamic sticky sets + TTL) */
let sample_nft_json = sprintf('%J', {
	nftables: [
		{ rule: { comment: 'airoha-mwan:svc:wan1', expr: [{ counter: { packets: 120, bytes: 96000 } }] } },
		{ rule: { comment: 'airoha-mwan:rule:r_bank', expr: [{ counter: { packets: 42, bytes: 8400 } }] } },
		{ rule: { comment: 'airoha-mwan:sticky:main_sp:wan1', expr: [{ counter: { packets: 88, bytes: 50000 } }] } },
		{ rule: { comment: 'airoha-mwan:p2p:bt_mark', expr: [{ counter: { packets: 300, bytes: 450000 } }] } },
		{ set: {
			name: 'sticky_main_sp_wan1_v4',
			timeout: 600,
			elem: [
				{ elem: { val: { concat: ['192.168.1.10', '223.5.5.5'] }, timeout: 600, expires: 512 } }
			]
		} },
		{ set: { name: 'mwan_p2p_ep_v4', elem: [{ elem: { val: { concat: ['192.168.1.20', 51413] } } }] } }
	]
});
let nt_parsed = hw.parse_nft_telemetry_json(sample_nft_json, { include_entries: true });
assert_true('v2_nft_tel_avail', nt_parsed.available);
assert_eq('v2_nft_tel_svc_pkts', nt_parsed.svc_counters.wan1.packets, 120);
assert_eq('v2_nft_tel_rule_pkts', nt_parsed.rule_counters.r_bank.packets, 42);
assert_eq('v2_nft_tel_p2p_pkts', nt_parsed.p2p_counters.packets, 300);
assert_eq('v2_nft_tel_sticky_total', nt_parsed.sticky_total, 1);
assert_eq('v2_nft_tel_p2p_ep_cnt', nt_parsed.p2p_ep_count, 1);
assert_eq('v2_nft_tel_entry_ttl', nt_parsed.sticky_entries[0].ttl, 512);

/* 11.7 Route Simulator */
let sim_fake = nft.simulate_route_decision(c_v2, cfg_v2, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, nt_parsed.sticky_index, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '198.18.0.25', proto: 'tcp', dst_port: 443
});
assert_eq('v2_sim_fakeip_proxy_bypass', sim_fake.action, 'proxy_bypass');

let sim_sticky = nft.simulate_route_decision(c_v2, cfg_v2, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, nt_parsed.sticky_index, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '223.5.5.5', proto: 'tcp', dst_port: 443
});
assert_true('v2_sim_sticky_hit', sim_sticky.action == 'steer' && sim_sticky.sticky_hit && sim_sticky.egress.service_id == 'wan1');

let sim_p2p = nft.simulate_route_decision(c_v2, cfg_v2, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, nt_parsed.sticky_index, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '8.8.8.8', proto: 'udp', dst_port: 51413, is_p2p: true
});
assert_eq('v2_sim_p2p_accel_pool', sim_p2p.pool_id, 'p2p_agg');

let sim_rej = nft.simulate_route_decision(c_v2, cfg_v2, { wan1: { status: 'online' }, wan2: { status: 'offline' } }, {}, {}, {
	family: 'ipv4', src_ip: '192.168.1.50', dst_ip: '1.1.1.1', proto: 'tcp', dst_port: 443
});
assert_eq('v2_sim_strict_reject', sim_rej.action, 'reject');

/* ---- Section 12: Stage 2 (v2.1.0) App Catalog, Domain nftset, Per-WAN Split DNS & ISP CIDR Pack ---- */

/* 12.1 Domain validation, matching & redundant subdomain pruning */
assert_eq('v21_dom_strip_wildcard', catalog.valid_domain('*.Bilibili.COM.'), 'bilibili.com');
assert_eq('v21_dom_strip_prefix', catalog.valid_domain('domain:pvp.qq.com'), 'pvp.qq.com');
assert_eq('v21_dom_reject_ip', catalog.valid_domain('1.2.3.4'), null);
assert_eq('v21_dom_reject_metachar', catalog.valid_domain('a.com;rm -rf /'), null);
assert_eq('v21_dom_reject_single_label', catalog.valid_domain('localhost'), null);
assert_true('v21_dom_match_exact', catalog.domain_matches('qq.com', 'qq.com'));
assert_true('v21_dom_match_sub', catalog.domain_matches('pvp.qq.com', 'qq.com'));
assert_true('v21_dom_no_partial_match', !catalog.domain_matches('fakeqq.com', 'qq.com'));

let pruned = catalog.prune_redundant_domains(['pvp.qq.com', 'qq.com', 'a.b.qq.com', 'bilibili.com']);
assert_eq('v21_prune_len', length(pruned), 2);
assert_eq('v21_prune_0', pruned[0], 'bilibili.com');
assert_eq('v21_prune_1', pruned[1], 'qq.com');

/* 12.2 Non-overlapping port range merging */
let merged_ports = catalog.merge_port_ranges(['2000-2100', '2050', '2101', '80', '80', '17000-17005', '17003-17010']);
assert_eq('v21_merge_ports_str', join(',', merged_ports), '80,2000-2101,17000-17010');

/* 12.3 Fallback app catalog & built-in offline ISP CIDR pack */
let fallback_cat = catalog.load_app_catalog('/nonexistent/app_signatures.json');
assert_eq('v21_fallback_source', fallback_cat.source_kind, 'fallback');
assert_true('v21_fallback_has_apps', fallback_cat.app_count >= 25);
assert_true('v21_fallback_has_10_cats', length(fallback_cat.categories) == 10);

let isp_opts = { builtin_dir: 'root/usr/share/airoha-multiwan/isp', custom_dir: '/nonexistent/isp' };
let isp_list = catalog.inspect_isp_db(isp_opts);
assert_eq('v21_isp_5_packs', length(isp_list), 5);
let ct_pack = catalog.load_isp_entries('ct', isp_opts);
let cu_pack = catalog.load_isp_entries('cu', isp_opts);
let cm_pack = catalog.load_isp_entries('cm', isp_opts);
let cer_pack = catalog.load_isp_entries('cernet', isp_opts);
let cn_pack = catalog.load_isp_entries('cn', isp_opts);
assert_true('v21_isp_ct_count', ct_pack.source == 'builtin' && ct_pack.count > 2000);
assert_true('v21_isp_cu_count', cu_pack.source == 'builtin' && cu_pack.count > 1500);
assert_true('v21_isp_cm_count', cm_pack.source == 'builtin' && cm_pack.count > 800);
assert_true('v21_isp_cernet_count', cer_pack.source == 'builtin' && cer_pack.count > 50);
assert_true('v21_isp_cn_count', cn_pack.source == 'builtin' && cn_pack.count > 3000);

/* 12.4 Topology validation for Stage 2 fields */
let cfg_v21_bad = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', split_dns: 'not_an_ip' },
		{ id: 'wan2', enabled: true, type: 'internet', mode: 'pppoe', vid: '42', split_dns: '202.106.0.20' }
	],
	port_binds: [],
	pools: [],
	rules: [
		{ id: 'r_bad_isp', enabled: true, family: 'ipv4', match_isp: 'mars', target: 'wan2' },
		{ id: 'r_isp_v6', enabled: true, family: 'ipv6', match_isp: 'ct', target: 'wan2' },
		{ id: 'r_bad_dom', enabled: true, family: 'ipv4', match_domains: ['1.2.3.4'], target: 'wan2' }
	],
	ipsets: []
};
let c_v21_bad = topo.compile_topology(cfg_v21_bad, base_env);
assert_true('v21_bad_compile_fails', !c_v21_bad.ok);
assert_true('v21_err_bad_split_dns', has_code(c_v21_bad.errors, 'BAD_SPLIT_DNS'));
assert_true('v21_err_bad_isp', has_code(c_v21_bad.errors, 'BAD_RULE_ISP'));
assert_true('v21_err_isp_v6', has_code(c_v21_bad.errors, 'RULE_ISP_FAMILY_MISMATCH'));
assert_true('v21_err_bad_domain', has_code(c_v21_bad.errors, 'BAD_RULE_DOMAIN'));

/* 12.5 Per-WAN Split DNS resolution (auto-dedup secondary DNS + conflict detection) */
let cfg_v21 = {
	global: { enabled: true, uplink_dev: 'pon0', default_pool: 'main_sp', proxy_compat: true },
	services: [
		{ id: 'wan1', enabled: true, name: 'Telecom', type: 'internet', mode: 'pppoe', vid: '41', split_dns: '202.96.128.86', weight: 2, priority: 10 },
		{ id: 'wan2', enabled: true, name: 'Unicom', type: 'internet', mode: 'pppoe', vid: '42', weight: 1, priority: 20 },
		{ id: 'wan3', enabled: true, name: 'Unicom2', type: 'internet', mode: 'pppoe', vid: '43', weight: 1, priority: 30 }
	],
	port_binds: [],
	pools: [
		{ id: 'main_sp', enabled: true, name: 'Main', policy: 'src_dst_sticky', members: ['wan1:10:2', 'wan2:20:1'], fallback: 'default' }
	],
	rules: [
		{ id: 'r_bili', enabled: true, name: 'Bilibili CT', family: 'both', match_apps: ['oaf_bilibili'], match_domains: ['*.iqiyi.com'], split_dns: true, dom_timeout: 1800, target: 'wan1' },
		{ id: 'r_pubg', enabled: true, name: 'Peacekeeper CU', family: 'ipv4', match_apps: ['12001'], split_dns: true, target: 'wan2' },
		{ id: 'r_ct_isp', enabled: true, name: 'Telecom ISP', family: 'ipv4', match_isp: 'ct', target: 'wan1' },
		{ id: 'r_pool_dom', enabled: true, name: 'Pool Video', family: 'ipv4', match_domains: ['youku.com'], split_dns: true, target: 'pool:main_sp' }
	],
	ipsets: []
};
let c_v21 = topo.compile_topology(cfg_v21, base_env);
assert_true('v21_compile_ok', c_v21.ok);

let fake_netifd = {
	mwan_wan1: { up: true, dns_servers: ['202.96.134.133'] },
	mwan_wan2: { up: true, dns_servers: ['202.106.0.20', '202.106.196.115'] },
	mwan_wan3: { up: true, dns_servers: ['202.106.0.20', '202.106.196.115'] }
};
let sd_online = catalog.resolve_wan_split_dns(c_v21, fake_netifd, { wan1: { status: 'online' }, wan2: { status: 'online' }, wan3: { status: 'online' } });
assert_eq('v21_sd_wan1_explicit', sd_online.by_svc.wan1.ip, '202.96.128.86');
assert_eq('v21_sd_wan1_source', sd_online.by_svc.wan1.source, 'split_dns');
assert_eq('v21_sd_wan2_peerdns', sd_online.by_svc.wan2.ip, '202.106.0.20');
assert_eq('v21_sd_wan3_dedups_secondary', sd_online.by_svc.wan3.ip, '202.106.196.115');
assert_eq('v21_sd_no_conflicts', length(sd_online.conflicts), 0);

/* 12.6 dnsmasq 2.93 --nftset + Per-WAN Split DNS conf rendering */
let dm_online = catalog.render_dnsmasq_nftset_conf(c_v21, cfg_v21, fallback_cat, sd_online, { wan1: { status: 'online' }, wan2: { status: 'online' } });
assert_true('v21_dm_has_entries', dm_online.has_entries);
assert_true('v21_dm_nftset_v4_v6', index(dm_online.conf, '4#inet#airoha_mwan#mwan_dom_r_bili_v4,6#inet#airoha_mwan#mwan_dom_r_bili_v6') >= 0);
assert_true('v21_dm_server_split_wan1', index(dm_online.conf, 'server=/b23.tv/bilibili.com/bilivideo.com/hdslb.com/iqiyi.com/202.96.128.86') >= 0);
assert_true('v21_dm_pool_rule_no_server', index(dm_online.conf, 'server=/youku.com/') < 0);
assert_true('v21_dm_pool_rule_has_nftset', index(dm_online.conf, 'nftset=/youku.com/4#inet#airoha_mwan#mwan_dom_r_pool_dom_v4') >= 0);
assert_eq('v21_dm_output_pin_count', length(dm_online.output_pins), 1);
assert_eq('v21_dm_output_pin_ip', dm_online.output_pins[0].ip, '202.96.128.86');

/* When wan1 goes offline (fallback mode), Split DNS server= & output_pin are omitted so DNS never hangs */
let dm_wan1_off = catalog.render_dnsmasq_nftset_conf(c_v21, cfg_v21, fallback_cat, sd_online, { wan1: { status: 'offline' }, wan2: { status: 'online' } });
assert_true('v21_dm_offline_omits_server', index(dm_wan1_off.conf, '202.96.128.86') < 0);
assert_eq('v21_dm_offline_omits_pin', length(dm_wan1_off.output_pins), 0);

/* 12.7 nftables ruleset rendering for Stage 2 sets, port-only app, ISP set, Split DNS output pin & hot-reload */
let nft_v21_full = nft.render_nft_ruleset(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: false,
	catalog: fallback_cat,
	isp_entries: { ct: ['114.114.0.0/16', '202.96.0.0/16'] },
	split_dns_pins: dm_online.output_pins
});
assert_true('v21_nft_dom_v4_set', index(nft_v21_full, 'set mwan_dom_r_bili_v4') >= 0);
assert_true('v21_nft_dom_v6_set', index(nft_v21_full, 'set mwan_dom_r_bili_v6') >= 0);
assert_true('v21_nft_isp_ct_set', index(nft_v21_full, 'set mwan_isp_ct_v4') >= 0);
assert_true('v21_nft_isp_automerge', index(nft_v21_full, 'auto-merge') >= 0);
assert_true('v21_nft_rule_dom_v4', index(nft_v21_full, 'ip daddr @mwan_dom_r_bili_v4 counter goto mark_wan1 comment "airoha-mwan:rule:r_bili"') >= 0);
assert_true('v21_nft_rule_dom_v6', index(nft_v21_full, 'ip6 daddr @mwan_dom_r_bili_v6 counter goto mark_wan1 comment "airoha-mwan:rule:r_bili"') >= 0);
assert_true('v21_nft_rule_port_only_tcp', index(nft_v21_full, 'tcp dport { 17500, 31003 } counter goto mark_wan2 comment "airoha-mwan:rule:r_pubg"') >= 0);
assert_true('v21_nft_rule_port_only_udp', index(nft_v21_full, 'udp dport { 17000, 17005, 17777, 18301 } counter goto mark_wan2 comment "airoha-mwan:rule:r_pubg"') >= 0);
assert_true('v21_nft_rule_isp_ct', index(nft_v21_full, 'ip daddr @mwan_isp_ct_v4 counter goto mark_wan1 comment "airoha-mwan:rule:r_ct_isp"') >= 0);
assert_true('v21_nft_output_split_dns', index(nft_v21_full, 'ip daddr 202.96.128.86 meta l4proto { udp, tcp } th dport 53 counter goto mark_wan1 comment "airoha-mwan:split_dns:wan1"') >= 0);

let nft_v21_hot = nft.render_nft_ruleset(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: true,
	catalog: fallback_cat,
	isp_entries: { ct: ['114.114.0.0/16'] },
	split_dns_pins: dm_online.output_pins
});
assert_true('v21_hot_flushes_static_isp_set', index(nft_v21_hot, 'flush set inet airoha_mwan mwan_isp_ct_v4') >= 0);
assert_true('v21_hot_preserves_dynamic_dom_set', index(nft_v21_hot, 'flush set inet airoha_mwan mwan_dom_r_bili_v4') < 0);

/* 12.8 Telemetry parser for Stage 2 dynamic domain sets, ISP sets & Split DNS counters */
let sample_v21_json = sprintf('%J', {
	nftables: [
		{ rule: { comment: 'airoha-mwan:split_dns:wan1', expr: [{ counter: { packets: 19, bytes: 1420 } }] } },
		{ set: { name: 'mwan_dom_r_bili_v4', elem: [{ elem: { val: '119.29.10.20', timeout: 1800, expires: 1500 } }] } },
		{ set: { name: 'mwan_isp_ct_v4', elem: ['114.114.0.0/16', '202.96.0.0/16'] } }
	]
});
let nt21 = hw.parse_nft_telemetry_json(sample_v21_json, { include_entries: true });
assert_eq('v21_tel_split_dns_pkts', nt21.split_dns_counters.wan1.packets, 19);
assert_eq('v21_tel_dom_set_cnt', nt21.dom_set_counts.r_bili.v4, 1);
assert_true('v21_tel_dom_set_ip_indexed', !!nt21.dom_set_ips.r_bili['119.29.10.20']);
assert_eq('v21_tel_isp_set_cnt', nt21.isp_set_counts.ct, 2);

/* 12.9 Route Simulator for Stage 2 Domain, Live @mwan_dom IP, App Port & ISP CIDR */
let sim_dom = nft.simulate_route_decision(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, {}, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '119.29.10.20', dst_domain: 'api.bilibili.com', proto: 'tcp', dst_port: 443
}, { catalog: fallback_cat, split_dns_info: sd_online });
assert_eq('v21_sim_domain_rule', sim_dom.matched_rule, 'r_bili');
assert_eq('v21_sim_domain_egress', sim_dom.egress.service_id, 'wan1');
assert_true('v21_sim_domain_split_dns_trace', index(join('\n', sim_dom.trace), 'Per-WAN Split DNS active') >= 0);

let sim_dom_ip = nft.simulate_route_decision(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, {}, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '119.29.10.20', proto: 'tcp', dst_port: 443
}, { catalog: fallback_cat, dom_set_ips: nt21.dom_set_ips });
assert_eq('v21_sim_live_dom_ip', sim_dom_ip.matched_rule, 'r_bili');

let sim_pubg = nft.simulate_route_decision(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, {}, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '120.55.1.1', proto: 'udp', dst_port: 17005
}, { catalog: fallback_cat, isp_entries: { ct: ['114.114.0.0/16'] } });
assert_eq('v21_sim_port_only_app', sim_pubg.matched_rule, 'r_pubg');
assert_eq('v21_sim_port_only_egress', sim_pubg.egress.service_id, 'wan2');

let sim_isp = nft.simulate_route_decision(c_v21, cfg_v21, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {}, {}, {
	family: 'ipv4', src_ip: '192.168.1.10', dst_ip: '114.114.114.114', proto: 'tcp', dst_port: 443
}, { catalog: fallback_cat, isp_entries: { ct: ['114.114.0.0/16'] } });
assert_eq('v21_sim_isp_ct', sim_isp.matched_rule, 'r_ct_isp');
assert_eq('v21_sim_isp_egress', sim_isp.egress.service_id, 'wan1');

/* ---- Section 13: Stage 3 (v2.2.0) 4-Layer Self-Learning, Shared CDN Guard, Elephant/P2P, Affinity & 1D-TCN ---- */

/* 13.1 Root domain extraction & incremental O(delta) audit_log parser */
assert_eq('v22_root_std', learn.extract_root_domain('upos-sz-mirror.bilibili.com'), 'bilibili.com');
assert_eq('v22_root_cctld', learn.extract_root_domain('dns.weixin.qq.com.cn'), 'qq.com.cn');
assert_eq('v22_root_cojp', learn.extract_root_domain('api.shop.co.jp'), 'shop.co.jp');
assert_eq('v22_slash24', learn.ipv4_slash24('120.55.10.42'), '120.55.10.0/24');

let sample_audit = join('\n', [
	'9370\t1700000100\t4\t6\t192.168.2.10\t40001\t120.55.10.3\t443\taa:bb:cc:dd:ee:01\t-1\ttls_sni\t10\tcat_oaf_bilibili\t哔哩哔哩\tapi.bilibili.com\t1200',
	'9369\t1700000090\t4\t6\t192.168.2.10\t40000\t120.55.10.2\t443\taa:bb:cc:dd:ee:01\t-1\ttls_sni\t10\tcat_oaf_bilibili\t哔哩哔哩\tapi.bilibili.com\t1100',
	'9368\t1700000080\t4\t6\t192.168.2.10\t39999\t120.55.10.1\t443\taa:bb:cc:dd:ee:01\t-1\ttls_sni\t10\tcat_oaf_bilibili\t哔哩哔哩\tapi.bilibili.com\t1000',
	'9367\t1700000070\t4\t17\t39.144.163.41\t38341\t10.70.55.187\t52382\taa:bb:cc:dd:ee:01\t0\tbt_dpi\t25\t-\t-\t-\t702'
]);
let delta1 = learn.parse_audit_log_delta(sample_audit, 9367, 100);
assert_eq('v22_delta_max_seq', delta1.max_seq, 9370);
assert_eq('v22_delta_count_stops_at_last_seq', length(delta1.events), 3);
assert_eq('v22_delta_chrono_first', delta1.events[0].seq, 9368);
assert_eq('v22_delta_strips_cat_prefix', delta1.events[0].app_id, 'oaf_bilibili');

/* 13.2 L1: Non-CDN /24 auto-promotion (>= 3 distinct IPs within 10m) */
let cfg_v22 = {
	global: {
		enabled: true, uplink_dev: 'pon0', default_pool: 'main_sp',
		proxy_compat: true, p2p_accel_enabled: true, p2p_accel_pool: 'p2p_agg',
		learn_enabled: true, learn_dpi_backfill: true, learn_slash24_promote: true,
		learn_elephant_p2p: true, learn_tcn_enabled: true, learn_tcn_finetune: true,
		learn_affinity_probe: true, learn_ignore: ['ignored.example.com']
	},
	services: [
		{ id: 'wan1', enabled: true, name: 'CT', type: 'internet', mode: 'pppoe', vid: '41', weight: 10, priority: 10, down_mbps: 1000, up_mbps: 100 },
		{ id: 'wan2', enabled: true, name: 'CU', type: 'internet', mode: 'pppoe', vid: '42', weight: 10, priority: 20, down_mbps: 500, up_mbps: 50 }
	],
	port_binds: [],
	pools: [
		{ id: 'main_sp', enabled: true, name: 'Main', policy: 'src_dst_sticky', members: ['wan1:10:10', 'wan2:20:10'], fallback: 'default' },
		{ id: 'p2p_agg', enabled: true, name: 'P2P', policy: 'per_conn', members: ['wan1:10:10', 'wan2:20:10'], fallback: 'default' }
	],
	rules: [
		{ id: 'r_bili', enabled: true, name: 'Bilibili', family: 'ipv4', match_apps: ['oaf_bilibili'], dom_timeout: 1800, target: 'wan1', on_offline: 'fallback' },
		{ id: 'r_strict', enabled: true, name: 'Strict Bank', family: 'ipv4', match_domains: ['mybank.example.com'], dom_timeout: 1800, target: 'wan2', on_offline: 'reject' }
	],
	ipsets: []
};
let c_v22 = topo.compile_topology(cfg_v22, base_env);
assert_true('v22_compile_ok', c_v22.ok);

let mem = learn.make_learn_memory();
let lres1 = learn.evaluate_dpi_learning(mem, delta1.events, [], c_v22, cfg_v22, fallback_cat, { now: 1700000100 });
assert_true('v22_dpi_backfill_ip', index(join('\n', lres1.nft_cmds), 'add element inet airoha_mwan mwan_dom_r_bili_v4 { 120.55.10.1 timeout 1800s }') >= 0);
assert_true('v22_slash24_promoted', index(join('\n', lres1.nft_cmds), 'add element inet airoha_mwan mwan_dom24_r_bili_v4 { 120.55.10.0/24 timeout 21600s }') >= 0);
assert_eq('v22_promoted_24_count', lres1.promoted_24_count, 1);

/* 13.3 Shared CDN IP Collision Guard: retracts /24, shrinks TTL -> 60s, protects strict_reject */
let cdn_events = [
	{ seq: 9371, ts: 1700000110, family: 4, proto: 6, src_ip: '192.168.2.11', sport: 41000, dst_ip: '120.55.10.3', dport: 443, source: 'tls_sni', app_id: '', app_name: '', host: 'other-tenant.cdn-example.net', bytes: 800 },
	{ seq: 9372, ts: 1700000112, family: 4, proto: 6, src_ip: '192.168.2.12', sport: 41001, dst_ip: '120.55.10.3', dport: 443, source: 'tls_sni', app_id: 'oaf_bilibili', app_name: '哔哩哔哩', host: 'api.bilibili.com', bytes: 900 },
	{ seq: 9373, ts: 1700000115, family: 4, proto: 6, src_ip: '192.168.2.12', sport: 41002, dst_ip: '120.55.10.3', dport: 443, source: 'tls_sni', app_id: '', app_name: '', host: 'mybank.example.com', bytes: 900 }
];
let lres2 = learn.evaluate_dpi_learning(mem, cdn_events, [], c_v22, cfg_v22, fallback_cat, { now: 1700000115 });
let cmds2 = join('\n', lres2.nft_cmds);
assert_eq('v22_shared_cdn_detected', lres2.shared_cdn_count, 1);
assert_true('v22_shared_cdn_retracts_slash24', index(cmds2, 'delete element inet airoha_mwan mwan_dom24_r_bili_v4 { 120.55.10.0/24 }') >= 0);
assert_true('v22_shared_cdn_shrinks_ttl_60s', index(cmds2, 'add element inet airoha_mwan mwan_dom_r_bili_v4 { 120.55.10.3 timeout 60s }') >= 0);
assert_true('v22_shared_cdn_protects_strict_reject', index(cmds2, 'mwan_dom_r_strict_v4') < 0);

/* 13.4 L2: P2P Swarm (inbound LAN extraction) & Elephant Burst (Finance excluded) */
let bt_delta = learn.parse_audit_log_delta(sample_audit, 9366, 100);
let bt_only = filter(bt_delta.events, e => e.source == 'bt_dpi');
let ele_flows = [
	{ family: 4, proto: 6, src_ip: '192.168.2.50', sport: 50001, dst_ip: '203.0.113.10', dport: 443, source: 'tls_sni', app_id: 'oaf_7032', app_name: '阿里云盘', host: 'cdn.aliyundrive.com', bytes: 900000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.50', sport: 50002, dst_ip: '203.0.113.11', dport: 443, source: 'tls_sni', app_id: 'oaf_7032', app_name: '阿里云盘', host: 'cdn.aliyundrive.com', bytes: 900000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.50', sport: 50003, dst_ip: '203.0.113.12', dport: 443, source: 'tls_sni', app_id: 'oaf_7032', app_name: '阿里云盘', host: 'cdn.aliyundrive.com', bytes: 900000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.50', sport: 50004, dst_ip: '203.0.113.13', dport: 443, source: 'tls_sni', app_id: 'oaf_7032', app_name: '阿里云盘', host: 'cdn.aliyundrive.com', bytes: 900000 },
	/* Finance flows must NEVER be aggregated as Elephant P2P */
	{ family: 4, proto: 6, src_ip: '192.168.2.60', sport: 60001, dst_ip: '198.51.100.10', dport: 443, source: 'tls_sni', app_id: 'oaf_alipay', app_name: '支付宝', host: 'pay.alipay.com', bytes: 1500000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.60', sport: 60002, dst_ip: '198.51.100.11', dport: 443, source: 'tls_sni', app_id: 'oaf_alipay', app_name: '支付宝', host: 'pay.alipay.com', bytes: 1500000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.60', sport: 60003, dst_ip: '198.51.100.12', dport: 443, source: 'tls_sni', app_id: 'oaf_alipay', app_name: '支付宝', host: 'pay.alipay.com', bytes: 1500000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.60', sport: 60004, dst_ip: '198.51.100.13', dport: 443, source: 'tls_sni', app_id: 'oaf_alipay', app_name: '支付宝', host: 'pay.alipay.com', bytes: 1500000 }
];
let lres3 = learn.evaluate_dpi_learning(mem, bt_only, ele_flows, c_v22, cfg_v22, fallback_cat, { now: 1700000120 });
let cmds3 = join('\n', lres3.nft_cmds);
assert_true('v22_bt_inbound_extracts_lan_ip', index(cmds3, 'add element inet airoha_mwan mwan_p2p_ep_v4 { 10.70.55.187 . 52382 timeout 300s }') >= 0);
assert_true('v22_bt_never_leaks_wan_peer', index(cmds3, '39.144.163.41') < 0);
assert_true('v22_elephant_aggregates_cloud_dl', index(cmds3, 'add element inet airoha_mwan mwan_p2p_ep_v4 { 192.168.2.50 . 50001 timeout 300s }') >= 0);
assert_true('v22_elephant_excludes_finance', index(cmds3, '192.168.2.60') < 0);

/* 13.5 L3: Low-budget hot-/24 RTT affinity probing & 2-streak anti-flapping */
let aff_cands = learn.pick_affinity_candidates(mem, ele_flows, cfg_v22, 1700000130);
assert_true('v22_aff_budget_ok', length(aff_cands) >= 1 && length(aff_cands) <= 3);
let ap1 = learn.evaluate_affinity_probe(mem, '203.0.113.0/24', { wan1: 12.0, wan2: 58.0 }, 1700000130);
assert_true('v22_aff_1st_win_not_yet', !ap1.promoted && ap1.streak == 1);
let ap2 = learn.evaluate_affinity_probe(mem, '203.0.113.0/24', { wan1: 14.0, wan2: 55.0 }, 1700000195);
assert_true('v22_aff_2nd_win_promotes', ap2.promoted && ap2.svc == 'wan1' && index(ap2.nft_cmd, 'mwan_affinity_wan1_v4 { 203.0.113.0/24 timeout 86400s }') >= 0);
let ap_small = learn.evaluate_affinity_probe(mem, '198.51.100.0/24', { wan1: 20.0, wan2: 28.0 }, 1700000200);
assert_true('v22_aff_small_gap_ignored', !ap_small.promoted);

/* 13.6 L3: 1D-TCN deadband & nftables Tier-3 affinity + TCN weight scaling + hot-reload retention */
let db_noop = learn.apply_tcn_weight_deadband({ wan1: 1.0, wan2: 1.0 }, { wan1: { factor: 1.06 }, wan2: { factor: 0.94 } });
assert_true('v22_tcn_deadband_holds_small_shift', !db_noop.changed);
let db_shift = learn.apply_tcn_weight_deadband({ wan1: 1.0, wan2: 1.0 }, { wan1: { factor: 0.40 }, wan2: { factor: 1.30 } });
assert_true('v22_tcn_deadband_triggers_on_large_shift', db_shift.changed && db_shift.factors.wan1 == 0.40 && db_shift.factors.wan2 == 1.30);

let nft_v22_full = nft.render_nft_ruleset(c_v22, cfg_v22, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: false, catalog: fallback_cat, tcn_factors: { wan1: 0.40, wan2: 1.30 }
});
assert_true('v22_nft_dom24_set_defined', index(nft_v22_full, 'set mwan_dom24_r_bili_v4') >= 0);
assert_true('v22_nft_affinity_set_defined', index(nft_v22_full, 'set mwan_affinity_wan1_v4') >= 0);
assert_true('v22_nft_tcn_weights_applied', index(nft_v22_full, 'numgen inc mod 17 vmap { 0-3 : goto pick_main_sp_wan1, 4-16 : goto pick_main_sp_wan2 }') >= 0);
let pos_rule = index(nft_v22_full, 'airoha-mwan:rule:r_bili');
let pos_aff = index(nft_v22_full, 'airoha-mwan:affinity:wan1');
let pos_def = index(nft_v22_full, 'goto pool_main_sp');
assert_true('v22_nft_tier_order_explicit_before_affinity_before_default', pos_rule >= 0 && pos_aff > pos_rule && pos_def > pos_aff);

let nft_v22_hot = nft.render_nft_ruleset(c_v22, cfg_v22, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: true, catalog: fallback_cat, tcn_factors: { wan1: 0.40, wan2: 1.30 }
});
assert_true('v22_hot_preserves_dom24_and_affinity', index(nft_v22_hot, 'flush set inet airoha_mwan mwan_dom24_') < 0 && index(nft_v22_hot, 'flush set inet airoha_mwan mwan_affinity_') < 0);

/* 13.7 L4: White-box discovery snapshot surfaces non-catalog domains & Shared CDN alerts */
let snap22 = learn.build_discovery_snapshot(mem, [
	{ family: 4, proto: 6, src_ip: '192.168.2.166', sport: 35238, dst_ip: '124.71.107.153', dport: 443, source: 'audit_sni', app_id: '', app_name: '', host: 'cn.device-inner.narwaltech.com', bytes: 7090 }
], c_v22, cfg_v22, fallback_cat, { ok: true, params: 362, wans: { wan1: { risk: 0.12, stability: 0.94, factor: 1.15 } } }, 1700000200);
assert_true('v22_snap_surfaces_niche_domain', length(filter(snap22.active_discoveries, d => d.root_domain == 'narwaltech.com')) == 1);
assert_eq('v22_snap_has_shared_cdn_alert', length(snap22.shared_cdn_alerts), 1);
assert_true('v22_snap_has_learned_records', length(snap22.learned_records) >= 3);

/* ============================================================================
 * Section 14: Stage 3b (v2.3) Auto-Pilot Trial, Scene Presets, Export/Import & Pro Pipeline
 * ============================================================================ */
let cfg_v23 = {
	global: {
		enabled: true, uplink_dev: 'pon0', manage_firewall: true, default_pool: 'main_sp',
		proxy_compat: true, learn_enabled: true, ui_mode: 'scene', scene_preset: 'smart_agg',
		autopilot_enabled: true, autopilot_mode: 'auto', autopilot_trial_hours: 72,
		autopilot_min_samples: 4, autopilot_min_adv_ms: 15, autopilot_probe_budget: 3,
		autopilot_max_rules: 32, learn_ignore: ['ignored-site.test']
	},
	services: [
		{ id: 'wan1', enabled: true, name: 'Telecom', type: 'internet', mode: 'pppoe', vid: '41', weight: 10, priority: 10, defaultroute: true, split_dns: '202.96.128.86' },
		{ id: 'wan2', enabled: true, name: 'Unicom', type: 'internet', mode: 'pppoe', vid: '42', weight: 10, priority: 10, defaultroute: true, split_dns: '123.123.123.123' }
	],
	port_binds: [],
	pools: [
		{ id: 'main_sp', enabled: true, name: 'Main SP', policy: 'src_dst_sticky', members: ['wan1:10:10', 'wan2:10:10'], sticky_timeout: 600 }
	],
	rules: [
		{ id: 'r_bili', enabled: true, name: 'Bili Explicit', family: 'both', proto: 'any', match_domains: ['bilibili.com'], split_dns: true, target: 'wan1', sticky: true, on_offline: 'fallback' }
	],
	ipsets: []
};
let c_v23 = topo.compile_topology(cfg_v23, { present_ports: ['lan1', 'lan2'], has_kmod_macvlan: true, macvlan_hw_offload: true });
assert_true('v23_compile_ok', c_v23.ok);

/* 14.1 Auto-Pilot DPI ingestion: clean domain, explicit override, shared CDN skip, ignore list */
let ap = autopilot.make_autopilot_state(1700001000, 72);
let ap_evs = [
	{ family: 4, proto: 6, src_ip: '192.168.2.10', sport: 40001, dst_ip: '110.242.68.10', dport: 443, app_id: '', app_name: 'Steam', host: 'store.steampowered.com', bytes: 120000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.10', sport: 40002, dst_ip: '110.242.68.10', dport: 443, app_id: '', app_name: 'Steam', host: 'cdn.steampowered.com', bytes: 80000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.10', sport: 40003, dst_ip: '114.236.92.1', dport: 443, app_id: '', app_name: 'Bilibili', host: 'api.bilibili.com', bytes: 50000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.10', sport: 40004, dst_ip: '104.18.20.5', dport: 443, app_id: '', app_name: 'SharedApp', host: 'a.sharedcdn.test', bytes: 40000 },
	{ family: 4, proto: 6, src_ip: '192.168.2.10', sport: 40005, dst_ip: '198.51.100.55', dport: 443, app_id: '', app_name: '', host: 'sub.ignored-site.test', bytes: 10000 }
];
autopilot.ingest_dpi_candidates(ap, ap_evs, [], fallback_cat, cfg_v23, { '104.18.20.5': true }, 1700001010);
assert_eq('v23_ap_steam_trialing', ap.candidates['dom:steampowered.com'].status, 'trialing');
assert_eq('v23_ap_bili_explicit_override', ap.candidates['dom:bilibili.com'].status, 'pinned_override');
assert_eq('v23_ap_shared_cdn_skipped', ap.candidates['dom:sharedcdn.test'].status, 'shared_cdn_skip');
assert_eq('v23_ap_ignored_marked', ap.candidates['dom:ignored-site.test'].status, 'ignored');

/* 14.2 Probe target picking respects exclusions & budget */
let picks = autopilot.pick_autopilot_probe_targets(ap, cfg_v23, ['wan1', 'wan2'], 1700001020);
assert_eq('v23_ap_picks_only_eligible', length(picks), 1);
assert_eq('v23_ap_picks_steam', picks[0].key, 'dom:steampowered.com');

/* 14.3 Multi-WAN TCP RTT scoring -> 2-streak anti-flapping -> auto-classified */
for (let r = 0; r < 5; r++) {
	autopilot.record_autopilot_probe(ap, 'dom:steampowered.com', {
		wan1: { ok: true, rtt_ms: 48.0 + r * 0.5 },
		wan2: { ok: true, rtt_ms: 14.0 + r * 0.2 }
	}, cfg_v23, 1700001050 + r * 35);
}
let sc = ap.candidates['dom:steampowered.com'];
assert_eq('v23_ap_classified_auto', sc.status, 'classified');
assert_eq('v23_ap_winner_wan2', sc.recommended_wan, 'wan2');
assert_true('v23_ap_gain_over_30ms', sc.gain_ms >= 30.0);
assert_true('v23_ap_confidence_high', sc.confidence >= 80);

/* 14.4 Auto-Pilot Tier-3a virtual rules -> dnsmasq Split DNS + nftables @mwan_ap_wan2_v4 */
let vrules_on = autopilot.build_autopilot_virtual_rules(ap, cfg_v23, { wan1: { status: 'online' }, wan2: { status: 'online' } });
assert_eq('v23_vrules_one_bucket', length(vrules_on), 1);
assert_eq('v23_vrules_svc_wan2', vrules_on[0].svc_id, 'wan2');
let sd23 = catalog.resolve_wan_split_dns(c_v23, {}, { wan1: { status: 'online' }, wan2: { status: 'online' } });
let dm23 = catalog.render_dnsmasq_nftset_conf(c_v23, cfg_v23, fallback_cat, sd23, { wan1: { status: 'online' }, wan2: { status: 'online' } }, vrules_on);
assert_true('v23_dnsmasq_emits_ap_nftset', index(dm23.conf, 'nftset=/steampowered.com/4#inet#airoha_mwan#mwan_ap_wan2_v4,6#inet#airoha_mwan#mwan_ap_wan2_v6') >= 0);
assert_true('v23_dnsmasq_emits_ap_split_dns', index(dm23.conf, 'server=/steampowered.com/123.123.123.123') >= 0);

let nft23_on = nft.render_nft_ruleset(c_v23, cfg_v23, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: false, catalog: fallback_cat, split_dns_pins: dm23.output_pins, autopilot_vrules: vrules_on
});
assert_true('v23_nft_ap_set_defined', index(nft23_on, 'set mwan_ap_wan2_v4') >= 0);
let p_exp23 = index(nft23_on, 'airoha-mwan:rule:r_bili');
let p_ap23 = index(nft23_on, 'airoha-mwan:autopilot:wan2');
let p_aff23 = index(nft23_on, 'airoha-mwan:affinity:wan1');
assert_true('v23_nft_tier_order_explicit_ap_affinity', p_exp23 >= 0 && p_ap23 > p_exp23 && p_aff23 > p_ap23);

/* 14.5 Turning OFF autopilot_enabled stops live Tier-3a steering BUT keeps results exportable for fine-tuning! */
cfg_v23.global.autopilot_enabled = false;
let vrules_off = autopilot.build_autopilot_virtual_rules(ap, cfg_v23, { wan1: { status: 'online' }, wan2: { status: 'online' } });
assert_eq('v23_disabled_emits_no_vrules', length(vrules_off), 0);
let nft23_off = nft.render_nft_ruleset(c_v23, cfg_v23, { wan1: { status: 'online' }, wan2: { status: 'online' } }, {
	hot_reload: false, catalog: fallback_cat, autopilot_vrules: vrules_off
});
assert_true('v23_disabled_omits_ap_nft_rules', index(nft23_off, 'airoha-mwan:autopilot:') < 0);

let exp_json = autopilot.export_config_payload(cfg_v23, ap, { scope: 'autopilot', format: 'json' });
assert_true('v23_export_json_works_when_off', exp_json.ok && exp_json.count == 1 && index(exp_json.content, 'steampowered.com') >= 0);
let exp_uci = autopilot.export_config_payload(cfg_v23, ap, { scope: 'autopilot', format: 'uci' });
assert_true('v23_export_uci_works_when_off', exp_uci.ok && index(exp_uci.content, "config rule 'ap_") >= 0 && index(exp_uci.content, 'Auto-Pilot evidence') >= 0);
let exp_full = autopilot.export_config_payload(cfg_v23, ap, { scope: 'full', format: 'json' });
assert_true('v23_export_full_json_ok', exp_full.ok && index(exp_full.content, '"pools"') >= 0 && index(exp_full.content, '"autopilot_rules"') >= 0);

/* 14.6 Import validator parses edited Auto-Pilot JSON cleanly and rejects malformed payloads */
let imp_ok = autopilot.validate_import_json(exp_json.content, 'merge_rules', cfg_v23);
assert_true('v23_import_valid_json_ok', imp_ok.ok && length(imp_ok.rules) == 1 && imp_ok.rules[0].target == 'wan2');
let imp_bad = autopilot.validate_import_json('{not-valid-json', 'merge_rules', cfg_v23);
assert_true('v23_import_rejects_bad_json', !imp_bad.ok && length(imp_bad.errors) >= 1);

/* 14.7 Scene Mode 5 presets generate clean pools, P2P synergy & scene_* rules */
let sc_agg = autopilot.build_scene_preset_plan({ preset: 'smart_agg', weights: { wan1: 2, wan2: 1 }, p2p_accel: true }, cfg_v23);
assert_true('v23_scene_smart_agg_ok', sc_agg.ok && length(sc_agg.pools) == 2 && sc_agg.pools[0].policy == 'src_dst_sticky' && sc_agg.pools[1].policy == 'per_conn');
let sc_isp = autopilot.build_scene_preset_plan({ preset: 'isp_direct', isp_map: { wan1: 'ct', wan2: 'cu' } }, cfg_v23);
assert_true('v23_scene_isp_direct_ok', sc_isp.ok && length(sc_isp.scene_rules) == 2 && sc_isp.scene_rules[0].id == 'scene_isp_ct');
let sc_game = autopilot.build_scene_preset_plan({ preset: 'gaming_lowlat' }, cfg_v23);
assert_true('v23_scene_gaming_ok', sc_game.ok && sc_game.pools[0].policy == 'lowest_latency' && length(sc_game.scene_rules) == 1);
let sc_fo = autopilot.build_scene_preset_plan({ preset: 'active_standby', primary_wan: 'wan2' }, cfg_v23);
assert_true('v23_scene_failover_ok', sc_fo.ok && sc_fo.pools[0].policy == 'failover' && index(sc_fo.pools[0].members[1], 'wan2:10:') == 0);
let sc_ov = autopilot.build_scene_preset_plan({ preset: 'overflow_auto', primary_wan: 'wan1', overflow_pct: 75 }, cfg_v23);
assert_true('v23_scene_overflow_ok', sc_ov.ok && sc_ov.pools[0].policy == 'overflow' && sc_ov.pools[0].overflow_pct == 75);

/* 14.8 Telemetry parser captures airoha-mwan:autopilot counters & @mwan_ap_* set counts */
let ap_nft_mock = sprintf('%J', {
	nftables: [
		{ rule: { comment: 'airoha-mwan:autopilot:wan2', expr: [{ counter: { packets: 420, bytes: 128000 } }] } },
		{ set: { name: 'mwan_ap_wan2_v4', elem: ['110.242.68.10', '110.242.68.11'] } }
	]
});
let ap_tel = hw.parse_nft_telemetry_json(ap_nft_mock, {});
assert_eq('v23_nft_tel_ap_counter', ap_tel.autopilot_counters.wan2.packets, 420);
assert_eq('v23_nft_tel_ap_set_cnt', ap_tel.autopilot_set_counts.wan2.v4, 2);

/* ============================================================================
 * 15. v2.4 Existing OpenWrt WAN Discovery, Zero-Drop Binding & Import Guardrails
 * ============================================================================ */
let mock_existing_wans = {
	wan: {
		iface: 'wan',
		iface6: 'wan_6',
		proto: 'pppoe',
		device: 'pon0.3961',
		l3_device: 'pppoe-wan',
		phys_uplink: 'pon0',
		vid: 3961,
		disabled: false,
		up: true,
		ipv4: '10.70.55.187/32',
		ip4_addr: '10.70.55.187',
		ipv6: '2408:8206::1/64',
		gateway4: '10.70.0.1',
		gateway6: 'fe80::9a3f:60ff:feab:a831',
		dns_servers: ['202.106.195.68'],
		in_wan_zone: true,
		importable: true
	},
	wan_eth: {
		iface: 'wan_eth',
		iface6: '',
		proto: 'dhcp',
		device: 'lan4',
		l3_device: 'lan4',
		phys_uplink: 'lan4',
		vid: null,
		disabled: false,
		up: true,
		ipv4: '192.168.100.2/24',
		ip4_addr: '192.168.100.2',
		gateway4: '192.168.100.1',
		in_wan_zone: false,
		importable: true
	}
};

/* 15.1 Zero-drop bind of native network.wan emits ZERO UCI devices/interfaces and pins pppoe-wan in nft */
let cfg_v24_bind = {
	global: { enabled: true, uplink_dev: 'pon0', default_pool: 'p_main', proxy_compat: true },
	services: [
		{ id: 'wan', enabled: true, name: 'Unicom Main', type: 'internet', mode: 'existing', bind_iface: 'wan', weight: 2, priority: 10 },
		{ id: 'wan_eth', enabled: true, name: 'Backup Eth', type: 'internet', mode: 'existing', bind_iface: 'wan_eth', weight: 1, priority: 20 }
	],
	port_binds: [],
	pools: [
		{ id: 'p_main', enabled: true, name: 'Main Pool', policy: 'src_dst_sticky', members: ['wan:10:2', 'wan_eth:20:1'] }
	],
	rules: [],
	ipsets: []
};
let c_v24_bind = topo.compile_topology(cfg_v24_bind, {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	existing_wans: mock_existing_wans,
	netdevs: { pon0: { mac: '1c:e5:04:06:55:e8', master: '' }, 'pon0.3961': { mac: '1c:e5:04:06:55:e8', master: '' }, lan4: { mac: '1c:e5:04:06:55:e9', master: '' } }
});
assert_true('v24_bind_compile_ok', c_v24_bind.ok);
assert_eq('v24_bind_zero_uci_devices', length(c_v24_bind.plan.devices), 0);
assert_eq('v24_bind_zero_uci_ifaces', length(c_v24_bind.plan.interfaces), 0);
assert_eq('v24_bind_zero_wan_fw_adds', length(c_v24_bind.plan.wan_iface_names), 0);
assert_true('v24_bind_meta_is_existing', c_v24_bind.service_meta.wan.is_existing === true && c_v24_bind.service_meta.wan.iface == 'wan' && c_v24_bind.service_meta.wan.iface6 == 'wan_6');
assert_eq('v24_bind_meta_l3_dev', c_v24_bind.service_meta.wan.l3_device, 'pppoe-wan');
assert_eq('v24_bind_meta_vid', c_v24_bind.service_meta.wan.vid, 3961);
assert_true('v24_bind_protects_eth_port_from_br_lan', index(c_v24_bind.plan.lan_ports, 'lan4') < 0 && exists(c_v24_bind.plan.wan_uplink_port_owners, 'lan4'));
assert_true('v24_bind_warns_missing_fw_zone', length(filter(c_v24_bind.warnings, w => w.code == 'EXISTING_WAN_NOT_IN_FW_ZONE' && w.iface == 'wan_eth')) == 1);

let nft24 = nft.render_nft_ruleset(c_v24_bind, cfg_v24_bind, { wan: { status: 'online' }, wan_eth: { status: 'online' } }, { hot_reload: false });
assert_true('v24_nft_inbound_pins_existing_pppoe_wan', index(nft24, 'iifname "pppoe-wan" ct state new ct mark set') >= 0);
assert_true('v24_nft_inbound_pins_existing_lan4', index(nft24, 'iifname "lan4" ct state new ct mark set') >= 0);
let ipr24 = nft.build_ip_rules(c_v24_bind);
assert_eq('v24_ip_rules_two_existing_wans', length(ipr24), 2);
let sc24 = autopilot.build_scene_preset_plan({ preset: 'smart_agg', weights: { wan: 2, wan_eth: 1 }, p2p_accel: true }, cfg_v24_bind);
assert_true('v24_scene_preset_works_with_existing_wans', sc24.ok && length(sc24.pools) == 2);

/* 15.2 Same-VLAN coexistence: existing wan on pon0.3961 + 2nd managed PPPoE on pon0.3961 auto-stacks macvlan without duplicating VLAN device */
let cfg_v24_same_vlan = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, name: 'Native WAN', type: 'internet', mode: 'existing', bind_iface: 'wan' },
		{ id: 'wan2', enabled: true, name: 'Second Dial', type: 'internet', mode: 'pppoe', vid: '3961', username: 'u2', password: 'p2', macaddr: '02:11:22:33:44:55' }
	],
	port_binds: [], pools: [], rules: [], ipsets: []
};
let c_v24_sv = topo.compile_topology(cfg_v24_same_vlan, {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	existing_wans: mock_existing_wans,
	netdevs: { pon0: { mac: '1c:e5:04:06:55:e8', master: '' }, 'pon0.3961': { mac: '1c:e5:04:06:55:e8', master: '' } },
	has_kmod_macvlan: true,
	macvlan_hw_offload: true
});
assert_true('v24_same_vlan_coexist_ok', c_v24_sv.ok);
assert_true('v24_same_vlan_auto_macvlan', c_v24_sv.service_meta.wan2.uses_macvlan === true && c_v24_sv.service_meta.wan2.lower_dev == 'pon0.3961');
assert_eq('v24_same_vlan_skips_dup_vlan_dev', length(filter(c_v24_sv.plan.devices, d => d.type == '8021q')), 0);
assert_eq('v24_same_vlan_creates_macvlan_dev', length(filter(c_v24_sv.plan.devices, d => d.type == 'macvlan' && d.ifname == 'pon0.3961' && d.mode == 'vepa')), 1);

/* 15.3 Same-VLAN L2 bridge conflict with bound existing WAN is blocked with actionable error */
let cfg_v24_br_bad = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, name: 'Native WAN', type: 'internet', mode: 'existing', bind_iface: 'wan' },
		{ id: 'br1', enabled: true, name: 'Bridge 3961', type: 'internet', mode: 'bridge', vid: '3961' }
	],
	port_binds: [{ port: 'lan2', untagged: 'br1', tagged: [] }],
	pools: [], rules: [], ipsets: []
};
let c_v24_br_bad = topo.compile_topology(cfg_v24_br_bad, {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	existing_wans: mock_existing_wans,
	netdevs: { pon0: { mac: '1c:e5:04:06:55:e8', master: '' }, 'pon0.3961': { mac: '1c:e5:04:06:55:e8', master: '' } }
});
assert_true('v24_same_vlan_bridge_conflict_blocked', !c_v24_br_bad.ok && length(filter(c_v24_br_bad.errors, e => e.code == 'EXISTING_WAN_BRIDGE_CONFLICT')) == 1);

/* 15.4 Validation guards: missing/duplicate bind_iface & Mode-B replace_iface plan */
let c_v24_bad = topo.compile_topology({
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'w1', enabled: true, type: 'internet', mode: 'existing', bind_iface: 'wan' },
		{ id: 'w2', enabled: true, type: 'internet', mode: 'existing', bind_iface: 'wan' },
		{ id: 'w3', enabled: true, type: 'internet', mode: 'existing', bind_iface: 'nonexistent' }
	],
	port_binds: [], pools: [], rules: [], ipsets: []
}, { present_ports: ['lan1', 'lan2'], existing_wans: mock_existing_wans });
assert_true('v24_dup_bind_rejected', !c_v24_bad.ok && length(filter(c_v24_bad.errors, e => e.code == 'DUP_BIND_IFACE')) == 1);
assert_true('v24_missing_bind_rejected', length(filter(c_v24_bad.errors, e => e.code == 'MISSING_BIND_IFACE')) == 1);

let c_v24_imp = topo.compile_topology({
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'wan', enabled: true, type: 'internet', mode: 'pppoe', vid: '3961', username: 'u1', password: 'p1', replace_iface: 'wan' },
		{ id: 'br1', enabled: true, type: 'internet', mode: 'bridge', vid: '3961' }
	],
	port_binds: [{ port: 'lan2', untagged: 'br1', tagged: [] }],
	pools: [], rules: [], ipsets: []
}, { present_ports: ['lan1', 'lan2', 'lan3', 'lan4'], existing_wans: mock_existing_wans });
assert_true('v24_mode_b_import_replace_iface_ok', c_v24_imp.ok && length(c_v24_imp.plan.replace_ifaces) == 1 && c_v24_imp.plan.replace_ifaces[0] == 'wan');

/* 15.5 discover_existing_wans editable guard & password non-leakage (ONU Internet consolidation) */
let mock_uci = {
	load: function(pkg) { return true; },
	foreach: function(pkg, stype, cb) {
		if (pkg == 'firewall' && stype == 'zone') {
			cb({ '.name': 'cfg02', name: 'wan', network: ['wan', 'wan_static', 'wan_cidr', 'wan_legacy', 'wan_imp'] });
		} else if (pkg == 'network' && stype == 'interface') {
			cb({ '.name': 'wan', proto: 'pppoe', device: 'pon0.3961', username: 'user1', password: 'secret_pw', mtu: '1492', ipv6: 'auto' });
			cb({ '.name': 'wan_static', proto: 'static', device: 'lan4', ipaddr: '192.168.100.2', netmask: '255.255.255.0', gateway: '192.168.100.1' });
			cb({ '.name': 'wan_cidr', proto: 'static', device: 'lan3', ipaddr: '10.0.0.2/24' });
			cb({ '.name': 'wan_legacy', proto: 'dhcp', ifname: 'eth0' });
			cb({ '.name': 'wan_imp', proto: 'pppoe', device: 'pon0.41', username: 'user2', password: 'secret2', disabled: '1' });
		}
	}
};
let disc_cfg = {
	services: [
		{ id: 'svc_bind', mode: 'existing', bind_iface: 'wan' },
		{ id: 'svc_imp', mode: 'pppoe', replace_iface: 'wan_imp' }
	]
};
let disc = topo.discover_existing_wans(mock_uci, {}, disc_cfg);
assert_true('v24_disc_bound_pppoe_editable', disc.by_iface.wan && disc.by_iface.wan.editable === true && disc.by_iface.wan.ipv6_cfg == 'auto');
assert_true('v24_disc_no_password_leak', disc.by_iface.wan && !exists(disc.by_iface.wan, 'password'));
assert_true('v24_disc_static_editable_with_cfg', disc.by_iface.wan_static && disc.by_iface.wan_static.editable === true && disc.by_iface.wan_static.ipaddr_cfg == '192.168.100.2' && disc.by_iface.wan_static.netmask_cfg == '255.255.255.0' && disc.by_iface.wan_static.gateway_cfg == '192.168.100.1');
assert_true('v24_disc_cidr_not_editable', disc.by_iface.wan_cidr && disc.by_iface.wan_cidr.editable === false);
assert_true('v24_disc_legacy_ifname_not_editable', disc.by_iface.wan_legacy && disc.by_iface.wan_legacy.editable === false);
assert_true('v24_disc_mode_b_imported_not_editable', disc.by_iface.wan_imp && disc.by_iface.wan_imp.editable === false);

/* ===== 16. Pure L2 Bridge Firewall Flowtable Binding & HW Offload Detection ===== */
/* 16.1 Pure bridge (n_rt == 0) must add mwan_bri_* to wan_iface_names so fw4 binds pon0 + lanX into HW flowtable */
let cfg_pure_br = {
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: true, allow_lan_lockout: false, default_pool: '' },
	services: [
		{ id: 'br_inet', enabled: true, name: 'PON Bridge 41', type: 'internet', mode: 'bridge', vid: '41', isolate: true },
		{ id: 'br_raw', enabled: true, name: 'PON Raw Bridge', type: 'internet', mode: 'bridge', vid: '', isolate: true }
	],
	port_binds: [
		{ port: 'lan1', untagged: 'br_inet', tagged: [] },
		{ port: 'lan2', untagged: 'br_raw', tagged: [] },
		{ port: 'lan3', untagged: 'lan', tagged: [] },
		{ port: 'lan4', untagged: 'lan', tagged: [] }
	],
	pools: [], rules: [], ipsets: []
};
let res_pure_br = topo.compile_topology(cfg_pure_br, base_env);
assert_true('pure_br_ok', res_pure_br.ok);
assert_true('pure_br_vid41_in_wan_zone', index(res_pure_br.plan.wan_iface_names, 'mwan_bri_41') >= 0);
assert_true('pure_br_untagged_in_wan_zone', index(res_pure_br.plan.wan_iface_names, 'mwan_bri_untagged') >= 0);
assert_eq('pure_br_meta_bridge_iface', res_pure_br.service_meta.br_inet.bridge_iface, 'mwan_bri_41');
assert_eq('pure_br_meta_accel_expected', res_pure_br.service_meta.br_inet.accel_expected, 'hw_bridge');
/* Mixed IPTV pure bridge (n_rt == 0 in VID 43) also binds mwan_bri_43 to wan zone */
assert_true('mixed_iptv_bri_in_wan_zone', index(res_mixed.plan.wan_iface_names, 'mwan_bri_43') >= 0);

/* 16.2 Warnings when manage_firewall is off or native wan shares bridge uplink */
let cfg_br_nofw = {
	...cfg_pure_br,
	global: { enabled: true, uplink_dev: 'pon0', manage_firewall: false, allow_lan_lockout: false, default_pool: '' }
};
let res_br_nofw = topo.compile_topology(cfg_br_nofw, {
	...base_env,
	existing_wans: {
		wan: { iface: 'wan', proto: 'dhcp', device: 'pon0', disabled: false, bound_mode: '' }
	}
});
assert_true('pure_br_warns_unmanaged_fw', has_code(res_br_nofw.warnings, 'BRIDGE_FW_ZONE_UNMANAGED'));
assert_true('pure_br_warns_native_wan_conflict', has_code(res_br_nofw.warnings, 'NATIVE_WAN_SHARES_BRIDGE_UPLINK'));

/* 16.3 detect_bridge_hw_offload runtime checks */
let br_meta = { phys_uplink: 'pon0', uplink_dev: 'pon0.41', members: ['lan1', 'lan2.41'] };
let fe_ok = {
	state_raw: 'available=1 enabled=1 prepared=1 pon_attached=1 bindings=4 error=0 flows=2 bridge_flows=2',
	flowtables: { available: true, hw_offload: true, devices: ['lan1', 'lan2', 'lan3', 'pon0'] }
};
let br_det_ok = hw.detect_bridge_hw_offload(fe_ok, br_meta);
assert_true('br_hw_det_ok', br_det_ok.supported && br_det_ok.reason == 'flowtable_bound' && length(br_det_ok.missing_ports) == 0);

let fe_miss_lan1 = {
	state_raw: 'available=1 enabled=1 prepared=1 pon_attached=1 bindings=2 error=0 flows=0 bridge_flows=0',
	flowtables: { available: true, hw_offload: true, devices: ['lan3', 'lan4', 'pon0'] }
};
let br_det_miss = hw.detect_bridge_hw_offload(fe_miss_lan1, br_meta);
assert_true('br_hw_det_miss_ports', !br_det_miss.supported && br_det_miss.reason == 'ports_not_in_flowtable' && index(br_det_miss.missing_ports, 'lan1') >= 0 && index(br_det_miss.missing_ports, 'lan2') >= 0);

let fe_no_ft = {
	state_raw: 'available=1 enabled=1 prepared=1 pon_attached=1 bindings=0 error=0 flows=0 bridge_flows=0',
	flowtables: { available: true, hw_offload: false, devices: [] }
};
let br_det_noft = hw.detect_bridge_hw_offload(fe_no_ft, br_meta);
assert_true('br_hw_det_no_ft', !br_det_noft.supported && br_det_noft.reason == 'hw_flowtable_inactive');

let fe_br_fb = {
	state_raw: 'engine=airoha_ppe enabled=1 bindings=4 bridge_bindings=3 acnt_g1=31 updmem_dyn=1/10',
	flowtables: { available: true, hw_offload: true, devices: ['lan1', 'lan2', 'lan3', 'lan4'] },
	bridge_flowtables: { available: true, hw_offload: true, devices: ['pon0', 'lan1', 'lan2'] }
};
let br_det_fb = hw.detect_bridge_hw_offload(fe_br_fb, br_meta);
assert_true('br_hw_det_an7581_fb', br_det_fb.supported && br_det_fb.reason == 'bridge_flowtable_bound');

/* AN7581 native hardware parsers: QDMA ACNT_G1, PPE bind, FE mac_range/UPDMEM, airoha-soc-ctl xpon, parent-OUI macvlan */
let acnt_sample =
	'caps g0=63 g1=31 g2=127 status=0\n' +
	'qdma0 cfg=0x80000000 ready=1 g0=63 g1=31 g2=127\n' +
	'qdma=0 grp=1 idx=0 packets=100 bytes=120000\n' +
	'qdma=1 grp=1 idx=0 packets=200 bytes=280000\n' +
	'qdma=0 grp=1 idx=15 packets=500 bytes=700000\n' +
	'qdma=1 grp=1 idx=1 packets=50 bytes=64000\n' +
	'qdma=0 grp=1 idx=16 packets=80 bytes=96000\n';
let acnt_p = hw.parse_ppe_acnt(acnt_sample);
assert_true('an7581_acnt_avail', acnt_p.available && acnt_p.caps.g1 == 31 && acnt_p.active_g1_slots == 4);
assert_eq('an7581_acnt_w1_tx', acnt_p.wan_by_id['1'].tx_bytes, 400000);
assert_eq('an7581_acnt_w1_rx', acnt_p.wan_by_id['1'].rx_bytes, 700000);
assert_eq('an7581_acnt_w2_tx', acnt_p.wan_by_id['2'].tx_bytes, 64000);
assert_eq('an7581_acnt_w2_rx', acnt_p.wan_by_id['2'].rx_bytes, 96000);

let mrange_sample =
	'wan oui=aabbcc lmin=112230 lmax=112232\n' +
	'lan oui=112233 lmin=445560 lmax=445563\n' +
	'updmem slot=5 mac=aa:bb:cc:11:22:31\n' +
	'updmem slot=6 mac=aa:bb:cc:11:22:32\n' +
	'updmem_dyn=2/10\n';
let mr_p = hw.parse_ppe_mac_range(mrange_sample);
assert_true('an7581_mrange_avail', mr_p.available && mr_p.wan.oui == 'aabbcc' && mr_p.wan.lmax == '112232' && mr_p.updmem_dyn == 2 && length(mr_p.updmem_slots) == 2);

let ppe_bind_sample =
	'00123 BND IPv4 HNAPT orig=192.168.1.2:1234->1.1.1.1:443\n' +
	'00456 BND IPv6 5T orig=2408::1:5000->2400::2:443\n' +
	'00789 BND L2B eth=aa:bb:cc:dd:ee:ff\n' +
	'00999 UNB IPv4 5T orig=192.168.1.3:1->1.1.1.1:80\n';
let bind_p = hw.parse_fe_flows(ppe_bind_sample);
assert_true('an7581_ppe_bind_counts', bind_p.available && bind_p.total == 3 && bind_p.ipv4 == 1 && bind_p.ipv6 == 1 && bind_p.bridge == 1);

let xpon_p = hw.parse_pon_status('{"mode":2,"line_state":1,"ploam_state":5,"netdev":"pon0","supported_modes":[0,2,3,5,6]}');
assert_true('an7581_xpon_status', xpon_p && xpon_p.mode == 'XG-PON' && xpon_p.omci_link_up === true && xpon_p.activation == 'O5');

let oui_mac = topo.derive_parent_oui_mac('aa:bb:cc:11:22:30', { 'aa:bb:cc:11:22:31': 'w1' });
assert_eq('an7581_parent_oui_mac', oui_mac, 'aa:bb:cc:11:22:32');

let cfg_oui = {
	global: { enabled: true, uplink_dev: 'pon0' },
	services: [
		{ id: 'w1', enabled: true, type: 'internet', mode: 'pppoe', vid: '41' },
		{ id: 'w2', enabled: true, type: 'internet', mode: 'pppoe', vid: '41', macaddr: 'de:ad:be:00:00:02' }
	],
	port_binds: [], pools: [], rules: [], ipsets: []
};
let c_oui = topo.compile_topology(cfg_oui, {
	present_ports: ['lan1', 'lan2', 'lan3', 'lan4'],
	macvlan_hw_offload: true,
	netdevs: { pon0: { mac: 'aa:bb:cc:11:22:30', master: '' } }
});
let mv_w1 = filter(c_oui.plan.devices, d => d.name == 'mv_w1')[0];
assert_eq('an7581_mv_auto_oui', mv_w1 ? mv_w1.macaddr : '', 'aa:bb:cc:11:22:31');
assert_true('an7581_mv_oui_mismatch_warn', length(filter(c_oui.warnings, w => w.code == 'AN7581_MACVLAN_OUI_MISMATCH')) == 1);

/* OpenWrt default dnsmasq (no-nftset) vs dnsmasq-full (nftset) detection & safe degrade */
assert_true('dm_nftset_full', catalog.parse_dnsmasq_nftset_support('Dnsmasq version 2.91\nCompile time options: IPv6 GNU-getopt UBus DHCP no-ipset nftset auth DNSSEC\n'));
assert_true('dm_nftset_basic', !catalog.parse_dnsmasq_nftset_support('Dnsmasq version 2.91\nCompile time options: IPv6 GNU-getopt UBus DHCP no-ipset no-nftset no-auth\n'));
assert_true('dm_nftset_empty', !catalog.parse_dnsmasq_nftset_support(''));
let dm_no_nftset = catalog.render_dnsmasq_nftset_conf(c_v21, cfg_v21, fallback_cat, sd_online, { wan1: { status: 'online' }, wan2: { status: 'online' } }, null, { nftset_supported: false });
assert_true('dm_no_nftset_skipped', dm_no_nftset.nftset_skipped === true && dm_no_nftset.nftset_lines == 0 && index(dm_no_nftset.conf, 'nftset=') < 0);
assert_true('dm_no_nftset_keeps_split_dns', dm_no_nftset.server_lines > 0 && dm_no_nftset.has_entries === true && index(dm_no_nftset.conf, 'server=/') >= 0);
assert_true('dm_no_nftset_warning', length(dm_no_nftset.warning) > 0 && index(dm_no_nftset.warning, 'dnsmasq-full') >= 0);

print(sprintf('test_multiwan.uc: %d passed, %d failed\n', passed, failed));
exit(failed == 0 ? 0 : 1);
