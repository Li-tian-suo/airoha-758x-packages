// SPDX-License-Identifier: GPL-2.0-or-later
// Pure health-probe parser, failover/overflow/latency hysteresis & ring-buffer module for AN7581 Multi-WAN trackd.
'use strict';

export const MAX_EVENTS = 64;
export const MAX_TELEMETRY_SAMPLES = 60;

/**
 * Parse BusyBox / iputils ping stdout for latency (ms) and packet loss (%).
 * Uses strictly POSIX ERE patterns compatible with OpenWrt ucode.
 */
export function parse_ping_output(text, rc) {
	let ok = (rc === 0);
	let latency_ms = null;
	let loss_pct = ok ? 0 : 100;

	if (text && text != '') {
		let lm = match(text, /time=([0-9]+(\.[0-9]+)?)[ \t]*ms/);
		if (lm)
			latency_ms = int((+lm[1]) * 10 + 0.5) / 10.0;
		let pm = match(text, /([0-9]+)%[ \t]+packet[ \t]+loss/);
		if (pm)
			loss_pct = int(pm[1]);
		if (rc == null)
			ok = (loss_pct < 100 && latency_ms != null);
	}

	return {
		ok: ok,
		latency_ms: latency_ms,
		loss_pct: loss_pct
	};
}

/**
 * Split host[:port] for TCP probe target.
 */
export function parse_tcp_target(target) {
	let s = trim('' + (target ?? ''));
	let m = match(s, /^([a-zA-Z0-9.-]+):([0-9]+)$/);
	if (m)
		return { host: m[1], port: int(m[2]) };
	return { host: s, port: 443 };
}

/**
 * Evaluate one probe round for a WAN service with failover hysteresis, rolling loss/latency
 * degraded detection, and fake-up hardware flow eviction.
 */
export function evaluate_wan_sample(prev, sample, opts) {
	let o = opts || {};
	let down_th = (o.down_threshold && o.down_threshold > 0) ? o.down_threshold : 3;
	let up_th = (o.up_threshold && o.up_threshold > 0) ? o.up_threshold : 2;
	let deg_loss_th = (o.degraded_loss_pct && o.degraded_loss_pct > 0) ? o.degraded_loss_pct : 20;
	let deg_lat_th = (o.degraded_latency_ms != null) ? int(o.degraded_latency_ms) : 0;
	let now = o.now || 0;

	let cur = prev || {
		status: 'unknown',
		fail_streak: 0,
		ok_streak: 0,
		latency_ms: null,
		ewma_latency_ms: null,
		loss_pct: 0,
		loss_hist: [],
		last_change: now
	};

	let hist = (type(cur.loss_hist) == 'array') ? [...cur.loss_hist] : [];
	let cur_loss = sample.loss_pct != null ? sample.loss_pct : (sample.ok ? 0 : 100);
	push(hist, cur_loss);
	while (length(hist) > 5)
		shift(hist);
	let loss_sum = 0;
	for (let v in hist)
		loss_sum += v;
	let rolling_loss = length(hist) > 0 ? int((loss_sum / length(hist)) + 0.5) : cur_loss;

	let ewma_lat = cur.ewma_latency_ms;
	if (sample.latency_ms != null) {
		if (ewma_lat == null)
			ewma_lat = sample.latency_ms;
		else
			ewma_lat = int(((ewma_lat * 0.7) + (sample.latency_ms * 0.3)) * 10 + 0.5) / 10.0;
	}

	let next = {
		status: cur.status,
		fail_streak: cur.fail_streak || 0,
		ok_streak: cur.ok_streak || 0,
		latency_ms: sample.latency_ms,
		ewma_latency_ms: ewma_lat,
		loss_pct: rolling_loss,
		loss_hist: hist,
		last_change: cur.last_change || now
	};

	let prev_effective_up = (cur.status != 'offline');
	let prev_degraded = (cur.status == 'degraded');
	let event = null;
	let evict_hw = false;
	let route_changed = false;

	if (!sample.link_up) {
		next.fail_streak = down_th;
		next.ok_streak = 0;
		next.latency_ms = null;
		next.loss_pct = 100;
		next.status = 'offline';
		if (prev_effective_up && cur.status != 'unknown') {
			next.last_change = now;
			route_changed = true;
			evict_hw = true;
			event = { ts: now, event: 'offline', detail: 'Interface link down' };
		} else if (cur.status == 'unknown') {
			next.last_change = now;
			route_changed = true;
			event = { ts: now, event: 'offline', detail: 'Interface initially down' };
		}
		return { state: next, route_changed: route_changed, evict_hw: evict_hw, event: event };
	}

	if (!sample.ok) {
		next.fail_streak = (cur.fail_streak || 0) + 1;
		next.ok_streak = 0;
		if (next.fail_streak >= down_th) {
			next.status = 'offline';
			if (prev_effective_up) {
				next.last_change = now;
				route_changed = true;
				/* Fake-up failover: link is still UP but upstream probes failed -> evict FE HW flows! */
				evict_hw = true;
				event = {
					ts: now,
					event: 'offline',
					detail: sprintf('Fake-up failover after %d consecutive probe failures', next.fail_streak)
				};
			}
		} else if (cur.status == 'online' || cur.status == 'unknown') {
			next.status = 'degraded';
			if (cur.status != 'degraded')
				event = {
					ts: now,
					event: 'degraded',
					detail: sprintf('Probe failure %d/%d', next.fail_streak, down_th)
				};
		}
		return { state: next, route_changed: route_changed, evict_hw: evict_hw, event: event };
	}

	/* Probe succeeded */
	next.fail_streak = 0;
	next.ok_streak = (cur.ok_streak || 0) + 1;

	let quality_degraded = (rolling_loss >= deg_loss_th) ||
		(deg_lat_th > 0 && ewma_lat != null && ewma_lat >= deg_lat_th);

	if (cur.status == 'offline') {
		if (next.ok_streak >= up_th) {
			/* Clear stale pre-recovery 100% loss history so recovered WAN returns cleanly to online. */
			next.loss_hist = [cur_loss];
			next.loss_pct = cur_loss;
			let auto_back = (o.recover_failback !== false);
			next.status = auto_back ? 'online' : 'standby';
			next.last_change = now;
			route_changed = auto_back;
			event = {
				ts: now,
				event: auto_back ? 'online' : 'standby',
				detail: sprintf(auto_back
					? 'Recovered after %d successful probes (%s ms)'
					: 'Recovered in standby (auto-failback off, %d probes, %s ms)',
					next.ok_streak,
					sample.latency_ms != null ? ('' + sample.latency_ms) : '-')
			};
		}
	} else if (cur.status == 'standby') {
		if (o.recover_failback !== false) {
			next.status = quality_degraded ? 'degraded' : 'online';
			next.last_change = now;
			route_changed = true;
		}
	} else {
		next.status = quality_degraded ? 'degraded' : 'online';
		if (cur.status == 'unknown') {
			next.last_change = now;
			event = { ts: now, event: next.status, detail: 'Initial probe healthy' };
		} else if (cur.status == 'degraded' && next.status == 'online') {
			route_changed = true;
			event = { ts: now, event: 'online', detail: 'Probe stabilized' };
		} else if (cur.status == 'online' && next.status == 'degraded') {
			route_changed = true;
			event = {
				ts: now,
				event: 'degraded',
				detail: sprintf('Quality degraded (loss=%d%%, ewma_rtt=%s ms) -> weight halved',
					rolling_loss, ewma_lat != null ? ('' + ewma_lat) : '-')
			};
		}
	}

	return { state: next, route_changed: route_changed, evict_hw: evict_hw, event: event };
}

/**
 * Hysteresis state machine for Bandwidth Overflow pools:
 * - Enters overflow after 2 consecutive samples >= threshold_pct.
 * - Exits overflow after 3 consecutive samples <= max(0, threshold_pct - 10).
 */
export function evaluate_overflow_state(prev, util_pct, threshold_pct) {
	let th = (threshold_pct && threshold_pct > 0) ? threshold_pct : 80;
	let exit_th = th > 10 ? (th - 10) : 0;
	let cur = prev || { active: false, high_streak: 0, low_streak: 0 };
	let next = {
		active: !!cur.active,
		high_streak: cur.high_streak || 0,
		low_streak: cur.low_streak || 0
	};
	let changed = false;
	let u = (util_pct != null) ? util_pct : 0;

	if (!next.active) {
		if (u >= th) {
			next.high_streak++;
			if (next.high_streak >= 2) {
				next.active = true;
				next.high_streak = 0;
				next.low_streak = 0;
				changed = true;
			}
		} else {
			next.high_streak = 0;
		}
	} else {
		if (u <= exit_th) {
			next.low_streak++;
			if (next.low_streak >= 3) {
				next.active = false;
				next.low_streak = 0;
				next.high_streak = 0;
				changed = true;
			}
		} else {
			next.low_streak = 0;
		}
	}

	return { state: next, changed: changed };
}

/**
 * Hysteresis selector for lowest_latency pools: avoids flapping when two WANs have similar RTT.
 */
export function evaluate_lowest_latency_choice(prev_svc, candidates, hyst_ms) {
	let hyst = (hyst_ms && hyst_ms > 0) ? hyst_ms : 5;
	let with_lat = filter(candidates || [], c => c && c.latency_ms != null);
	if (length(with_lat) == 0)
		return { active_svc: (candidates && length(candidates) > 0) ? candidates[0].service_id : null, changed: false };

	let best = with_lat[0];
	for (let c in with_lat) {
		if (c.latency_ms < best.latency_ms)
			best = c;
	}
	if (prev_svc) {
		for (let c in with_lat) {
			if (c.service_id == prev_svc && (c.latency_ms - best.latency_ms) <= hyst)
				return { active_svc: prev_svc, changed: false };
		}
	}
	return { active_svc: best.service_id, changed: best.service_id != prev_svc };
}

export function push_ring_sample(ring, sample, max_len) {
	let list = (type(ring) == 'array') ? [...ring] : [];
	let lim = max_len || MAX_TELEMETRY_SAMPLES;
	push(list, sample);
	while (length(list) > lim)
		shift(list);
	return list;
}

export function append_event(events, service_id, ev, max_events) {
	let list = events ? [...events] : [];
	if (!ev)
		return list;
	let lim = max_events || MAX_EVENTS;
	push(list, {
		ts: ev.ts || 0,
		service: service_id,
		event: ev.event,
		detail: ev.detail || ''
	});
	while (length(list) > lim)
		shift(list);
	return list;
}
