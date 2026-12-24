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

export function plan_flow_gate(doc, v4, v6, txid) {
	if (txid != null && (type(txid) != 'string' || !match(txid,/^[0-9a-f]{32}$/)))
		return err('Invalid transaction ID');
	let tag4=TAG4+(txid==null?'':'-'+txid), tag6=TAG6+(txid==null?'':'-'+txid);
	let a4 = normalize_addresses(v4, 4), a6 = normalize_addresses(v6, 6);
	if (a4 == null || a6 == null || !(length(a4) + length(a6)))
		return err('Invalid or empty explicit managed host addresses');
	let flows = routed_flow_rules(doc);
	if (flows == null || length(flows) != 1 || !exact_original(flows[0]))
		return err('Expected one exact unmodified fw4 routed flow-add rule');
	let h = flows[0].handle;
	return {
		ok: true, ready: false, handle: h,
		ipv4: a4, ipv6: a6, txid, tag4, tag6,
		requires_existing_ct_verification: true,
		reason: 'Plan only; existing conntrack, software and hardware offload not verified',
		batch: sprintf('insert rule inet fw4 forward position %d %s\nreplace rule inet fw4 forward handle %d %s\n', h,rule(6,a6,tag6),h,rule(4,a4,tag4))
	};
}

/* A future transaction controller must supply a freshly random 128-bit txid,
 * trusted saved plan and current exact chain under the same firewall lock.
 * Default preview tags are intentionally NON-restorable. The routine emits a
 * batch only; never executes it or restores by tag/handle alone. */
function eq_keys(obj,wanted) {
	if(type(obj)!='object') return false;
	let actual=sort(keys(obj));
	return length(actual)==length(wanted) && join(',',actual)==join(',',sort(wanted));
}
function match_nfproto(expr,fam) {
	return eq_keys(expr,['match']) && eq_keys(expr.match,['left','op','right']) &&
		expr.match.op=='==' && eq_keys(expr.match.left,['meta']) &&
		eq_keys(expr.match.left.meta,['key']) && expr.match.left.meta.key=='nfproto' &&
		expr.match.right=='ipv'+fam;
}
function match_addr(expr,family,dir,addresses) {
	if (!eq_keys(expr,['match']) || !eq_keys(expr.match,['left','op','right']) ||
	    expr.match.op!='!=' || !eq_keys(expr.match.left,['ct'])) return false;
	let ct=expr.match.left.ct;
	if(!eq_keys(ct,['key','family','dir']) || ct.key!='saddr' ||
	   ct.family!=(family==4?'ip':'ip6') || ct.dir!=dir) return false;
	let raw=expr.match.right, set;
	if(type(raw)=='string') set=[raw];
	else if(eq_keys(raw,['set']) && type(raw.set)=='array') set=raw.set;
	else return false;
	let parsed=normalize_addresses(set,family);
	return parsed!=null && length(parsed)==length(addresses) &&
		join(',',parsed)==join(',',addresses);
}
function exact_scoped(r,family,addresses,tag) {
	if(type(r)!='object' || type(r.handle)!='int' || r.handle<1 ||
	   r.comment!=tag || type(r.expr)!='array' ||
	   length(r.expr)!=(length(addresses)?5:3) || !match_nfproto(r.expr[0],family))
		return false;
	if(length(addresses) && (!match_addr(r.expr[1],family,'original',addresses) ||
	    !match_addr(r.expr[2],family,'reply',addresses))) return false;
	return exact_original({handle:r.handle,expr:slice(r.expr,-2)});
}
export function plan_restore_gate(doc, saved) {
	if(type(saved)!='object' || saved.ok!=true || type(saved.txid)!='string' ||
	   !match(saved.txid,/^[0-9a-f]{32}$/) ||
	   saved.tag4!=TAG4+'-'+saved.txid || saved.tag6!=TAG6+'-'+saved.txid ||
	   type(saved.handle)!='int' || saved.handle<1)
		return err('No trusted transaction-specific original rule plan');
	let a4=normalize_addresses(saved.ipv4,4), a6=normalize_addresses(saved.ipv6,6);
	if(a4==null || a6==null || !(length(a4)+length(a6))) return err('Invalid saved scope');
	let flows=routed_flow_rules(doc);
	if(flows==null || length(flows)!=2 ||
	   !exact_scoped(flows[0],6,a6,saved.tag6) ||
	   !exact_scoped(flows[1],4,a4,saved.tag4) ||
	   flows[1].handle!=saved.handle || flows[0].handle==flows[1].handle)
		return err('Scoped rules do not exactly match saved transaction');
	/* Verify adjacency in the actual chain; reject unrelated rule inserted
	 * between the two newly generated flow-admission rules. */
	let chain=[];
	for(let item in doc.nftables) {
		let r=item.rule;
		if(type(r)=='object' && r.family=='inet' && r.table=='fw4' && r.chain=='forward')
			push(chain,r);
	}
	let prev=-1,next=-1,tag4_count=0,tag6_count=0;
	for(let i=0;i<length(chain);i++) {
		if(chain[i].comment==saved.tag4) tag4_count++;
		if(chain[i].comment==saved.tag6) tag6_count++;
		if(chain[i].handle==flows[0].handle) { if(prev>=0)return err('duplicate handle');prev=i; }
		if(chain[i].handle==flows[1].handle) { if(next>=0)return err('duplicate handle');next=i; }
	}
	if(tag4_count!=1 || tag6_count!=1 || prev<0 || next!=prev+1) return err('Scoped rule pair no longer adjacent');
	return {ok:true,ready:false,requires_current_generation_and_lock:true,
		batch:sprintf('replace rule inet fw4 forward handle %d meta l4proto { tcp, udp } flow add @ft\ndelete rule inet fw4 forward handle %d\n',flows[1].handle,flows[0].handle),
		reason:'Rollback plan only; require trusted saved transaction, live generation recheck, nft -c and serialized commit'};
}
