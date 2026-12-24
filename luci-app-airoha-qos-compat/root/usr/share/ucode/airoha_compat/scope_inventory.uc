// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { normalize_addresses } from 'airoha_compat.ponwrt_flow_gate';

function valid_mac(s) {
	return type(s)=='string' && match(s, /^([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}$/) &&
		s!='00:00:00:00:00:00' && !(hex(substr(s,0,2)) & 1);
}
function addr(s) {
	let family=index(s, ':')>=0 ? 6 : 4;
	let a=normalize_addresses([s],family);
	return a ? { ip:a[0], family } : null;
}

/* Neighbours describe an observed snapshot, not all IPv6 privacy addresses.
 * Live leases are corroboration only; absent/conflicting neighbour data never
 * silently becomes a scope. No hostname or connection destinations returned. */
export function inventory(neigh, leases, now) {
	let hosts={}, owners={}, skipped=0;
	if (type(neigh)!='string' || type(leases)!='string' || length(neigh)>262144 || length(leases)>262144)
		return {ok:false, reason:'Inventory unavailable or oversized', devices:[], complete:false};
	function record(mac,a,source) {
		if (!exists(hosts,mac)) hosts[mac]={mac,ipv4:[],ipv6:[],lease_ipv4:[]};
		if (!exists(owners,a.ip)) owners[a.ip]={};
		owners[a.ip][mac]=true;
		let h=hosts[mac], list=source=='lease' ? h.lease_ipv4 : a.family==4 ? h.ipv4 : h.ipv6;
		if (index(list,a.ip)<0) push(list,a.ip);
	}
	for (let line in split(neigh,'\n')) {
		let f=split(trim(line), /\s+/), i=index(f,'lladdr');
		if (i<0 || !valid_mac(f[i+1]) || index(f,'FAILED')>=0 || index(f,'INCOMPLETE')>=0)
			continue;
		let a=addr(f[0]||'');
		if (!a) continue;
		if (index(f,'dev')>=0 && f[index(f,'dev')+1]!='br-lan') { skipped++; continue; }
		if (index(f,'REACHABLE')<0 && index(f,'STALE')<0 && index(f,'DELAY')<0 &&
		    index(f,'PROBE')<0 && index(f,'PERMANENT')<0) { skipped++; continue; }
		record(lc(f[i+1]),a,'neighbor');
	}
	for (let line in split(leases,'\n')) {
		let f=split(trim(line), /\s+/);
		if (length(f)<3 || !match(f[0],/^[0-9]+$/) || !valid_mac(f[1])) continue;
		let expiry=int(f[0]), a=addr(f[2]);
		if (!a || a.family!=4 || (expiry!=0 && expiry<=now)) continue;
		record(lc(f[1]),a,'lease');
	}
	let devices=[];
	for (let mac in sort(keys(hosts))) {
		let h=hosts[mac];
		h.ipv4=sort(h.ipv4); h.ipv6=sort(h.ipv6); h.lease_ipv4=sort(h.lease_ipv4);
		h.conflicts=[]; h.unconfirmed_lease=[];
		for(let a in [...h.ipv4,...h.ipv6,...h.lease_ipv4])
			if(length(keys(owners[a]))>1 && index(h.conflicts,a)<0) push(h.conflicts,a);
		for(let a in h.lease_ipv4)
			if(index(h.ipv4,a)<0) push(h.unconfirmed_lease,a);
		h.previewable=!!(length(h.ipv4)+length(h.ipv6)) && !length(h.conflicts) && !length(h.unconfirmed_lease);
		push(devices,h);
	}
	if(length(devices)>256) return {ok:false,reason:'Too many observed devices',devices:[],complete:false};
	return {ok:true,devices,complete:false,skipped,
		reason:'Observed br-lan snapshot only; IPv6 privacy addresses and existing CT/PPE must be checked before enforcement'};
}
