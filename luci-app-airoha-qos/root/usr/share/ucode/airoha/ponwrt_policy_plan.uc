// SPDX-License-Identifier: GPL-2.0-only
'use strict';

import * as hw from 'airoha.qos_hw';
import * as qos from 'airoha.qos';
import { plan_flow_gate } from 'airoha.ponwrt_flow_gate';

/* Offline preview of ONE explicit managed-host/domain-based app policer.
 * Reuse the upstream group allocator and full catalog compiler.
 * Do not turn port-only signatures into app policies; generic ports are not identity. */
function err(reason) { return { ok: false, ready: false, reason }; }
function rates_ok(n) {
	return type(n) == 'int' && n >= 0 && n <= 10000000;
}
function overlap(a,b) {
	return a == b || (length(a)>length(b) && substr(a,length(a)-length(b)-1) == '.'+b) ||
	       (length(b)>length(a) && substr(b,length(b)-length(a)-1) == '.'+a);
}

export function preview_scoped_app_rate(doc, addresses4, addresses6, catalog, oaf, app_ids, ul, dl, txid) {
	let gate = plan_flow_gate(doc, addresses4, addresses6, txid);
	if (!gate.ok)
		return err(gate.reason);
	if (!rates_ok(ul) || !rates_ok(dl) || !(ul || dl))
		return err('Rate must be an integer in 0..10000000 kbps, at least one nonzero');
	if (type(catalog) != 'object' || type(catalog.by_id) != 'object' ||
	    type(catalog.apps) != 'array' || type(app_ids) != 'array' ||
	    !length(app_ids) || length(app_ids) > 16)
		return err('Require 1..16 exact catalog app IDs');

	let selected = {}, domains = {}, selected_ids = [], omitted_ports = 0;
	for (let id in app_ids) {
		if (type(id) != 'string' || !match(id, /^[a-zA-Z0-9_]+$/) || !exists(catalog.by_id,id))
			return err('Unknown application ID');
		if (exists(selected,id)) continue;
		selected[id] = true; push(selected_ids,id);
		let app = catalog.by_id[id], count = 0;
		for (let raw in (app.domains || [])) {
			let d = hw.normalize_domain(raw);
			if (d != null) { domains[d] = true; count++; }
		}
		if (!count) return err('Port-only app: no named domain evidence for scoped application limit');
		omitted_ports += length(app.tcp || []) + length(app.udp || []);
	}
	let ds = sort(keys(domains));
	if (!length(ds) || length(ds) > 1024)
		return err('Named-domain policy exceeds preview capacity');
	/* Refuse domains shared with an unselected app rather than silently
	 * enforcing on an ambiguous label. Alias apps can be selected together. */
	let conflicts = [];
	for (let app in catalog.apps) {
		if (exists(selected, app.id)) continue;
		for (let raw in (app.domains || [])) {
			let other = hw.normalize_domain(raw);
			if (other == null) continue;
			for (let d in ds)
				if (overlap(d, other))
					push(conflicts, {domain:d, other_id:app.id});
		}
	}
	if (length(conflicts))
		return { ok:false, ready:false, reason:'Ambiguous shared domain suffix', conflicts:slice(conflicts,0,32) };

	let limit = {
		id:'ponwrt_scope_demo', name:'PonWrtScopedRate', enabled:'1',
		match_type:'domain', action:'limit', domains:ds,
		ul_kbps:ul, dl_kbps:dl, schedule_enabled:'0'
	};
	let compiled = qos.build_dpi_rules_payload(true, [], catalog, oaf || '', [], true, {}, [limit], null, null);
	let ap = compiled.audit_plan || {};
	let group = (ap.limit_to_grp || {})[limit.id] || 0;
	let rate = (ap.rates || {})[''+group];
	if (group < 11 || group > 24 || !rate || rate.ul_kbps != ul || rate.dl_kbps != dl || ap.has_blocks)
		return err('Upstream group allocation or rate bounds cannot be proven');

	let seen = {}, scoped_lines = ['begin'];
	for (let line in split(compiled.payload || '', '\n')) {
		let f = split(line, ' ');
		if (length(f)<2) continue;
		let grp = +f[length(f)-1];
		if (grp != group) continue;
		if (f[0]=='sig' || f[0]=='bsig' || f[0]=='bdom')
			return err('Unexpected non-domain rule in selected rate group');
		if (f[0]!='dom' || length(f)!=6 || !exists(domains,f[4]))
			return err('Unexpected selected group rule');
		if (!exists(seen,f[4])) push(scoped_lines,line);
		seen[f[4]]=true;
	}
	if (length(keys(seen)) != length(ds))
		return err('Some selected domains missing from compiled group');
	return {
		ok:true, ready:false, scope:gate,
		reason:'Preview only; verify existing CT/PPE offload, complete device addresses and physical metering before activation',
		app_ids:selected_ids, domains:ds, omitted_port_only_selectors:omitted_ports,
		group, rate, payload:join('\n',[...scoped_lines,'commit'])+'\n', warnings:compiled.warnings || [],
		coverage:'Named domain matches only; no claim of complete application coverage'
	};
}
