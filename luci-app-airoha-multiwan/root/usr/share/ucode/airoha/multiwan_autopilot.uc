// SPDX-License-Identifier: GPL-2.0-or-later
// Auto-Pilot Trial & Auto-Classification, Scene Preset Compiler, and JSON/UCI
// Config Export & Import Engine for AN7581 Multi-WAN v2.3.
'use strict';

import { access, mkdir, readfile, rename, writefile } from 'fs';
import * as topo from 'airoha.multiwan_topo';
import * as catalog_mod from 'airoha.multiwan_catalog';
import * as learn from 'airoha.multiwan_learn';

export const AUTOPILOT_VERSION      = 1;
export const MAX_CANDIDATES         = 160;
export const MAX_DOMAINS_PER_CAND   = 24;
export const TRIAL_PROBE_COOLDOWN   = 30;
export const CLASSIFIED_RECHECK_SEC = 300;
export const FLASH_FLUSH_INTERVAL   = 300;
export const WIN_STREAK_NEED        = 2;
export const FAIL_PENALTY_MS        = 250.0;
export const JITTER_WEIGHT          = 0.5;

function round1(v) {
	return (v == null) ? null : (int(v * 10 + 0.5) / 10.0);
}

function round0(v) {
	return (v == null) ? 0 : int(v + 0.5);
}

function ensure_parent(path) {
	let idx = rindex(path, '/');
	if (idx > 0) {
		let dir = substr(path, 0, idx);
		if (!access(dir, 'r'))
			mkdir(dir, 0755);
	}
}

export function make_autopilot_state(now, trial_hours) {
	let ts = now || time();
	return {
		version: AUTOPILOT_VERSION,
		started_at: ts,
		updated_at: ts,
		trial_hours: (trial_hours != null) ? int(trial_hours) : 72,
		probe_rounds: 0,
		probe_budget: [],
		candidates: {}
	};
}

export function load_autopilot_state(path) {
	let p = path || topo.AUTOPILOT_PERSIST_PATH;
	if (!access(p, 'r'))
		return null;
	let raw = readfile(p);
	if (!raw || trim(raw) == '')
		return null;
	try {
		let obj = json(raw);
		if (type(obj) == 'object' && type(obj.candidates) == 'object') {
			if (type(obj.probe_budget) != 'array')
				obj.probe_budget = [];
			if (!obj.started_at)
				obj.started_at = obj.updated_at || time();
			if (obj.trial_hours == null)
				obj.trial_hours = 72;
			if (obj.probe_rounds == null)
				obj.probe_rounds = 0;
			return obj;
		}
	} catch (e) {}
	return null;
}

export function save_autopilot_state(st, path) {
	if (!st || type(st) != 'object')
		return false;
	let p = path || topo.AUTOPILOT_PERSIST_PATH;
	ensure_parent(p);
	let tmp = p + '.tmp';
	let payload = {
		version: AUTOPILOT_VERSION,
		started_at: st.started_at || time(),
		updated_at: st.updated_at || time(),
		trial_hours: st.trial_hours != null ? st.trial_hours : 72,
		probe_rounds: st.probe_rounds || 0,
		candidates: st.candidates || {}
	};
	writefile(tmp, sprintf('%J\n', payload));
	rename(tmp, p);
	return true;
}

function build_explicit_coverage(raw_cfg) {
	let apps = {};
	let cats = {};
	let doms = [];
	for (let r in ((raw_cfg && raw_cfg.rules) || [])) {
		if (!topo.is_truthy(r.enabled ?? '1'))
			continue;
		for (let c in topo.as_list(r.match_app_cat))
			cats[lc(trim('' + c))] = r.id;
		for (let a in topo.as_list(r.match_apps))
			apps[lc(trim('' + a))] = r.id;
		for (let d in topo.as_list(r.match_domains)) {
			let vd = catalog_mod.valid_domain(d);
			if (vd)
				push(doms, { domain: vd, rule_id: r.id });
		}
	}
	return { apps: apps, cats: cats, doms: doms };
}

function build_ignore_set(raw_cfg) {
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let ips = {};
	let doms = [];
	for (let raw in topo.as_list(g.learn_ignore)) {
		let s = lc(trim('' + (raw ?? '')));
		if (s == '')
			continue;
		if (topo.valid_ipv4_cidr(s) || topo.valid_ipv6_cidr(s))
			ips[s] = true;
		else {
			let vd = catalog_mod.valid_domain(s);
			if (vd)
				push(doms, vd);
		}
	}
	return { ips: ips, doms: doms };
}

function candidate_is_ignored(cand, ig) {
	if (!cand || !ig)
		return false;
	if (cand.sample_ip && exists(ig.ips, lc(cand.sample_ip)))
		return true;
	let p24 = cand.sample_ip ? learn.ipv4_slash24(cand.sample_ip) : null;
	if (p24 && exists(ig.ips, lc(p24)))
		return true;
	for (let d in (cand.domains || [])) {
		for (let igd in (ig.doms || [])) {
			if (catalog_mod.domain_matches(d, igd))
				return true;
		}
	}
	return false;
}

function candidate_explicit_rule(cand, cov) {
	if (!cand || !cov)
		return null;
	if (cand.app_id && exists(cov.apps, lc(cand.app_id)))
		return cov.apps[lc(cand.app_id)];
	if (cand.cat && exists(cov.cats, lc(cand.cat)))
		return cov.cats[lc(cand.cat)];
	for (let d in (cand.domains || [])) {
		for (let ex in (cov.doms || [])) {
			if (catalog_mod.domain_matches(d, ex.domain))
				return ex.rule_id;
		}
	}
	return null;
}

function add_unique_domain(arr, dom) {
	let vd = catalog_mod.valid_domain(dom);
	if (!vd)
		return;
	if (index(arr, vd) >= 0)
		return;
	if (length(arr) < MAX_DOMAINS_PER_CAND)
		push(arr, vd);
}

/**
 * Ingest live DPI audit events and active flow table into Auto-Pilot candidate ledger.
 * Aggregates traffic by catalog App ID (when matched) or clean Root Domain so probing
 * and classification operate at human-meaningful Application/Domain granularity.
 */
export function ingest_dpi_candidates(ap, events, dpi_flows, app_catalog, raw_cfg, shared_cdn_ips, now) {
	let ts = now || time();
	if (!ap)
		ap = make_autopilot_state(ts, raw_cfg && raw_cfg.global ? raw_cfg.global.autopilot_trial_hours : 72);
	if (!ap.candidates)
		ap.candidates = {};

	let by_app = (app_catalog && (app_catalog.app_by_id || app_catalog.by_id)) ? (app_catalog.app_by_id || app_catalog.by_id) : {};
	let shared = shared_cdn_ips || {};
	let cov = build_explicit_coverage(raw_cfg);
	let ig = build_ignore_set(raw_cfg);

	function upsert_obs(app_id, app_name, host, dst_ip, dport, proto, bytes) {
		if (!dst_ip || learn.is_private_or_bypass_v4(dst_ip))
			return;
		let aid = lc(trim('' + (app_id || '')));
		let rdom = host ? learn.extract_root_domain(host) : '';
		let cat_app = (aid != '' && exists(by_app, aid)) ? by_app[aid] : null;
		let key = '';
		let kind = '';
		let label = '';
		let cat = '';

		if (cat_app) {
			key = 'app:' + cat_app.id;
			kind = 'app';
			label = cat_app.name || app_name || cat_app.id;
			cat = cat_app.cat || '';
		} else if (rdom != '') {
			key = 'dom:' + rdom;
			kind = 'domain';
			label = (app_name && app_name != '') ? (app_name + ' (' + rdom + ')') : rdom;
			cat = '';
		} else {
			return;
		}

		let c = ap.candidates[key];
		if (!c) {
			c = {
				key: key,
				kind: kind,
				app_id: cat_app ? cat_app.id : '',
				label: label,
				cat: cat,
				domains: [],
				sample_ip: dst_ip,
				sample_port: (proto == 6 && dport > 0 && dport <= 65535) ? dport : 443,
				hits: 0,
				bytes: 0,
				first_seen: ts,
				last_seen: ts,
				last_probed: 0,
				shared_cdn: false,
				override_rule: '',
				wans: {},
				status: 'trialing',
				recommended_wan: '',
				runner_up_wan: '',
				gain_ms: 0,
				confidence: 0,
				win_streak: 0,
				classified_at: 0
			};
			if (cat_app && cat_app.domains) {
				for (let cd in cat_app.domains)
					add_unique_domain(c.domains, cd);
			}
			ap.candidates[key] = c;
		}

		if (rdom != '')
			add_unique_domain(c.domains, rdom);
		if (proto == 6 && dport > 0 && dport <= 65535) {
			/* Prefer standard TLS/HTTP ports when available for reliable TCP handshake probing */
			if (dport == 443 || dport == 80 || c.sample_port == 0) {
				c.sample_ip = dst_ip;
				c.sample_port = dport;
			}
		} else if (!c.sample_ip) {
			c.sample_ip = dst_ip;
			c.sample_port = 443;
		}
		c.hits = (c.hits || 0) + 1;
		c.bytes = (c.bytes || 0) + int(bytes || 0);
		c.last_seen = ts;
		if (exists(shared, dst_ip))
			c.shared_cdn = true;
	}

	for (let ev in (events || [])) {
		if (ev.family != 4)
			continue;
		upsert_obs(ev.app_id, ev.app_name, ev.host, ev.dst_ip, ev.dport, ev.proto, ev.bytes);
	}
	for (let fl in (dpi_flows || [])) {
		if (fl.family != 4)
			continue;
		upsert_obs(fl.app_id, fl.app_name, fl.host, fl.dst_ip, fl.dport, fl.proto, fl.bytes);
	}

	/* Refresh override / ignore / shared CDN status on all existing candidates */
	for (let k in keys(ap.candidates)) {
		let c = ap.candidates[k];
		if (c.sample_ip && exists(shared, c.sample_ip))
			c.shared_cdn = true;
		let ov = candidate_explicit_rule(c, cov);
		c.override_rule = ov || '';
		if (candidate_is_ignored(c, ig)) {
			c.status = 'ignored';
		} else if (ov) {
			c.status = 'pinned_override';
		} else if (c.shared_cdn) {
			c.status = 'shared_cdn_skip';
		} else if (c.status == 'ignored' || c.status == 'pinned_override') {
			c.status = (c.recommended_wan && c.recommended_wan != '') ? 'trialing' : 'trialing';
		}
	}

	/* Enforce bounded candidate table size */
	let ckeys = keys(ap.candidates);
	if (length(ckeys) > MAX_CANDIDATES) {
		sort(ckeys, function(a, b) {
			let ca = ap.candidates[a], cb = ap.candidates[b];
			let pa = (ca.status == 'classified' || ca.status == 'suggested') ? 1 : 0;
			let pb = (cb.status == 'classified' || cb.status == 'suggested') ? 1 : 0;
			if (pa != pb)
				return pb - pa;
			return (cb.hits || 0) - (ca.hits || 0);
		});
		for (let i = MAX_CANDIDATES; i < length(ckeys); i++)
			delete ap.candidates[ckeys[i]];
	}

	ap.updated_at = ts;
	return ap;
}

/**
 * Pick up to remaining per-minute budget candidates to probe across online WANs.
 * Prioritizes high-hit applications that still need samples during the trial window.
 */
export function pick_autopilot_probe_targets(ap, raw_cfg, online_wan_ids, now) {
	let ts = now || time();
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	if (!ap || !ap.candidates || !online_wan_ids || length(online_wan_ids) < 2)
		return [];

	let budget = topo.clamp_int(g.autopilot_probe_budget, 1, 10, 3);
	let min_samples = topo.clamp_int(g.autopilot_min_samples, 2, 50, 6);
	let recent = filter(ap.probe_budget || [], x => (ts - x) < 60);
	ap.probe_budget = recent;
	let avail = budget - length(recent);
	if (avail <= 0)
		return [];

	let scored = [];
	for (let k in keys(ap.candidates)) {
		let c = ap.candidates[k];
		if (!c || !c.sample_ip || learn.is_private_or_bypass_v4(c.sample_ip))
			continue;
		if (c.status == 'ignored' || c.status == 'pinned_override' || c.status == 'shared_cdn_skip')
			continue;
		if (length(c.domains || []) == 0 && !c.app_id)
			continue;

		let min_n = 999999;
		for (let wid in online_wan_ids) {
			let w = (c.wans && c.wans[wid]) ? c.wans[wid] : null;
			let n = w ? ((w.ok || 0) + (w.fail || 0)) : 0;
			if (n < min_n)
				min_n = n;
		}
		let need_trial = (min_n < min_samples);
		let cooldown = need_trial ? TRIAL_PROBE_COOLDOWN : CLASSIFIED_RECHECK_SEC;
		if ((ts - (c.last_probed || 0)) < cooldown)
			continue;
		/* If trial window expired and not in continuous mode (0), only recheck classified items */
		let th = int(g.autopilot_trial_hours ?? 72);
		if (th > 0 && (ts - (ap.started_at || ts)) > (th * 3600) && c.status == 'trialing')
			continue;

		push(scored, {
			key: k,
			sample_ip: c.sample_ip,
			sample_port: c.sample_port || 443,
			priority: (need_trial ? 100000 : 0) + (c.hits || 0) - (min_n * 50)
		});
	}

	sort(scored, (a, b) => b.priority - a.priority);
	let picked = [];
	for (let i = 0; i < length(scored) && i < avail; i++) {
		push(picked, scored[i]);
		push(ap.probe_budget, ts);
		ap.candidates[scored[i].key].last_probed = ts;
	}
	return picked;
}

function wan_composite_score(w) {
	if (!w)
		return 999999.0;
	let total = (w.ok || 0) + (w.fail || 0);
	if (total <= 0)
		return 999999.0;
	let fail_rate = (w.fail || 0) / (total * 1.0);
	if ((w.ok || 0) == 0)
		return 1000.0 + fail_rate * FAIL_PENALTY_MS;
	return (w.rtt_ema || 0.0) + JITTER_WEIGHT * (w.jitter_ema || 0.0) + fail_rate * FAIL_PENALTY_MS;
}

/**
 * Record one multi-WAN probe round for a candidate and evaluate whether it qualifies
 * for automatic classification (or suggestion) onto the winning WAN.
 */
export function record_autopilot_probe(ap, key, probe_results, raw_cfg, now) {
	let ts = now || time();
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	if (!ap || !ap.candidates || !exists(ap.candidates, key))
		return { changed: false, status: 'missing' };

	let c = ap.candidates[key];
	if (!c.wans)
		c.wans = {};

	let any_obs = false;
	for (let wid in keys(probe_results || {})) {
		let r = probe_results[wid];
		if (!r)
			continue;
		any_obs = true;
		let w = c.wans[wid];
		if (!w) {
			w = { ok: 0, fail: 0, rtt_ema: null, jitter_ema: 0.0, rtt_min: null, rtt_max: null, last_rtt: null, score: 999999.0 };
			c.wans[wid] = w;
		}
		if (r.ok && r.rtt_ms != null && r.rtt_ms > 0) {
			let rtt = r.rtt_ms * 1.0;
			w.ok++;
			if (w.rtt_ema == null) {
				w.rtt_ema = rtt;
				w.jitter_ema = 0.0;
				w.rtt_min = rtt;
				w.rtt_max = rtt;
			} else {
				let diff = rtt - w.last_rtt;
				if (diff < 0)
					diff = -diff;
				w.jitter_ema = 0.75 * w.jitter_ema + 0.25 * diff;
				w.rtt_ema = 0.75 * w.rtt_ema + 0.25 * rtt;
				if (rtt < w.rtt_min)
					w.rtt_min = rtt;
				if (rtt > w.rtt_max)
					w.rtt_max = rtt;
			}
			w.last_rtt = rtt;
		} else {
			w.fail++;
		}
		w.score = round1(wan_composite_score(w));
		if (w.rtt_ema != null)
			w.rtt_ema = round1(w.rtt_ema);
		w.jitter_ema = round1(w.jitter_ema);
		if (w.rtt_min != null)
			w.rtt_min = round1(w.rtt_min);
		if (w.rtt_max != null)
			w.rtt_max = round1(w.rtt_max);
	}

	if (!any_obs)
		return { changed: false, status: c.status };

	ap.probe_rounds = (ap.probe_rounds || 0) + 1;
	c.last_probed = ts;
	ap.updated_at = ts;

	if (c.status == 'ignored' || c.status == 'pinned_override' || c.status == 'shared_cdn_skip')
		return { changed: false, status: c.status };

	let min_samples = topo.clamp_int(g.autopilot_min_samples, 2, 50, 6);
	let min_adv = topo.clamp_int(g.autopilot_min_adv_ms, 5, 200, 15) * 1.0;
	let ap_mode = (g.autopilot_mode == 'suggest') ? 'suggest' : 'auto';
	let max_rules = topo.clamp_int(g.autopilot_max_rules, 4, 64, 32);

	/* Rank WANs with enough samples (allow fast-track at max(3, min_samples/2) if advantage >= 2x) */
	let ranked = [];
	for (let wid in keys(c.wans)) {
		let w = c.wans[wid];
		let tot = (w.ok || 0) + (w.fail || 0);
		if (tot <= 0)
			continue;
		let sr = (w.ok || 0) / (tot * 1.0);
		push(ranked, {
			id: wid,
			total: tot,
			ok: w.ok || 0,
			fail: w.fail || 0,
			success_rate: sr,
			rtt_ema: w.rtt_ema,
			score: wan_composite_score(w)
		});
	}
	if (length(ranked) < 2)
		return { changed: false, status: c.status };

	sort(ranked, (a, b) => a.score - b.score);
	let best = ranked[0];
	let second = ranked[1];
	let score_gap = second.score - best.score;
	let sr_gap = best.success_rate - second.success_rate;
	let rtt_gain = (best.rtt_ema != null && second.rtt_ema != null) ? (second.rtt_ema - best.rtt_ema) : score_gap;
	let min_n_pair = (best.total < second.total) ? best.total : second.total;
	let fast_min = (min_samples > 3) ? 3 : min_samples;
	let enough_samples = (min_n_pair >= min_samples) ||
		(min_n_pair >= fast_min && score_gap >= (min_adv * 2.0) && best.fail == 0);
	let clear_win = (best.ok > 0) && (score_gap >= min_adv || sr_gap >= 0.10);

	let prev_status = c.status;
	let prev_wan = c.recommended_wan || '';

	if (enough_samples && clear_win) {
		if (c.recommended_wan == best.id)
			c.win_streak = (c.win_streak || 0) + 1;
		else {
			c.recommended_wan = best.id;
			c.win_streak = 1;
		}
		c.runner_up_wan = second.id;
		c.gain_ms = round1(rtt_gain > 0 ? rtt_gain : score_gap);
		let conf = 50 + int((min_n_pair / (min_samples * 1.0)) * 25) + int((score_gap / (min_adv * 2.0)) * 24);
		if (conf > 99) conf = 99;
		if (conf < 55) conf = 55;
		c.confidence = conf;

		if (c.win_streak >= WIN_STREAK_NEED) {
			/* Enforce max classified rule cap */
			let cur_cls = 0;
			for (let ck in keys(ap.candidates)) {
				if (ck != key && ap.candidates[ck].status == 'classified')
					cur_cls++;
			}
			if (ap_mode == 'auto' && cur_cls < max_rules) {
				c.status = 'classified';
				if (!c.classified_at)
					c.classified_at = ts;
			} else {
				c.status = 'suggested';
			}
		}
	} else {
		/* No clear winner: keep observing or downgrade if margin vanished */
		c.runner_up_wan = second.id;
		c.gain_ms = round1(rtt_gain > 0 ? rtt_gain : 0);
		if (min_n_pair >= min_samples && score_gap < (min_adv * 0.5) && sr_gap < 0.05) {
			c.win_streak = 0;
			if (c.status == 'classified' || c.status == 'suggested') {
				c.status = 'trialing';
				c.recommended_wan = '';
				c.confidence = 0;
			}
		}
	}

	let changed = (c.status != prev_status) || (c.recommended_wan != prev_wan);
	return {
		changed: changed,
		status: c.status,
		recommended_wan: c.recommended_wan || '',
		gain_ms: c.gain_ms || 0
	};
}

/**
 * Build per-WAN virtual Tier-3 Auto-Pilot rules for nftables & dnsmasq Split DNS.
 * Returns empty when autopilot_enabled is false or autopilot_mode is not 'auto'.
 */
export function build_autopilot_virtual_rules(ap, raw_cfg, health_map) {
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	if (!g.enabled || !g.autopilot_enabled || (g.autopilot_mode || 'auto') != 'auto')
		return [];
	if (!ap || !ap.candidates)
		return [];

	let svc_ok = {};
	for (let s in ((raw_cfg && raw_cfg.services) || [])) {
		if (!s.enabled || !topo.is_route_mode(s.mode) || s.defaultroute === false)
			continue;
		let h = health_map ? health_map[s.id] : null;
		if (!h || h.status != 'offline')
			svc_ok[s.id] = true;
	}

	let by_wan = {};
	for (let k in keys(ap.candidates)) {
		let c = ap.candidates[k];
		if (!c || c.status != 'classified' || c.shared_cdn)
			continue;
		let wid = c.recommended_wan || '';
		if (!wid || !exists(svc_ok, wid))
			continue;
		if (!exists(by_wan, wid))
			by_wan[wid] = { svc_id: wid, domains: [], apps: [], entries: [] };
		let b = by_wan[wid];
		if (c.app_id && c.app_id != '' && index(b.apps, c.app_id) < 0)
			push(b.apps, c.app_id);
		for (let d in (c.domains || [])) {
			let vd = catalog_mod.valid_domain(d);
			if (vd && index(b.domains, vd) < 0)
				push(b.domains, vd);
		}
		push(b.entries, {
			key: c.key,
			label: c.label,
			gain_ms: c.gain_ms || 0,
			confidence: c.confidence || 0
		});
	}

	let out = [];
	let wids = keys(by_wan);
	sort(wids);
	for (let wid in wids) {
		if (length(by_wan[wid].domains) > 0)
			push(out, by_wan[wid]);
	}
	return out;
}

/**
 * Build unified white-box Auto-Pilot snapshot for both Scene Mode and CCIE Pro Mode.
 * Always reflects saved trial results even when autopilot_enabled is turned OFF,
 * allowing inspection, one-click promotion, and config export for manual fine-tuning.
 */
export function build_autopilot_snapshot(ap, raw_cfg, compiled, health_map, now) {
	let ts = now || time();
	let g = (raw_cfg && raw_cfg.global) ? raw_cfg.global : {};
	let state = ap || make_autopilot_state(ts, g.autopilot_trial_hours);

	let trial_h = int(g.autopilot_trial_hours ?? state.trial_hours ?? 72);
	let elapsed_sec = ts - (state.started_at || ts);
	if (elapsed_sec < 0) elapsed_sec = 0;
	let progress_pct = 0;
	let remaining_sec = 0;
	if (trial_h <= 0) {
		progress_pct = 100;
		remaining_sec = 0;
	} else {
		let total_sec = trial_h * 3600;
		progress_pct = int((elapsed_sec * 100) / total_sec);
		if (progress_pct > 100) progress_pct = 100;
		remaining_sec = (elapsed_sec < total_sec) ? (total_sec - elapsed_sec) : 0;
	}

	let items = [];
	let cnt_classified = 0, cnt_suggested = 0, cnt_trialing = 0, cnt_cdn_skip = 0;
	let gain_sum = 0.0, gain_cnt = 0;

	for (let k in keys(state.candidates || {})) {
		let c = state.candidates[k];
		if (!c)
			continue;
		if (c.status == 'classified') {
			cnt_classified++;
			if ((c.gain_ms || 0) > 0) {
				gain_sum += c.gain_ms;
				gain_cnt++;
			}
		} else if (c.status == 'suggested') {
			cnt_suggested++;
			if ((c.gain_ms || 0) > 0) {
				gain_sum += c.gain_ms;
				gain_cnt++;
			}
		} else if (c.status == 'shared_cdn_skip') {
			cnt_cdn_skip++;
		} else if (c.status == 'trialing') {
			cnt_trialing++;
		}
		push(items, {
			key: c.key,
			kind: c.kind || 'domain',
			app_id: c.app_id || '',
			label: c.label || c.key,
			cat: c.cat || '',
			domains: c.domains || [],
			sample_ip: c.sample_ip || '',
			sample_port: c.sample_port || 443,
			hits: c.hits || 0,
			bytes: c.bytes || 0,
			last_seen: c.last_seen || 0,
			last_probed: c.last_probed || 0,
			shared_cdn: !!c.shared_cdn,
			override_rule: c.override_rule || '',
			status: c.status || 'trialing',
			recommended_wan: c.recommended_wan || '',
			runner_up_wan: c.runner_up_wan || '',
			gain_ms: c.gain_ms || 0,
			confidence: c.confidence || 0,
			win_streak: c.win_streak || 0,
			wans: c.wans || {}
		});
	}

	let rank_order = { classified: 0, suggested: 1, trialing: 2, shared_cdn_skip: 3, pinned_override: 4, ignored: 5 };
	sort(items, function(a, b) {
		let ra = exists(rank_order, a.status) ? rank_order[a.status] : 9;
		let rb = exists(rank_order, b.status) ? rank_order[b.status] : 9;
		if (ra != rb)
			return ra - rb;
		if ((b.gain_ms || 0) != (a.gain_ms || 0))
			return (b.gain_ms || 0) > (a.gain_ms || 0) ? 1 : -1;
		return (b.hits || 0) - (a.hits || 0);
	});

	let active_vrules = build_autopilot_virtual_rules(state, raw_cfg, health_map);

	return {
		ok: true,
		enabled: !!g.autopilot_enabled,
		mode: g.autopilot_mode || 'auto',
		trial_hours: trial_h,
		started_at: state.started_at || ts,
		updated_at: state.updated_at || ts,
		elapsed_sec: elapsed_sec,
		remaining_sec: remaining_sec,
		progress_pct: progress_pct,
		probe_rounds: state.probe_rounds || 0,
		summary: {
			total_candidates: length(items),
			classified: cnt_classified,
			suggested: cnt_suggested,
			trialing: cnt_trialing,
			shared_cdn_skipped: cnt_cdn_skip,
			exportable: cnt_classified + cnt_suggested,
			active_wan_buckets: length(active_vrules),
			avg_gain_ms: gain_cnt > 0 ? round1(gain_sum / gain_cnt) : 0
		},
		items: slice(items, 0, 80)
	};
}

function slug_rule_id(prefix, raw) {
	let slug = lc(replace('' + (raw || ''), /[^a-zA-Z0-9]+/g, '_'));
	slug = replace(slug, /^_+|_+$/g, '');
	let id = prefix + '_' + substr(slug, 0, 19 - length(prefix));
	id = replace(id, /_+$/, '');
	return topo.valid_id(id) ? id : (prefix + '_' + (time() % 100000));
}

function uci_quote(val) {
	return "'" + replace('' + (val ?? ''), "'", "'\\''") + "'";
}

/**
 * Convert an Auto-Pilot candidate into a clean editable explicit rule object.
 */
export function candidate_to_rule(cand, used_ids) {
	if (!cand || !cand.recommended_wan || cand.recommended_wan == '')
		return null;
	let base_id = slug_rule_id('ap', cand.app_id || (cand.domains && cand.domains[0]) || cand.key);
	let rid = base_id;
	let n = 2;
	while (used_ids && exists(used_ids, rid)) {
		rid = substr(base_id, 0, 17) + '_' + n;
		n++;
	}
	if (used_ids)
		used_ids[rid] = true;

	let rule = {
		id: rid,
		enabled: true,
		name: 'Auto-Pilot: ' + (cand.label || cand.key),
		family: 'both',
		proto: 'any',
		match_apps: (cand.app_id && cand.app_id != '') ? [cand.app_id] : [],
		match_domains: (cand.app_id && cand.app_id != '') ? [] : slice(cand.domains || [], 0, 12),
		split_dns: true,
		dom_timeout: 1800,
		target: cand.recommended_wan,
		sticky: true,
		on_offline: 'fallback',
		_autopilot_evidence: {
			key: cand.key,
			recommended_wan: cand.recommended_wan,
			runner_up_wan: cand.runner_up_wan || '',
			gain_ms: cand.gain_ms || 0,
			confidence: cand.confidence || 0,
			wans: cand.wans || {}
		}
	};
	return rule;
}

function render_rule_uci(r) {
	let lines = [];
	if (r._autopilot_evidence) {
		let ev = r._autopilot_evidence;
		push(lines, sprintf('# Auto-Pilot evidence: winner=%s gain=%sms confidence=%d%%',
			ev.recommended_wan || '-', '' + (ev.gain_ms || 0), int(ev.confidence || 0)));
	}
	push(lines, sprintf("config rule %s", uci_quote(r.id)));
	push(lines, sprintf("\toption enabled %s", uci_quote(r.enabled !== false ? '1' : '0')));
	push(lines, sprintf("\toption name %s", uci_quote(r.name || r.id)));
	push(lines, sprintf("\toption family %s", uci_quote(r.family || 'ipv4')));
	if (r.in_port && r.in_port != '')
		push(lines, sprintf("\toption in_port %s", uci_quote(r.in_port)));
	if (r.src_ip && r.src_ip != '')
		push(lines, sprintf("\toption src_ip %s", uci_quote(r.src_ip)));
	if (r.src_mac && r.src_mac != '')
		push(lines, sprintf("\toption src_mac %s", uci_quote(r.src_mac)));
	push(lines, sprintf("\toption proto %s", uci_quote(r.proto || 'any')));
	if (r.dst_port && r.dst_port != '')
		push(lines, sprintf("\toption dst_port %s", uci_quote(r.dst_port)));
	if (r.dst_ip && r.dst_ip != '')
		push(lines, sprintf("\toption dst_ip %s", uci_quote(r.dst_ip)));
	if (r.dst_ipset && r.dst_ipset != '')
		push(lines, sprintf("\toption dst_ipset %s", uci_quote(r.dst_ipset)));
	if (r.match_isp && r.match_isp != '')
		push(lines, sprintf("\toption match_isp %s", uci_quote(r.match_isp)));
	for (let c in (r.match_app_cat || []))
		push(lines, sprintf("\tlist match_app_cat %s", uci_quote(c)));
	for (let a in (r.match_apps || []))
		push(lines, sprintf("\tlist match_apps %s", uci_quote(a)));
	for (let d in (r.match_domains || []))
		push(lines, sprintf("\tlist match_domains %s", uci_quote(d)));
	if (r.match_p2p)
		push(lines, "\toption match_p2p '1'");
	push(lines, sprintf("\toption split_dns %s", uci_quote(r.split_dns !== false ? '1' : '0')));
	if (r.dom_timeout)
		push(lines, sprintf("\toption dom_timeout %s", uci_quote(r.dom_timeout)));
	push(lines, sprintf("\toption target %s", uci_quote(r.target || '')));
	push(lines, sprintf("\toption sticky %s", uci_quote(r.sticky !== false ? '1' : '0')));
	push(lines, sprintf("\toption on_offline %s", uci_quote(r.on_offline || 'fallback')));
	return join('\n', lines);
}

/**
 * Export Auto-Pilot classified/suggested rules OR full Multi-WAN config as JSON or UCI.
 * Works identically even when autopilot_enabled is OFF so users can export & fine-tune!
 */
export function export_config_payload(raw_cfg, ap, opts) {
	let o = opts || {};
	let scope = (o.scope == 'full') ? 'full' : 'autopilot';
	let fmt = (o.format == 'uci') ? 'uci' : 'json';

	let used_ids = {};
	for (let er in ((raw_cfg && raw_cfg.rules) || []))
		used_ids[er.id] = true;

	let ap_rules = [];
	for (let k in keys((ap && ap.candidates) || {})) {
		let c = ap.candidates[k];
		if (!c || (c.status != 'classified' && c.status != 'suggested'))
			continue;
		let rule = candidate_to_rule(c, used_ids);
		if (rule)
			push(ap_rules, rule);
	}
	sort(ap_rules, (a, b) => ((b._autopilot_evidence.gain_ms || 0) - (a._autopilot_evidence.gain_ms || 0)));

	if (scope == 'autopilot') {
		if (fmt == 'uci') {
			let hdr = [
				'# AN7581 Multi-WAN Auto-Pilot Export (UCI Format)',
				sprintf('# Exported rules: %d (editable — paste into /etc/config/airoha_multiwan or import JSON)', length(ap_rules)),
				''
			];
			for (let r in ap_rules) {
				push(hdr, render_rule_uci(r));
				push(hdr, '');
			}
			return {
				ok: true,
				scope: 'autopilot',
				format: 'uci',
				filename: 'airoha-multiwan-autopilot.uci',
				count: length(ap_rules),
				content: join('\n', hdr)
			};
		}
		let doc = {
			schema: 'airoha-multiwan-export/v2.3',
			scope: 'autopilot',
			exported_at: time(),
			autopilot_enabled: !!(raw_cfg && raw_cfg.global && raw_cfg.global.autopilot_enabled),
			note: 'Edit target/domains/apps/on_offline as needed, then import via Multi-WAN -> Import Config.',
			rules: ap_rules
		};
		return {
			ok: true,
			scope: 'autopilot',
			format: 'json',
			filename: 'airoha-multiwan-autopilot.json',
			count: length(ap_rules),
			content: sprintf('%.2J\n', doc)
		};
	}

	/* Full Multi-WAN export */
	let clean_cfg = {
		schema: 'airoha-multiwan-export/v2.3',
		scope: 'full',
		exported_at: time(),
		global: (raw_cfg && raw_cfg.global) ? raw_cfg.global : {},
		pools: (raw_cfg && raw_cfg.pools) ? raw_cfg.pools : [],
		rules: (raw_cfg && raw_cfg.rules) ? raw_cfg.rules : [],
		ipsets: (raw_cfg && raw_cfg.ipsets) ? raw_cfg.ipsets : [],
		autopilot_rules: ap_rules
	};

	if (fmt == 'uci') {
		let lines = [
			'# AN7581 Multi-WAN Policy & Auto-Pilot Export (UCI Format)',
			''
		];
		for (let p in clean_cfg.pools) {
			push(lines, sprintf("config pool %s", uci_quote(p.id)));
			push(lines, sprintf("\toption enabled %s", uci_quote(p.enabled !== false ? '1' : '0')));
			push(lines, sprintf("\toption name %s", uci_quote(p.name || p.id)));
			push(lines, sprintf("\toption policy %s", uci_quote(p.policy || 'src_dst_sticky')));
			push(lines, sprintf("\toption fallback %s", uci_quote(p.fallback || 'default')));
			push(lines, sprintf("\toption sticky_timeout %s", uci_quote(p.sticky_timeout || 600)));
			push(lines, sprintf("\toption overflow_pct %s", uci_quote(p.overflow_pct || 80)));
			push(lines, sprintf("\toption overflow_dir %s", uci_quote(p.overflow_dir || 'any')));
			push(lines, sprintf("\toption latency_hysteresis_ms %s", uci_quote(p.latency_hysteresis_ms || 5)));
			for (let m in (p.members || []))
				push(lines, sprintf("\tlist member %s", uci_quote(m)));
			push(lines, '');
		}
		for (let is in clean_cfg.ipsets) {
			push(lines, sprintf("config ipset %s", uci_quote(is.id)));
			push(lines, sprintf("\toption enabled %s", uci_quote(is.enabled !== false ? '1' : '0')));
			push(lines, sprintf("\toption name %s", uci_quote(is.name || is.id)));
			push(lines, sprintf("\toption family %s", uci_quote(is.family || 'ipv4')));
			for (let e in (is.entries || []))
				push(lines, sprintf("\tlist entry %s", uci_quote(e)));
			push(lines, '');
		}
		for (let r in clean_cfg.rules) {
			push(lines, render_rule_uci(r));
			push(lines, '');
		}
		if (length(ap_rules) > 0) {
			push(lines, '# --- Auto-Pilot Trial Recommendations (uncomment or import to pin) ---');
			for (let r in ap_rules) {
				push(lines, render_rule_uci(r));
				push(lines, '');
			}
		}
		return {
			ok: true,
			scope: 'full',
			format: 'uci',
			filename: 'airoha-multiwan-policy.uci',
			count: length(clean_cfg.pools) + length(clean_cfg.rules) + length(clean_cfg.ipsets),
			content: join('\n', lines)
		};
	}

	return {
		ok: true,
		scope: 'full',
		format: 'json',
		filename: 'airoha-multiwan-policy.json',
		count: length(clean_cfg.pools) + length(clean_cfg.rules) + length(clean_cfg.ipsets),
		content: sprintf('%.2J\n', clean_cfg)
	};
}

/**
 * Strictly validate an imported JSON policy/Auto-Pilot document before touching UCI.
 */
export function validate_import_json(raw_text, mode, existing_cfg) {
	let errors = [];
	let warnings = [];
	if (!raw_text || trim(raw_text) == '')
		return { ok: false, errors: ['Empty import payload'], warnings: [] };

	let doc = null;
	try {
		doc = json(raw_text);
	} catch (e) {
		return { ok: false, errors: ['Invalid JSON syntax: ' + ('' + e)], warnings: [] };
	}
	if (type(doc) != 'object')
		return { ok: false, errors: ['JSON root must be an object'], warnings: [] };

	let valid_svcs = {};
	for (let s in ((existing_cfg && existing_cfg.services) || [])) {
		if (topo.is_route_mode(s.mode))
			valid_svcs[s.id] = true;
	}
	let valid_pools = {};
	for (let p in ((existing_cfg && existing_cfg.pools) || []))
		valid_pools[p.id] = true;

	let imp_pools = [];
	if (mode == 'replace_policy' && type(doc.pools) == 'array') {
		for (let p in doc.pools) {
			let pid = topo.valid_id(p && p.id);
			if (!pid) {
				push(errors, sprintf('Invalid pool id: %s', '' + (p ? p.id : '')));
				continue;
			}
			let pol = (index(topo.VALID_POOL_POLICIES, p.policy || 'src_dst_sticky') >= 0) ? (p.policy || 'src_dst_sticky') : 'src_dst_sticky';
			let mems = [];
			for (let m in topo.as_list(p.members || p.member)) {
				let parts = split(trim('' + m), ':');
				if (length(parts) >= 1 && topo.valid_id(parts[0]))
					push(mems, sprintf('%s:%d:%d', parts[0], topo.clamp_int(parts[1], 1, 1000, 10), topo.clamp_int(parts[2], 1, 100, 1)));
			}
			if (length(mems) == 0) {
				push(warnings, sprintf('Skipped pool %s with no valid members', pid));
				continue;
			}
			valid_pools[pid] = true;
			push(imp_pools, {
				id: pid,
				enabled: topo.is_truthy(p.enabled ?? '1'),
				name: trim('' + (p.name || pid)),
				policy: pol,
				fallback: (p.fallback == 'unreachable') ? 'unreachable' : 'default',
				sticky_timeout: topo.clamp_int(p.sticky_timeout, 30, 86400, 600),
				overflow_pct: topo.clamp_int(p.overflow_pct, 30, 98, 80),
				overflow_dir: (index(topo.VALID_OVERFLOW_DIRS, p.overflow_dir || 'any') >= 0) ? (p.overflow_dir || 'any') : 'any',
				latency_hysteresis_ms: topo.clamp_int(p.latency_hysteresis_ms, 1, 500, 5),
				members: mems
			});
		}
	}

	let imp_ipsets = [];
	if (mode == 'replace_policy' && type(doc.ipsets) == 'array') {
		for (let is in doc.ipsets) {
			let isid = topo.valid_id(is && is.id);
			if (!isid) {
				push(errors, sprintf('Invalid ipset id: %s', '' + (is ? is.id : '')));
				continue;
			}
			let fam = (is.family == 'ipv6') ? 'ipv6' : 'ipv4';
			let entries = [];
			for (let e in topo.as_list(is.entries || is.entry)) {
				let v = (fam == 'ipv6') ? topo.valid_ipv6_cidr(e) : topo.valid_ipv4_cidr(e);
				if (v)
					push(entries, v);
			}
			push(imp_ipsets, {
				id: isid,
				enabled: topo.is_truthy(is.enabled ?? '1'),
				name: trim('' + (is.name || isid)),
				family: fam,
				entries: entries
			});
		}
	}

	let raw_rules = (type(doc.rules) == 'array') ? doc.rules
		: ((type(doc.autopilot_rules) == 'array') ? doc.autopilot_rules : []);
	let imp_rules = [];
	for (let r in raw_rules) {
		if (type(r) != 'object')
			continue;
		let rid = topo.valid_id(r.id);
		if (!rid) {
			push(errors, sprintf('Invalid rule id: %s', '' + (r.id ?? '')));
			continue;
		}
		let tgt = trim('' + (r.target ?? ''));
		let pm = match(tgt, /^pool:([a-z][a-z0-9_]{0,19})$/);
		if (pm) {
			if (!exists(valid_pools, pm[1]))
				push(warnings, sprintf('Rule %s targets unknown pool %s', rid, pm[1]));
		} else if (!exists(valid_svcs, tgt)) {
			push(warnings, sprintf('Rule %s targets WAN %s (not currently configured)', rid, tgt));
		}
		let clean_doms = [];
		for (let d in topo.as_list(r.match_domains)) {
			let vd = catalog_mod.valid_domain(d);
			if (vd)
				push(clean_doms, vd);
		}
		let clean_apps = [];
		for (let a in topo.as_list(r.match_apps)) {
			let va = lc(trim('' + a));
			if (match(va, /^[a-z0-9_.-]{1,48}$/))
				push(clean_apps, va);
		}
		let clean_cats = [];
		for (let c in topo.as_list(r.match_app_cat)) {
			let vc = lc(trim('' + c));
			if (match(vc, /^[a-z0-9_.-]{1,32}$/))
				push(clean_cats, vc);
		}
		let misp = lc(trim('' + (r.match_isp ?? '')));
		if (misp != '' && index(topo.VALID_ISPS, misp) < 0)
			misp = '';

		push(imp_rules, {
			id: rid,
			enabled: topo.is_truthy(r.enabled ?? '1'),
			name: trim('' + (r.name || rid)),
			family: (index(['ipv4', 'ipv6', 'both'], r.family || 'both') >= 0) ? (r.family || 'both') : 'both',
			in_port: trim('' + (r.in_port ?? '')),
			src_ip: trim('' + (r.src_ip ?? '')),
			src_mac: trim('' + (r.src_mac ?? '')),
			proto: (index(['any', 'tcp', 'udp', 'tcpudp', 'icmp'], r.proto || 'any') >= 0) ? (r.proto || 'any') : 'any',
			dst_port: trim('' + (r.dst_port ?? '')),
			dst_ip: trim('' + (r.dst_ip ?? '')),
			dst_ipset: trim('' + (r.dst_ipset ?? '')),
			match_app_cat: clean_cats,
			match_apps: clean_apps,
			match_domains: clean_doms,
			match_isp: misp,
			split_dns: topo.is_truthy(r.split_dns ?? '1'),
			dom_timeout: topo.clamp_int(r.dom_timeout, 60, 86400, 1800),
			match_p2p: topo.is_truthy(r.match_p2p ?? '0'),
			target: tgt,
			sticky: topo.is_truthy(r.sticky ?? '1'),
			on_offline: (r.on_offline == 'reject') ? 'reject' : 'fallback'
		});
	}

	if (length(imp_pools) == 0 && length(imp_rules) == 0 && length(imp_ipsets) == 0)
		push(errors, 'No valid pools, rules, or ipsets found in JSON');

	return {
		ok: length(errors) == 0,
		errors: errors,
		warnings: warnings,
		pools: imp_pools,
		rules: imp_rules,
		ipsets: imp_ipsets,
		default_pool: (doc.global && doc.global.default_pool) ? trim('' + doc.global.default_pool) : ''
	};
}

/**
 * Compile a consumer-friendly Scene Mode preset into clean underlying pools, P2P
 * aggregation synergy, and scene_* ISP/low-latency rules without touching user custom rules.
 */
export function build_scene_preset_plan(req, raw_cfg) {
	let preset = lc(trim('' + ((req && req.preset) || 'smart_agg')));
	if (index(topo.VALID_SCENE_PRESETS, preset) < 0 || preset == 'custom')
		return { ok: false, error: 'Unsupported scene preset: ' + preset };

	let svcs = [];
	for (let s in ((raw_cfg && raw_cfg.services) || [])) {
		if (s.enabled && topo.is_route_mode(s.mode) && s.defaultroute !== false)
			push(svcs, s);
	}
	if (length(svcs) == 0)
		return { ok: false, error: 'No enabled routed WAN services found. Configure WAN services first.' };

	let weights_in = (req && type(req.weights) == 'object') ? req.weights : {};
	let primary_wan = trim('' + ((req && req.primary_wan) || svcs[0].id));
	let isp_map = (req && type(req.isp_map) == 'object') ? req.isp_map : {};
	let ov_pct = topo.clamp_int(req ? req.overflow_pct : 80, 30, 98, 80);
	let p2p_en = (req && req.p2p_accel != null) ? !!req.p2p_accel : (preset == 'smart_agg' || preset == 'isp_direct');

	let main_members = [];
	let p2p_members = [];
	for (let i = 0; i < length(svcs); i++) {
		let s = svcs[i];
		let w = topo.clamp_int(weights_in[s.id] ?? s.weight ?? 1, 1, 100, 1);
		let pr = 10;
		if (preset == 'active_standby' || preset == 'overflow_auto') {
			pr = (s.id == primary_wan) ? 10 : (20 + i * 10);
		} else {
			pr = 10;
		}
		push(main_members, sprintf('%s:%d:%d', s.id, pr, w));
		push(p2p_members, sprintf('%s:10:%d', s.id, w));
	}

	let main_policy = 'src_dst_sticky';
	let main_name = 'Smart Balanced Pool';
	if (preset == 'gaming_lowlat') {
		main_policy = 'lowest_latency';
		main_name = 'Low-Latency Gaming Pool';
	} else if (preset == 'active_standby') {
		main_policy = 'failover';
		main_name = 'Active-Standby Failover Pool';
	} else if (preset == 'overflow_auto') {
		main_policy = 'overflow';
		main_name = 'Primary Overflow Pool';
	} else if (preset == 'isp_direct') {
		main_policy = 'src_dst_sticky';
		main_name = 'ISP Direct + Smart Fallback Pool';
	}

	let pools = [
		{
			id: 'main_pool',
			enabled: true,
			name: main_name,
			policy: main_policy,
			fallback: 'default',
			sticky_timeout: 600,
			overflow_pct: ov_pct,
			overflow_dir: 'any',
			latency_hysteresis_ms: 5,
			members: main_members
		}
	];

	let p2p_pool_id = '';
	if (p2p_en && length(svcs) >= 2) {
		p2p_pool_id = 'p2p_agg_pool';
		push(pools, {
			id: p2p_pool_id,
			enabled: true,
			name: 'P2P & Download Aggregation Pool',
			policy: 'per_conn',
			fallback: 'default',
			sticky_timeout: 300,
			overflow_pct: 80,
			overflow_dir: 'any',
			latency_hysteresis_ms: 5,
			members: p2p_members
		});
	}

	let scene_rules = [];
	if (preset == 'isp_direct') {
		let isp_names = { ct: 'China Telecom', cu: 'China Unicom', cm: 'China Mobile', cernet: 'CERNET' };
		let seen_isp = {};
		for (let s in svcs) {
			let isp = lc(trim('' + (isp_map[s.id] || '')));
			if (isp != '' && exists(isp_names, isp) && !exists(seen_isp, isp)) {
				seen_isp[isp] = true;
				push(scene_rules, {
					id: 'scene_isp_' + isp,
					enabled: true,
					name: 'Scene: ' + isp_names[isp] + ' -> ' + (s.name || s.id),
					family: 'ipv4',
					proto: 'any',
					match_isp: isp,
					target: s.id,
					sticky: true,
					split_dns: true,
					on_offline: 'fallback'
				});
			}
		}
	} else if (preset == 'gaming_lowlat') {
		push(scene_rules, {
			id: 'scene_game_ll',
			enabled: true,
			name: 'Scene: Games Low-Latency Priority',
			family: 'both',
			proto: 'any',
			match_app_cat: ['game'],
			target: 'pool:main_pool',
			sticky: true,
			split_dns: true,
			on_offline: 'fallback'
		});
	}

	return {
		ok: true,
		preset: preset,
		global_patch: {
			scene_preset: preset,
			default_pool: 'main_pool',
			p2p_accel_enabled: (p2p_pool_id != '') ? '1' : '0',
			p2p_accel_pool: p2p_pool_id,
			recover_failback: (req && req.recover_failback != null) ? (req.recover_failback ? '1' : '0') : '1'
		},
		pools: pools,
		scene_rules: scene_rules,
		replace_rule_prefix: 'scene_'
	};
}
