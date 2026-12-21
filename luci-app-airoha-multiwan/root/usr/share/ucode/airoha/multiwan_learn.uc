// SPDX-License-Identifier: GPL-2.0-or-later
// 4-Layer Autonomous Self-Learning Engine for AN7581 Multi-WAN v2.2:
//   L1: Incremental DPI audit_log backfill + Shared CDN IP collision guard + safe /24 promotion
//   L2: P2P Swarm & Elephant Burst auto-aggregation (excluding finance/banking whitelist)
//   L3: Low-budget hot-/24 RTT WAN affinity learning & 1D-TCN deadband weight controller
//   L4: White-box discovery & human-in-the-loop override snapshot
'use strict';

import { access, open } from 'fs';
import * as topo from 'airoha.multiwan_topo';
import * as nft from 'airoha.multiwan_nft';
import * as catalog_mod from 'airoha.multiwan_catalog';

export const DPI_AUDIT_LOG           = '/proc/airoha_dpi/audit_log';
export const DPI_FLOWS_PROC          = '/proc/airoha_dpi/flows';
export const LEARN_STATE_PATH        = '/var/run/airoha-multiwan/learn_state.json';
export const TCN_BIN                 = '/usr/sbin/airoha-mwan-tcn';
export const TCN_STATE_PATH          = '/var/run/airoha-multiwan/tcn_state.bin';

export const SHARED_CDN_WINDOW_SEC   = 1800;
export const SHARED_CDN_TTL_SEC      = 60;
export const SLASH24_WINDOW_SEC      = 600;
export const SLASH24_PROMOTE_MIN     = 3;
export const SLASH24_TTL_SEC         = 21600;
export const P2P_EP_TTL_SEC          = 300;
export const AFFINITY_TTL_SEC        = 86400;
export const AFFINITY_MIN_ADV_MS     = 15.0;
export const AFFINITY_CONFIRM_NEED   = 2;
export const AFFINITY_BUDGET_PER_MIN = 3;
export const ELEPHANT_MIN_FLOWS      = 4;
export const ELEPHANT_MIN_BYTES      = 2097152; /* 2 MiB */

const TWO_PART_TLDS = {
	'com.cn': true, 'net.cn': true, 'org.cn': true, 'gov.cn': true, 'edu.cn': true,
	'ac.cn': true, 'co.jp': true, 'co.uk': true, 'org.uk': true, 'com.hk': true,
	'com.tw': true, 'com.au': true, 'co.kr': true, 'com.sg': true, 'com.br': true
};

export function extract_root_domain(host) {
	let d = catalog_mod.valid_domain(host);
	if (!d)
		return '';
	let parts = split(d, '.');
	let n = length(parts);
	if (n <= 2)
		return d;
	let last2 = parts[n - 2] + '.' + parts[n - 1];
	if (exists(TWO_PART_TLDS, last2) && n >= 3)
		return parts[n - 3] + '.' + last2;
	return last2;
}

function parse_ipv4_octets(ip) {
	if (type(ip) != 'string' || length(ip) < 7 || length(ip) > 15)
		return null;
	let p = split(ip, '.');
	if (length(p) != 4)
		return null;
	let out = [];
	for (let i = 0; i < 4; i++) {
		let s = p[i];
		let sl = length(s);
		if (sl == 0 || sl > 3)
			return null;
		let v = 0;
		for (let j = 0; j < sl; j++) {
			let ch = ord(s, j);
			if (ch < 48 || ch > 57)
				return null;
			v = v * 10 + (ch - 48);
		}
		if (v > 255)
			return null;
		push(out, v);
	}
	return out;
}

export function ipv4_slash24(ip) {
	let o = parse_ipv4_octets(trim('' + (ip ?? '')));
	if (!o)
		return null;
	return sprintf('%d.%d.%d.0/24', o[0], o[1], o[2]);
}

export function is_private_or_bypass_v4(ip) {
	let o = parse_ipv4_octets(trim('' + (ip ?? '')));
	if (!o)
		return true;
	let a = o[0], b = o[1];
	if (a == 0 || a == 10 || a == 127 || a >= 224)
		return true;
	if (a == 100 && b >= 64 && b <= 127)
		return true;
	if (a == 169 && b == 254)
		return true;
	if (a == 172 && b >= 16 && b <= 31)
		return true;
	if (a == 192 && b == 168)
		return true;
	if (a == 198 && (b == 18 || b == 19))
		return true;
	return false;
}

export function is_lan_private_v4(ip) {
	let o = parse_ipv4_octets(trim('' + (ip ?? '')));
	if (!o)
		return false;
	let a = o[0], b = o[1];
	return a == 10 ||
		(a == 172 && b >= 16 && b <= 31) ||
		(a == 192 && b == 168) ||
		(a == 100 && b >= 64 && b <= 127);
}

export function is_lan_private_v6(ip) {
	let v = topo.valid_ipv6(ip);
	if (!v)
		return false;
	let pfx = lc(substr(v, 0, 2));
	return pfx == 'fc' || pfx == 'fd' || lc(substr(v, 0, 4)) == 'fe80';
}

export function is_private_or_bypass_v6(ip) {
	let v = topo.valid_ipv6(ip);
	if (!v)
		return true;
	if (v == '::1' || v == '::')
		return true;
	let p2 = lc(substr(v, 0, 2));
	return p2 == 'fc' || p2 == 'fd' || p2 == 'ff' || lc(substr(v, 0, 4)) == 'fe80';
}

export function make_learn_memory() {
	return {
		last_seq: 0,
		ip_hosts: {},        /* dst_ip -> { root_dom -> { ts, rids: { rid: true } } } */
		slash24_hosts: {},   /* p24 -> { root_dom -> { ts, rids: { rid: true } } } */
		shared_cdn_ips: {},  /* dst_ip -> { ip, slash24, hosts: [...], rules: [...], ts } */
		slash24_hits: {},    /* rid -> { p24 -> { dst_ip -> ts } } */
		promoted_24: {},     /* "rid|p24" -> { rule_id, slash24, count, ts, expires } */
		p2p_learned: {},     /* "fam|ip|port" -> { family, ip, port, kind, ts, expires } */
		affinity_cand: {},   /* p24 -> { svc, streak, best_ms, second_ms, ts } */
		affinity_active: {}, /* p24 -> { svc, best_ms, second_ms, ts, expires } */
		probe_budget: [],    /* timestamps of probes in last 60s */
		ledger: {},          /* key -> white-box learned record */
		recent_events: []    /* ring of last 120 DPI events for discovery */
	};
}

function build_ignore_map(raw_cfg) {
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let out = { domains: [], ips: {} };
	for (let raw in topo.as_list(g.learn_ignore)) {
		let s = lc(trim('' + (raw ?? '')));
		if (s == '')
			continue;
		if (topo.valid_ipv4_cidr(s) || topo.valid_ipv6_cidr(s))
			out.ips[s] = true;
		else {
			let vd = catalog_mod.valid_domain(s);
			if (vd)
				push(out.domains, vd);
		}
	}
	return out;
}

export function is_ignored(ig, host, ip, p24) {
	if (!ig)
		return false;
	if (ip && exists(ig.ips, lc(ip)))
		return true;
	if (p24 && exists(ig.ips, lc(p24)))
		return true;
	if (host && host != '') {
		for (let d in (ig.domains || [])) {
			if (catalog_mod.domain_matches(host, d))
				return true;
		}
	}
	return false;
}

function parse_audit_line(raw_line) {
	let line = trim(raw_line);
	if (line == '')
		return null;
	let cols = split(line, '\t');
	if (length(cols) < 16)
		return null;
	let seq = int(cols[0] || 0);
	let app_raw = trim(cols[12] || '');
	let app_id = (app_raw == '' || app_raw == '-') ? '' : replace(app_raw, /^cat_/, '');
	let app_name = trim(cols[13] || '');
	if (app_name == '-')
		app_name = '';
	let host = trim(cols[14] || '');
	if (host == '-')
		host = '';

	return {
		seq: seq,
		ts: int(cols[1] || 0),
		family: int(cols[2] || 4),
		proto: int(cols[3] || 6),
		src_ip: trim(cols[4] || ''),
		sport: int(cols[5] || 0),
		dst_ip: trim(cols[6] || ''),
		dport: int(cols[7] || 0),
		mac: lc(trim(cols[8] || '')),
		cos: int(cols[9] || -1),
		source: trim(cols[10] || ''),
		audit_grp: int(cols[11] || 0),
		app_id: app_id,
		app_name: replace(app_name, /_/g, ' '),
		host: lc(host),
		bytes: int(cols[15] || 0)
	};
}

/**
 * Incrementally parse /proc/airoha_dpi/audit_log (newest first, descending seq).
 * Streams lines with index() and stops immediately once seq <= last_seq or max_events reached.
 */
export function parse_audit_log_delta(raw, last_seq, max_events) {
	let lim = max_events || 512;
	let lseq = int(last_seq || 0);
	let max_seen = lseq;
	let evs = [];
	if (!raw || raw == '')
		return { max_seq: lseq, events: evs };

	let pos = 0;
	let total = length(raw);
	while (pos < total) {
		let nl = index(raw, '\n', pos);
		let raw_line = (nl >= 0) ? substr(raw, pos, nl - pos) : substr(raw, pos);
		pos = (nl >= 0) ? (nl + 1) : total;

		let ev = parse_audit_line(raw_line);
		if (!ev)
			continue;
		if (ev.seq <= lseq)
			break;
		if (ev.seq > max_seen)
			max_seen = ev.seq;
		push(evs, ev);
		if (length(evs) >= lim)
			break;
	}

	/* Reverse into chronological (oldest -> newest) order for deterministic state updates. */
	let chrono = [];
	for (let i = length(evs) - 1; i >= 0; i--)
		push(chrono, evs[i]);

	return { max_seq: max_seen, events: chrono };
}

/**
 * Zero-bloat line-streaming reader for /proc/airoha_dpi/audit_log.
 * Reads ONLY the newest lines until seq <= last_seq or max_events is satisfied,
 * avoiding 600KB+ whole-file allocations on every RPC/daemon tick.
 */
export function read_audit_log_delta_file(path, last_seq, max_events) {
	let p = path || DPI_AUDIT_LOG;
	let lim = max_events || 512;
	let lseq = int(last_seq || 0);
	let max_seen = lseq;
	let evs = [];
	if (!p || !access(p, 'r'))
		return { max_seq: lseq, events: evs };

	let fh = open(p, 'r');
	if (!fh)
		return { max_seq: lseq, events: evs };

	while (true) {
		let raw_line = fh.read('line');
		if (raw_line == null || raw_line == '')
			break;
		let ev = parse_audit_line(raw_line);
		if (!ev)
			continue;
		if (ev.seq <= lseq)
			break;
		if (ev.seq > max_seen)
			max_seen = ev.seq;
		push(evs, ev);
		if (length(evs) >= lim)
			break;
	}
	fh.close();

	let chrono = [];
	for (let i = length(evs) - 1; i >= 0; i--)
		push(chrono, evs[i]);

	return { max_seq: max_seen, events: chrono };
}

/**
 * Parse /proc/airoha_dpi/flows (16 tab-separated columns).
 */
export function parse_dpi_flows(raw, max_flows) {
	let lim = max_flows || 512;
	let out = [];
	if (!raw || raw == '')
		return out;

	for (let raw_line in split(raw, '\n')) {
		let line = trim(raw_line);
		if (line == '')
			continue;
		let cols = split(line, '\t');
		if (length(cols) < 16)
			continue;
		let app_raw = trim(cols[8] || '');
		let app_id = (app_raw == '' || app_raw == '-') ? '' : replace(app_raw, /^cat_/, '');
		let app_name = trim(cols[9] || '');
		if (app_name == '-')
			app_name = '';
		let host = trim(cols[10] || '');
		if (host == '-')
			host = '';

		push(out, {
			family: int(cols[0] || 4),
			proto: int(cols[1] || 6),
			src_ip: trim(cols[2] || ''),
			sport: int(cols[3] || 0),
			dst_ip: trim(cols[4] || ''),
			dport: int(cols[5] || 0),
			cos: int(cols[6] || -1),
			source: trim(cols[7] || ''),
			app_id: app_id,
			app_name: replace(app_name, /_/g, ' '),
			host: lc(host),
			pkts: int(cols[11] || 0),
			bytes: int(cols[12] || 0),
			flags: trim(cols[14] || ''),
			age: int(cols[15] || 0)
		});
		if (length(out) >= lim)
			break;
	}
	return out;
}

function build_rule_index(raw_cfg, catalog) {
	let rules = [];
	let finance_apps = {};
	let finance_doms = [];
	if (catalog && catalog.apps_by_cat && catalog.apps_by_cat.finance) {
		for (let fa in catalog.apps_by_cat.finance) {
			finance_apps[fa.id] = true;
			for (let fd in (fa.domains || []))
				push(finance_doms, fd);
		}
	}

	for (let r in (raw_cfg.rules || [])) {
		if (!topo.is_truthy(r.enabled ?? '1'))
			continue;
		let rid = topo.valid_id(r.id);
		if (!rid)
			continue;
		let rm = catalog_mod.resolve_rule_app_matches(r, catalog);
		if (!rm.has_domains && length(rm.matched_app_ids) == 0)
			continue;
		let app_set = {};
		for (let aid in rm.matched_app_ids)
			app_set[aid] = true;
		push(rules, {
			id: rid,
			name: r.name || rid,
			family: r.family || 'ipv4',
			target: trim('' + (r.target ?? '')),
			strict_reject: (r.on_offline || 'fallback') == 'reject',
			dom_timeout: topo.clamp_int(r.dom_timeout, 60, 86400, 1800),
			app_set: app_set,
			domains: rm.domains,
			has_domains: rm.has_domains
		});
	}

	return {
		rules: rules,
		finance_apps: finance_apps,
		finance_doms: finance_doms
	};
}

function match_event_rules(ridx, app_id, host, fam) {
	let hits = [];
	for (let ri in ridx.rules) {
		if (ri.family == 'ipv4' && fam != 4)
			continue;
		if (ri.family == 'ipv6' && fam != 6)
			continue;
		if (!ri.has_domains)
			continue;
		let matched = false;
		if (app_id != '' && exists(ri.app_set, app_id))
			matched = true;
		if (!matched && host != '') {
			for (let d in ri.domains) {
				if (catalog_mod.domain_matches(host, d)) {
					matched = true;
					break;
				}
			}
		}
		if (matched)
			push(hits, ri);
	}
	return hits;
}

function is_finance_flow(ridx, f) {
	if (f.app_id != '' && exists(ridx.finance_apps, f.app_id))
		return true;
	if (f.host != '') {
		for (let d in ridx.finance_doms) {
			if (catalog_mod.domain_matches(f.host, d))
				return true;
		}
	}
	return false;
}

function prune_old_map(obj, now, max_age) {
	for (let k in keys(obj)) {
		if (now - (obj[k].ts || 0) > max_age)
			delete obj[k];
	}
}

function same_rule_set(a, b) {
	let ka = sort(keys(a || {}));
	let kb = sort(keys(b || {}));
	if (length(ka) != length(kb))
		return false;
	for (let i = 0; i < length(ka); i++) {
		if (ka[i] != kb[i])
			return false;
	}
	return true;
}

/**
 * Pure L1 + L2 Self-Learning Step:
 * - Processes new DPI audit_log events & active flows
 * - Detects Shared CDN IP collisions (bans /24 promotion, shrinks TTL -> 60s, protects strict-reject)
 * - Emits atomic nft batch lines (`nft_cmds`) without touching the kernel directly
 */
export function evaluate_dpi_learning(mem, events, flows, compiled, raw_cfg, catalog, opts) {
	let o = opts || {};
	let now = o.now || time();
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let learn_en = topo.is_truthy(g.learn_enabled ?? '1');
	let learn_dpi = learn_en && topo.is_truthy(g.learn_dpi_backfill ?? '1');
	let learn_24 = learn_dpi && topo.is_truthy(g.learn_slash24_promote ?? '1');
	let learn_p2p = learn_en && topo.is_truthy(g.p2p_accel_enabled ?? '0');
	let learn_ele = learn_p2p && topo.is_truthy(g.learn_elephant_p2p ?? '1');

	let nft_cmds = [];
	let cmd_seen = {};
	function add_nft_cmd(line) {
		if (!exists(cmd_seen, line)) {
			cmd_seen[line] = true;
			push(nft_cmds, line);
		}
	}

	let ig = build_ignore_map(raw_cfg);
	let ridx = build_rule_index(raw_cfg, catalog);

	/* Prune expired state entries cleanly */
	prune_old_map(mem.shared_cdn_ips, now, SHARED_CDN_WINDOW_SEC);
	for (let k in keys(mem.promoted_24)) {
		if (now >= (mem.promoted_24[k].expires || 0))
			delete mem.promoted_24[k];
	}
	for (let k in keys(mem.p2p_learned)) {
		if (now >= (mem.p2p_learned[k].expires || 0))
			delete mem.p2p_learned[k];
	}
	for (let k in keys(mem.ledger)) {
		if (now >= (mem.ledger[k].expires || 0))
			delete mem.ledger[k];
	}

	/* Track recent events for L4 White-Box Discovery */
	for (let ev in (events || [])) {
		push(mem.recent_events, ev);
		if (length(mem.recent_events) > 120)
			shift(mem.recent_events);
	}

	/* ---- L1: DPI Incremental Backfill + Shared CDN Collision Guard + Safe /24 Promotion ---- */
	if (learn_dpi) {
		for (let ev in (events || [])) {
			if (ev.family != 4 && ev.family != 6)
				continue;
			let dst = ev.dst_ip || '';
			if (ev.family == 4 && is_private_or_bypass_v4(dst))
				continue;
			if (ev.family == 6 && is_private_or_bypass_v6(dst))
				continue;

			let p24 = (ev.family == 4) ? ipv4_slash24(dst) : null;
			if (is_ignored(ig, ev.host, dst, p24))
				continue;

			let hits = match_event_rules(ridx, ev.app_id, ev.host, ev.family);
			let hit_map = {};
			for (let h in hits)
				hit_map[h.id] = true;

			let root = ev.host != '' ? extract_root_domain(ev.host) : '';
			if (root != '') {
				/* Record (dst_ip -> root_domain) observation for Shared CDN collision detection */
				if (!exists(mem.ip_hosts, dst))
					mem.ip_hosts[dst] = {};
				mem.ip_hosts[dst][root] = { ts: now, rids: hit_map };

				/* Prune stale roots on this IP */
				let active_roots = [];
				let all_rids_map = {};
				let first_rids = null;
				let rule_divergence = false;
				for (let rk in keys(mem.ip_hosts[dst])) {
					let rec = mem.ip_hosts[dst][rk];
					if (now - (rec.ts || 0) > SHARED_CDN_WINDOW_SEC) {
						delete mem.ip_hosts[dst][rk];
						continue;
					}
					push(active_roots, rk);
					for (let rid in keys(rec.rids || {}))
						all_rids_map[rid] = true;
					if (first_rids == null)
						first_rids = rec.rids || {};
					else if (!same_rule_set(first_rids, rec.rids || {}))
						rule_divergence = true;
				}
				sort(active_roots);

				/* Also track root domains seen inside this /24 for safe /24 promotion check */
				if (p24) {
					if (!exists(mem.slash24_hosts, p24))
						mem.slash24_hosts[p24] = {};
					mem.slash24_hosts[p24][root] = { ts: now, rids: hit_map };
				}

				/* Shared CDN IP detected: >= 2 distinct root domains on same dst_ip with divergent rule match! */
				if (length(active_roots) >= 2 && rule_divergence) {
					mem.shared_cdn_ips[dst] = {
						ip: dst,
						slash24: p24 || '',
						hosts: active_roots,
						rules: sort(keys(all_rids_map)),
						ts: now
					};
					/* Retract any previously promoted /24 containing this Shared CDN IP immediately! */
					if (p24) {
						for (let pk in keys(mem.promoted_24)) {
							let pr = mem.promoted_24[pk];
							if (pr.slash24 == p24) {
								add_nft_cmd(sprintf('delete element inet %s mwan_dom24_%s_v4 { %s }',
									nft.NFT_TABLE_NAME, pr.rule_id, p24));
								delete mem.promoted_24[pk];
								delete mem.ledger['s24:' + pk];
							}
						}
					}
				}
			}

			let is_shared_cdn = exists(mem.shared_cdn_ips, dst);
			for (let ri in hits) {
				/* Guard 1: Protect on_offline='reject' rules from ever blocking innocent bystander domains on Shared CDN */
				if (is_shared_cdn && ri.strict_reject)
					continue;

				/* Guard 2: Shrink TTL to 60s on Shared CDN IPs vs full dom_timeout on dedicated IPs */
				let eff_ttl = is_shared_cdn ? SHARED_CDN_TTL_SEC : ri.dom_timeout;
				let set_name = sprintf('mwan_dom_%s_%s', ri.id, ev.family == 6 ? 'v6' : 'v4');
				add_nft_cmd(sprintf('add element inet %s %s { %s timeout %ds }',
					nft.NFT_TABLE_NAME, set_name, dst, eff_ttl));

				let lkey = sprintf('dpi:%s:%s', ri.id, dst);
				mem.ledger[lkey] = {
					kind: is_shared_cdn ? 'shared_cdn_ip' : 'dpi_ip',
					rule_id: ri.id,
					target: ri.target,
					key: dst,
					host: ev.host || ev.app_name || ri.name,
					reason: is_shared_cdn
						? sprintf('Shared CDN IP (%s) — TTL shrunk to %ds, /24 ban', join(', ', mem.shared_cdn_ips[dst].hosts), eff_ttl)
						: sprintf('DPI %s (%s)', ev.source || 'sni', ev.host || ev.app_name || ri.id),
					ttl: eff_ttl,
					ts: now,
					expires: now + eff_ttl
				};

				/* Guard 3: Safe /24 promotion ONLY for non-Shared-CDN IPv4 subnets with >=3 distinct nodes & zero bystander roots */
				if (learn_24 && ev.family == 4 && p24 && !is_shared_cdn && !ri.strict_reject) {
					let p24_contaminated = false;
					for (let sip in keys(mem.shared_cdn_ips)) {
						if (mem.shared_cdn_ips[sip].slash24 == p24) {
							p24_contaminated = true;
							break;
						}
					}
					if (!p24_contaminated && mem.slash24_hosts[p24]) {
						for (let rk in keys(mem.slash24_hosts[p24])) {
							let srec = mem.slash24_hosts[p24][rk];
							if (now - (srec.ts || 0) > SHARED_CDN_WINDOW_SEC) {
								delete mem.slash24_hosts[p24][rk];
								continue;
							}
							if (!srec.rids || !exists(srec.rids, ri.id)) {
								p24_contaminated = true;
								break;
							}
						}
					}

					if (!p24_contaminated) {
						if (!exists(mem.slash24_hits, ri.id))
							mem.slash24_hits[ri.id] = {};
						if (!exists(mem.slash24_hits[ri.id], p24))
							mem.slash24_hits[ri.id][p24] = {};
						mem.slash24_hits[ri.id][p24][dst] = now;

						let fresh_ips = 0;
						for (let dip in keys(mem.slash24_hits[ri.id][p24])) {
							if (now - mem.slash24_hits[ri.id][p24][dip] > SLASH24_WINDOW_SEC)
								delete mem.slash24_hits[ri.id][p24][dip];
							else
								fresh_ips++;
						}

						if (fresh_ips >= SLASH24_PROMOTE_MIN) {
							let pk = ri.id + '|' + p24;
							add_nft_cmd(sprintf('add element inet %s mwan_dom24_%s_v4 { %s timeout %ds }',
								nft.NFT_TABLE_NAME, ri.id, p24, SLASH24_TTL_SEC));
							mem.promoted_24[pk] = {
								rule_id: ri.id,
								slash24: p24,
								count: fresh_ips,
								ts: now,
								expires: now + SLASH24_TTL_SEC
							};
							mem.ledger['s24:' + pk] = {
								kind: 'slash24',
								rule_id: ri.id,
								target: ri.target,
								key: p24,
								host: ev.host || ev.app_name || ri.name,
								reason: sprintf('/24 auto-promoted (%d nodes in 10m)', fresh_ips),
								ttl: SLASH24_TTL_SEC,
								ts: now,
								expires: now + SLASH24_TTL_SEC
							};
						}
					}
				}
			}
		}
	}

	/* ---- L2: P2P Swarm & Elephant Burst Auto-Aggregation ---- */
	if (learn_p2p) {
		let p2p_pool = trim('' + (g.p2p_accel_pool || ''));

		function record_p2p_ep(fam, lan_ip, lan_port, kind, reason) {
			if (lan_port < 1024 || lan_port > 65535)
				return;
			if (is_ignored(ig, '', lan_ip, null))
				return;
			let set_name = (fam == 6) ? 'mwan_p2p_ep_v6' : 'mwan_p2p_ep_v4';
			add_nft_cmd(sprintf('add element inet %s %s { %s . %d timeout %ds }',
				nft.NFT_TABLE_NAME, set_name, lan_ip, lan_port, P2P_EP_TTL_SEC));
			let epk = sprintf('%d|%s|%d', fam, lan_ip, lan_port);
			mem.p2p_learned[epk] = {
				family: fam,
				ip: lan_ip,
				port: lan_port,
				kind: kind,
				ts: now,
				expires: now + P2P_EP_TTL_SEC
			};
			mem.ledger['p2p:' + epk] = {
				kind: kind,
				rule_id: 'p2p_accel',
				target: p2p_pool != '' ? ('pool:' + p2p_pool) : 'p2p',
				key: sprintf('%s:%d', lan_ip, lan_port),
				host: kind == 'elephant' ? 'Multi-Thread Burst' : 'BT/P2P Swarm',
				reason: reason,
				ttl: P2P_EP_TTL_SEC,
				ts: now,
				expires: now + P2P_EP_TTL_SEC
			};
		}

		/* 2a. DPI BT / WebRTC P2P swarm signals from audit_log & active flows */
		for (let ev in (events || [])) {
			if (ev.source != 'bt_dpi' && ev.source != 'webrtc_p2p')
				continue;
			if (ev.family == 4) {
				if (is_lan_private_v4(ev.src_ip))
					record_p2p_ep(4, ev.src_ip, ev.sport, 'p2p_ep', 'DPI ' + ev.source);
				else if (is_lan_private_v4(ev.dst_ip))
					record_p2p_ep(4, ev.dst_ip, ev.dport, 'p2p_ep', 'DPI ' + ev.source + ' (inbound)');
			} else if (ev.family == 6) {
				if (is_lan_private_v6(ev.src_ip))
					record_p2p_ep(6, ev.src_ip, ev.sport, 'p2p_ep', 'DPI ' + ev.source);
				else if (is_lan_private_v6(ev.dst_ip))
					record_p2p_ep(6, ev.dst_ip, ev.dport, 'p2p_ep', 'DPI ' + ev.source + ' (inbound)');
			}
		}

		/* 2b. Optional Elephant Multi-Thread Download Auto-Aggregation (strictly excludes Finance/Banking!) */
		if (learn_ele && flows && length(flows) > 0) {
			let groups = {};
			for (let f in flows) {
				if (f.family != 4 || !is_lan_private_v4(f.src_ip) || is_private_or_bypass_v4(f.dst_ip))
					continue;
				if (f.source == 'bt_dpi' || f.source == 'webrtc_p2p') {
					record_p2p_ep(4, f.src_ip, f.sport, 'p2p_ep', 'DPI ' + f.source);
					continue;
				}
				let p24 = ipv4_slash24(f.dst_ip);
				if (!p24 || is_ignored(ig, f.host, f.dst_ip, p24))
					continue;
				let gk = f.src_ip + '|' + p24;
				if (!exists(groups, gk))
					groups[gk] = { src_ip: f.src_ip, p24: p24, bytes: 0, count: 0, finance: false, sports: {} };
				let grp = groups[gk];
				grp.count++;
				grp.bytes += (f.bytes || 0);
				if (is_finance_flow(ridx, f))
					grp.finance = true;
				if (f.sport >= 1024)
					grp.sports[f.sport] = true;
			}
			for (let gk in keys(groups)) {
				let grp = groups[gk];
				if (grp.finance || grp.count < ELEPHANT_MIN_FLOWS || grp.bytes < ELEPHANT_MIN_BYTES)
					continue;
				let reason = sprintf('Elephant burst (%d flows / %.1f MiB -> %s)', grp.count, grp.bytes / 1048576.0, grp.p24);
				for (let sp in keys(grp.sports))
					record_p2p_ep(4, grp.src_ip, int(sp), 'elephant', reason);
			}
		}
	}

	return {
		nft_cmds: nft_cmds,
		shared_cdn_count: length(keys(mem.shared_cdn_ips)),
		promoted_24_count: length(keys(mem.promoted_24))
	};
}

/**
 * Pure L3 Hot-/24 Candidate Picker for low-budget RTT WAN affinity probing (<= 3 probes / minute).
 */
export function pick_affinity_candidates(mem, flows, raw_cfg, now_ts) {
	let now = now_ts || time();
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	if (!topo.is_truthy(g.learn_enabled ?? '1') || !topo.is_truthy(g.learn_affinity_probe ?? '0'))
		return [];

	/* Prune probe budget window (60s) */
	mem.probe_budget = filter(mem.probe_budget || [], ts => (now - ts) < 60);
	let rem = AFFINITY_BUDGET_PER_MIN - length(mem.probe_budget);
	if (rem <= 0)
		return [];

	let ig = build_ignore_map(raw_cfg);
	let stats = {};
	for (let f in (flows || [])) {
		if (f.family != 4 || is_private_or_bypass_v4(f.dst_ip))
			continue;
		let p24 = ipv4_slash24(f.dst_ip);
		if (!p24 || is_ignored(ig, f.host, f.dst_ip, p24))
			continue;
		/* Skip active affinity prefixes and any /24 containing a Shared CDN IP */
		if (mem.affinity_active[p24] && now < (mem.affinity_active[p24].expires || 0))
			continue;
		let has_cdn = false;
		for (let sip in keys(mem.shared_cdn_ips || {})) {
			if (mem.shared_cdn_ips[sip].slash24 == p24) {
				has_cdn = true;
				break;
			}
		}
		if (has_cdn)
			continue;
		/* Skip /24 already probed within last 60s */
		if (mem.affinity_cand[p24] && (now - (mem.affinity_cand[p24].ts || 0)) < 60)
			continue;

		if (!exists(stats, p24))
			stats[p24] = { slash24: p24, sample_ip: f.dst_ip, flows: 0, bytes: 0 };
		stats[p24].flows++;
		stats[p24].bytes += (f.bytes || 0);
	}

	let cands = [];
	for (let k in keys(stats)) {
		let s = stats[k];
		if (s.flows >= 2 || s.bytes >= 65536)
			push(cands, s);
	}
	sort(cands, (a, b) => (b.bytes != a.bytes) ? (b.bytes - a.bytes) : (b.flows - a.flows));
	let picked = slice(cands, 0, rem);
	for (let i = 0; i < length(picked); i++)
		push(mem.probe_budget, now);
	return picked;
}

/**
 * Pure L3 Affinity Probe Evaluator (requires >15ms advantage across 2 consecutive probes).
 */
export function evaluate_affinity_probe(mem, slash24, wan_rtts, now_ts) {
	let now = now_ts || time();
	let items = [];
	for (let sid in keys(wan_rtts || {})) {
		let rtt = wan_rtts[sid];
		if (rtt != null && rtt > 0)
			push(items, { svc: sid, rtt: rtt });
	}
	if (length(items) < 2)
		return { promoted: false, nft_cmd: null };

	sort(items, (a, b) => a.rtt - b.rtt);
	let best = items[0];
	let second = items[1];
	let adv = second.rtt - best.rtt;

	if (adv <= AFFINITY_MIN_ADV_MS) {
		mem.affinity_cand[slash24] = { svc: '', streak: 0, best_ms: best.rtt, second_ms: second.rtt, ts: now };
		return { promoted: false, nft_cmd: null };
	}

	let prev = mem.affinity_cand[slash24];
	let streak = (prev && prev.svc == best.svc) ? ((prev.streak || 0) + 1) : 1;
	mem.affinity_cand[slash24] = {
		svc: best.svc,
		streak: streak,
		best_ms: best.rtt,
		second_ms: second.rtt,
		ts: now
	};

	if (streak >= AFFINITY_CONFIRM_NEED) {
		let cmd = sprintf('add element inet %s mwan_affinity_%s_v4 { %s timeout %ds }',
			nft.NFT_TABLE_NAME, best.svc, slash24, AFFINITY_TTL_SEC);
		mem.affinity_active[slash24] = {
			svc: best.svc,
			best_ms: best.rtt,
			second_ms: second.rtt,
			ts: now,
			expires: now + AFFINITY_TTL_SEC
		};
		mem.ledger['aff:' + slash24] = {
			kind: 'affinity',
			rule_id: 'affinity',
			target: best.svc,
			key: slash24,
			host: slash24,
			reason: sprintf('RTT %.1fms vs %.1fms (-%.1fms)', best.rtt, second.rtt, adv),
			ttl: AFFINITY_TTL_SEC,
			ts: now,
			expires: now + AFFINITY_TTL_SEC
		};
		return { promoted: true, svc: best.svc, adv_ms: adv, nft_cmd: cmd };
	}

	return { promoted: false, streak: streak, nft_cmd: null };
}

/**
 * Compute normalized 5-dim feature frame [rx_util, tx_util, delta_rtt, jitter, loss] for 1D-TCN.
 */
export function build_tcn_feature_frame(wt, svc, base_rtt_ms) {
	let rx_cap = (svc && svc.down_mbps > 0) ? (svc.down_mbps * 1e6) : 500e6;
	let tx_cap = (svc && svc.up_mbps > 0) ? (svc.up_mbps * 1e6) : 100e6;
	let rx_u = (wt.rx_bps || 0) / rx_cap;
	let tx_u = (wt.tx_bps || 0) / tx_cap;
	if (rx_u > 1.0) rx_u = 1.0;
	if (tx_u > 1.0) tx_u = 1.0;

	let cur_rtt = (wt.latency_ms != null) ? wt.latency_ms : (wt.ewma_latency_ms || 0);
	let ewma = (wt.ewma_latency_ms != null) ? wt.ewma_latency_ms : cur_rtt;
	let brtt = (base_rtt_ms != null && base_rtt_ms > 0) ? base_rtt_ms : cur_rtt;
	let drtt = (cur_rtt > brtt) ? ((cur_rtt - brtt) / 100.0) : 0.0;
	let jit = ((cur_rtt > ewma) ? (cur_rtt - ewma) : (ewma - cur_rtt)) / 50.0;
	let loss = (wt.loss_pct || 0) / 100.0;
	if (drtt > 1.0) drtt = 1.0;
	if (jit > 1.0) jit = 1.0;
	if (loss > 1.0) loss = 1.0;

	return [rx_u, tx_u, drtt, jit, loss];
}

/**
 * Format TSV stdin payload for /usr/sbin/airoha-mwan-tcn infer.
 * Pairs 6s-old feature window (seq[len - 4]) with real current outcome for zero-trial-error self-supervision.
 */
export function build_tcn_stdin(wan_seqs, wan_base_weights) {
	let lines = [];
	for (let sid in sort(keys(wan_seqs || {}))) {
		let seq = wan_seqs[sid];
		if (!seq || length(seq) == 0)
			continue;
		let bw = (wan_base_weights && wan_base_weights[sid]) ? wan_base_weights[sid] : 1;
		let cur = seq[length(seq) - 1];
		let has_lbl = (length(seq) >= 6) ? 1 : 0;
		let lbl_c = 0.0, lbl_s = 1.0;
		if (has_lbl) {
			let max_u = cur[0] > cur[1] ? cur[0] : cur[1];
			lbl_c = 0.45 * max_u + 0.35 * cur[2] + 0.20 * cur[4];
			lbl_s = 1.0 - (0.50 * cur[3] + 0.50 * cur[4]);
			if (lbl_c > 1.0) lbl_c = 1.0;
			if (lbl_s < 0.0) lbl_s = 0.0;
		}
		let win = slice(seq, length(seq) > 16 ? (length(seq) - 16) : 0);
		push(lines, sprintf('WAN %s %d %d %.4f %.4f %d', sid, bw, has_lbl, lbl_c, lbl_s, length(win)));
		for (let f in win)
			push(lines, sprintf('%.4f %.4f %.4f %.4f %.4f', f[0], f[1], f[2], f[3], f[4]));
	}
	return join('\n', lines) + (length(lines) > 0 ? '\n' : '');
}

/**
 * CBF Safety Shield Layer 2: 10% deadband anti-flapping on TCN weight multipliers.
 * Returns { changed, factors: { <sid>: factor } }.
 */
export function apply_tcn_weight_deadband(prev_factors, tcn_wans) {
	let next = {};
	let changed = false;
	let prev = prev_factors || {};
	for (let sid in keys(tcn_wans || {})) {
		let w = tcn_wans[sid];
		let nf = (w && w.factor != null) ? w.factor : 1.0;
		if (nf < 0.25) nf = 0.25;
		if (nf > 1.50) nf = 1.50;
		let pf = exists(prev, sid) ? prev[sid] : 1.0;
		let diff = nf > pf ? (nf - pf) : (pf - nf);
		if (diff >= 0.10) {
			next[sid] = nf;
			changed = true;
		} else {
			next[sid] = pf;
		}
	}
	return { changed: changed, factors: next };
}

/**
 * Build L4 White-Box Discovery & Self-Learning Snapshot for Dashboard UI.
 */
export function build_discovery_snapshot(mem, flows, compiled, raw_cfg, catalog, tcn_info, now_ts) {
	let now = now_ts || time();
	let ig = build_ignore_map(raw_cfg);
	let ridx = build_rule_index(raw_cfg, catalog);

	/* 1. Active Domain / App Discoveries (live DPI flows + recent audit_log, including non-catalog domains!) */
	let disc_map = {};
	function add_disc(src_ip, dst_ip, fam, host, app_id, app_name, source, bytes) {
		if (fam == 4 && is_private_or_bypass_v4(dst_ip))
			return;
		if (fam == 6 && is_private_or_bypass_v6(dst_ip))
			return;
		if (host == '' && app_name == '')
			return;
		let root = host != '' ? extract_root_domain(host) : '';
		let key = root != '' ? ('dom:' + root) : ('app:' + (app_id || app_name));
		let p24 = (fam == 4) ? ipv4_slash24(dst_ip) : '';
		if (!exists(disc_map, key)) {
			let hits = match_event_rules(ridx, app_id, host, fam);
			disc_map[key] = {
				key: key,
				host: host || app_name,
				root_domain: root,
				app_id: app_id,
				app_name: app_name,
				dst_ip: dst_ip,
				slash24: p24 || '',
				src_ip: src_ip,
				source: source,
				flows: 0,
				bytes: 0,
				shared_cdn: exists(mem.shared_cdn_ips || {}, dst_ip),
				matched_rule: length(hits) > 0 ? hits[0].id : '',
				matched_target: length(hits) > 0 ? hits[0].target : '',
				ignored: is_ignored(ig, host, dst_ip, p24)
			};
		}
		let it = disc_map[key];
		it.flows++;
		it.bytes += (bytes || 0);
		if (exists(mem.shared_cdn_ips || {}, dst_ip))
			it.shared_cdn = true;
	}

	for (let f in (flows || []))
		add_disc(f.src_ip, f.dst_ip, f.family, f.host, f.app_id, f.app_name, f.source, f.bytes);
	for (let ev in (mem.recent_events || []))
		add_disc(ev.src_ip, ev.dst_ip, ev.family, ev.host, ev.app_id, ev.app_name, ev.source, ev.bytes);

	let active_discoveries = [];
	for (let k in keys(disc_map))
		push(active_discoveries, disc_map[k]);
	sort(active_discoveries, (a, b) => (b.bytes != a.bytes) ? (b.bytes - a.bytes) : (b.flows - a.flows));

	/* 2. Active Learned Ledger */
	let learned_records = [];
	for (let k in keys(mem.ledger || {})) {
		let r = mem.ledger[k];
		let rem = (r.expires || 0) - now;
		if (rem <= 0)
			continue;
		push(learned_records, {
			id: k,
			kind: r.kind,
			rule_id: r.rule_id,
			target: r.target,
			key: r.key,
			host: r.host,
			reason: r.reason,
			ttl: rem,
			updated: r.ts
		});
	}
	sort(learned_records, (a, b) => (b.updated || 0) - (a.updated || 0));

	/* 3. Shared CDN IP Collision Alerts */
	let shared_cdn_alerts = [];
	for (let ip in sort(keys(mem.shared_cdn_ips || {}))) {
		let a = mem.shared_cdn_ips[ip];
		if (now - (a.ts || 0) <= SHARED_CDN_WINDOW_SEC) {
			push(shared_cdn_alerts, {
				ip: a.ip,
				slash24: a.slash24,
				hosts: a.hosts,
				rules: a.rules,
				ttl_shrunk: SHARED_CDN_TTL_SEC,
				slash24_blocked: true,
				updated: a.ts
			});
		}
	}

	return {
		ok: true,
		updated: now,
		counts: {
			discoveries: length(active_discoveries),
			learned: length(learned_records),
			shared_cdn: length(shared_cdn_alerts),
			promoted_24: length(keys(mem.promoted_24 || {})),
			affinity: length(keys(mem.affinity_active || {})),
			p2p_eps: length(keys(mem.p2p_learned || {}))
		},
		active_discoveries: slice(active_discoveries, 0, 50),
		learned_records: slice(learned_records, 0, 100),
		shared_cdn_alerts: shared_cdn_alerts,
		tcn: tcn_info || null
	};
}
