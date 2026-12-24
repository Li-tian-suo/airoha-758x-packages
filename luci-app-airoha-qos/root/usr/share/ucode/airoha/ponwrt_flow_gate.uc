// SPDX-License-Identifier: GPL-2.0-only
'use strict';

/* Pure scoped flow-add planner. Does not execute nft or prove that old
 * software/PPE entries are removed. Explicit host addresses only. */
export const TAG4 = 'ponwrt-qos-compat-v4';
export const TAG6 = 'ponwrt-qos-compat-v6';
function err(reason) { return { ok: false, reason, ready: false }; }

function ipv4(s) {
	if (type(s) != 'string' || !match(s, /^([0-9]{1,3}\.){3}[0-9]{1,3}$/))
		return null;
	let oct = split(s, '.'), nums = [];
	for (let v in oct) {
		let n = int(v);
		if (n > 255 || (length(v) > 1 && substr(v, 0, 1) == '0'))
			return null;
		push(nums, n);
	}
	if (nums[0] == 0 || nums[0] == 127 || nums[0] >= 224 ||
	    (nums[0] == 169 && nums[1] == 254))
		return null;
	return join('.', nums);
}

function ipv6(s) {
	if (type(s) != 'string' || !match(s, /^[0-9a-fA-F:]+$/) || length(s) > 39)
		return null;
	let halves = split(lc(s), '::');
	if (length(halves) > 2)
		return null;
	let left = halves[0] == '' ? [] : split(halves[0], ':');
	let right = length(halves) == 2 && halves[1] != '' ? split(halves[1], ':') : [];
	let n = length(left) + length(right);
	if ((length(halves) == 1 && n != 8) || (length(halves) == 2 && n >= 8))
		return null;
	let groups = [];
	for (let v in left) {
		if (!match(v, /^[0-9a-f]{1,4}$/))
			return null;
		push(groups, hex(v));
	}
	if (length(halves) == 2)
		for (let i = n; i < 8; i++) push(groups, 0);
	for (let v in right) {
		if (!match(v, /^[0-9a-f]{1,4}$/))
			return null;
		push(groups, hex(v));
	}
	/* Only globally routed unicast (2000::/3) or ULA (fc00::/7). */
	if (length(groups) != 8 || !((groups[0] & 0xe000) == 0x2000 ||
	    (groups[0] & 0xfe00) == 0xfc00))
		return null;
	let normalized = [];
	for (let v in groups) push(normalized, sprintf('%x', v));
	return join(':', normalized);
}

export function normalize_addresses(items, family) {
	if (type(items) != 'array' || length(items) > 64 || (family != 4 && family != 6))
		return null;
	let out = [];
	for (let item in items) {
		let a = family == 4 ? ipv4(item) : ipv6(item);
		if (a == null)
			return null;
		if (index(out, a) < 0)
			push(out, a);
	}
	return sort(out);
}

function exact_original(r) {
	if (type(r) != 'object' || type(r.handle) != 'int' || r.handle < 1 ||
	    r.comment != null || type(r.expr) != 'array' || length(r.expr) != 2)
		return false;
	let a = r.expr[0], b = r.expr[1];
	if (type(a) != 'object' || length(keys(a)) != 1 ||
	    type(a.match) != 'object' || length(keys(a.match)) != 3 ||
	    a.match.op != '==' || type(a.match.left) != 'object' ||
	    length(keys(a.match.left)) != 1 || type(a.match.left.meta) != 'object' ||
	    length(keys(a.match.left.meta)) != 1 || a.match.left.meta.key != 'l4proto' ||
	    type(a.match.right) != 'object' || length(keys(a.match.right)) != 1 ||
	    type(a.match.right.set) != 'array' || length(a.match.right.set) != 2 ||
	    index(a.match.right.set, 'tcp') < 0 || index(a.match.right.set, 'udp') < 0)
		return false;
	return type(b) == 'object' && length(keys(b)) == 1 &&
	       type(b.flow) == 'object' && length(keys(b.flow)) == 2 &&
	       b.flow.op == 'add' && b.flow.flowtable == '@ft';
}

function routed_flow_rules(doc) {
	if (type(doc) != 'object' || type(doc.nftables) != 'array')
		return null;
	let result = [];
	for (let item in doc.nftables) {
		let r = item.rule;
		if (type(r) != 'object' || r.family != 'inet' || r.table != 'fw4' || r.chain != 'forward')
			continue;
		if (type(r.expr) != 'array')
			return null;
		for (let e in r.expr) if (type(e) == 'object' && e.flow != null) {
			push(result, r);
			break;
		}
	}
	return result;
}

function rule(fam, items, tag) {
	let text = sprintf('meta nfproto ipv%d', fam);
	if (length(items)) {
		let ip = fam == 4 ? 'ip' : 'ip6';
		let aset = '{ ' + join(', ', items) + ' }';
		text += sprintf(' ct original %s saddr != %s ct reply %s saddr != %s', ip, aset, ip, aset);
	}
	return text + ' meta l4proto { tcp, udp } flow add @ft comment "' + tag + '"';
}

export function plan_flow_gate(doc, v4, v6) {
	let a4 = normalize_addresses(v4, 4), a6 = normalize_addresses(v6, 6);
	if (a4 == null || a6 == null || !(length(a4) + length(a6)))
		return err('Invalid or empty explicit managed host addresses');
	let flows = routed_flow_rules(doc);
	if (flows == null || length(flows) != 1 || !exact_original(flows[0]))
		return err('Expected one exact unmodified fw4 routed flow-add rule');
	let h = flows[0].handle;
	return {
		ok: true, ready: false, handle: h,
		ipv4: a4, ipv6: a6,
		requires_existing_ct_verification: true,
		reason: 'Plan only; existing conntrack, software and hardware offload not verified',
		batch: sprintf('insert rule inet fw4 forward position %d %s\nreplace rule inet fw4 forward handle %d %s\n', h,rule(6,a6,TAG6),h,rule(4,a4,TAG4))
	};
}
