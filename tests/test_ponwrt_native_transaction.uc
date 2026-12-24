// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { check_only, run_bounded_test, recover } from 'airoha_compat.native_transaction';
import { load_app_catalog } from 'airoha_compat.qos_hw';
const catalog=load_app_catalog(ARGV[0]);
const TX='0123456789abcdef0123456789abcdef';
const OTHER='fedcba9876543210fedcba9876543210';
const boot='01234567-89ab-cdef-0123-456789abcdef';
const req={mac:'02:00:00:00:00:01',ipv4:['192.0.2.2'],ipv6:['2001:db8::2'],wan:'lan1',app_ids:['04056'],up_kbps:1000,down_kbps:768,seconds:10,accept_exact_snapshot:true};
let flow=[{match:{op:'==',left:{meta:{key:'l4proto'}},right:{set:['tcp','udp']}}},{flow:{op:'add',flowtable:'@ft'}}];
function assert(v,msg){if(!v)die(msg);}
function clone(o){return json(sprintf('%J',o));}
function rule(h,e,c){let r={family:'inet',table:'fw4',chain:'forward',handle:h,expr:e};if(c!=null)r.comment=c;return {rule:r};}
function doc(rules){
	return {nftables:[{chain:{family:'inet',table:'fw4',name:'forward',type:'filter',hook:'forward'}},{flowtable:{family:'inet',table:'fw4',name:'ft',hook:'ingress'}},...rules]};
}
function scoped(f,addr,tag,handle){
	let ip=f==4?'ip':'ip6', expr=[{match:{left:{meta:{key:'nfproto'}},op:'==',right:'ipv'+f}}];
	for(let dir in ['original','reply'])if(length(addr))
		push(expr,{match:{left:{ct:{key:'saddr',family:ip,dir}},op:'!=',right:length(addr)==1?addr[0]:{set:addr}}});
	return rule(handle,[...expr,...flow],tag);
}
function fixture(flags){
	let s={gen:202,owner:clone(req),doc:doc([rule(428,flow)]),j:null,mod:null,calls:[],ticks:0,ppe_calls:0};
	function call(x){push(s.calls,x);}
	if(flags.foreign_flow)push(s.doc.nftables,{rule:{family:'inet',table:'foreign',chain:'forward',handle:99,expr:flow}});
	if(flags.foreign_module)s.mod={present:true,txid:OTHER};
	if(flags.zero_generation)s.gen=0;
	function mkmod(q,t){return {present:true,txid:t,mac:q.mac,lan:'br-lan',wan:q.wan,ipv4:q.ipv4,ipv6:q.ipv6,pair_ready:true,armed:false,effective:false,
		identity_misses:0,dom_rules:0,sig_rules:0,audit_enabled:false,enabled:false,anti_bt:false,audit_dns:false};}
	let io={
		preflight:function(){return !flags.bad_target;},boot:function(){return boot;},
		owner:function(mac){
			if(flags.changed_owner&&s.mod&&s.mod.armed)return {...s.owner,mac:'02:00:00:00:00:02',previewable:true,lan:'br-lan'};
			return {...s.owner,previewable:true,lan:'br-lan'};
		},
		generation:function(){return s.gen;},ruleset:function(){return clone(s.doc);},
		check_batch:function(g,b){
			call('check');
			if(g!=s.gen)return false;
			if(flags.stale_check){s.gen++;return true;}
			return !flags.check_fail;
		},
		apply_batch:function(g,b){
			call('apply');
			if(g!=s.gen)return false;
			if(index(b,'insert rule')==0){
				assert(s.j!=null&&s.j.phase=='gate_attempt','write before journal');
				let z=s.j.scope;
				s.doc=doc([scoped(6,z.ipv6,z.tag6,999),scoped(4,z.ipv4,z.tag4,428)]);
				if(flags.partial_gate)s.doc.nftables=doc([scoped(4,z.ipv4,z.tag4,428)]).nftables;
				s.gen++;
				return !flags.ambiguous_apply;
			}
			assert(index(b,'replace rule inet fw4 forward handle 428')==0&&index(b,'delete rule inet fw4 forward handle 999')>0,'unexpected cleanup batch');
			s.doc=doc([rule(428,flow)]);s.gen++;return true;
		},
		ct:function(a){
			call('ct');return {complete:true,snapshot_only:true,original:{entries:1,software:flags.busy_ct?1:0,hardware:0},reply:{entries:1,software:0,hardware:0}};
		},
		ppe:function(mac,addresses){
			s.ppe_calls++;call('ppe');
			return {complete:!flags.unresolved_ppe,snapshot_only:true,banks:1,entries:2,matched_routed:0,matched_l2:0,matched_bound:0,matched_pending:0,unresolved:flags.unresolved_ppe?1:0};
		},
		module:function(){return s.mod?clone(s.mod):{present:false,legacy:false,unknown:false};},
		insmod:function(q,t){
			call('insmod');assert(s.j.phase=='module_attempt','load before journal');
			if(flags.load_fail)return false;
			s.mod=mkmod(q,t);return true;
		},
		write:function(node,payload){
			if(!s.mod)return false;
			call(node+':'+split(payload,'\n')[0]);
			if(node=='config'&&index(payload,'arm=')==0){
				assert(s.ppe_calls>=4&&s.j.phase=='arm_attempt','arm without snapshots/journal');
				s.mod.armed=true;s.mod.effective=true;return true;
			}
			if(node=='config'&&index(payload,'disarm=')==0){s.mod.armed=false;s.mod.effective=false;return true;}
			if(s.mod.armed)die('FIXTURE_MUTATION_WHILE_ARMED');
			if(node=='config'&&payload=='audit_enabled=1\n')s.mod.audit_enabled=true;
			if(node=='rules')for(let l in split(payload,'\n'))if(index(l,'dom ')==0)s.mod.dom_rules++;
			if(node=='group_stats')s.rate={ok:true,group:11,active_rates:1,hw_acnt:0,up:1000,down:768,ul_pkts:10,dl_pkts:20,ul_bytes:100,dl_bytes:200,ul_drops:0,dl_drops:10};
			return true;
		},
		rates:function(g){return clone(s.rate);},
		unload:function(tx){
			call('unload');assert(s.mod.txid==tx&&!s.mod.armed,'unload wrong owner');
			if(flags.unload_fail)return false;
			s.mod=null;return true;
		},
		pause:function(){s.ticks++;if(flags.changed_generation&&s.mod&&s.mod.armed&&!s.changed){s.gen++;s.changed=true;}},
		load:function(){return s.j?clone(s.j):null;},
		save:function(j){call('save:'+j.phase);if(flags.journal_fail)return false;s.j=clone(j);return true;},
		clear:function(tx){call('clear');if(!s.j||s.j.txid!=tx)return false;s.j=null;return true;}
	};
	return {io,s};
}
function calls_has(f,prefix){for(let x in f.s.calls)if(index(x,prefix)==0)return true;return false;}
let f=fixture({});let t=check_only(f.io,req,TX,catalog);
assert(t.ok&&!t.ready&&t.domain_count==6&&f.s.j==null&&!calls_has(f,'apply')&&!calls_has(f,'insmod')&&!calls_has(f,'save:'),'read-only check');
f=fixture({});t=run_bounded_test(f.io,req,TX,catalog);
assert(t.ok&&t.cleanup.ok&&t.physical_enforcement_proven===false&&t.rate.dl_drops==10&&f.s.j==null&&f.s.mod==null&&f.s.doc.nftables[2].rule.comment==null,'bounded fixture success '+sprintf('%J',t));
for(let fault in ['busy_ct','unresolved_ppe','load_fail','changed_generation','changed_owner','ambiguous_apply','journal_fail','stale_check','check_fail','foreign_module','foreign_flow','bad_target','zero_generation']){
	let flags={};flags[fault]=true;f=fixture(flags);t=run_bounded_test(f.io,req,TX,catalog);
	assert(!t.ok,'expected refusal '+fault);
	assert(f.s.j==null,'journal retained despite clean recovery '+fault+sprintf('%J',t));
	if(fault!='foreign_module')assert(f.s.mod==null,'module retained '+fault);
	if(fault=='busy_ct'||fault=='unresolved_ppe'||fault=='load_fail'||fault=='ambiguous_apply'||fault=='journal_fail'||fault=='stale_check'||fault=='check_fail'||fault=='foreign_module'||fault=='foreign_flow'||fault=='bad_target'||fault=='zero_generation')
		assert(!calls_has(f,'config:arm='),'unsafe arm '+fault);
}
f=fixture({partial_gate:true});t=run_bounded_test(f.io,req,TX,catalog);
assert(!t.ok&&t.recovery_required&&f.s.j!=null&&!calls_has(f,'config:arm='),'partial ownership must retain journal');
let before=length(f.s.calls);t=recover(f.io,OTHER);
assert(t.ok&&t.unrelated_transaction&&length(f.s.calls)==before,'watchdog cannot affect later transaction');
f=fixture({unload_fail:true});t=run_bounded_test(f.io,req,TX,catalog);
assert(!t.ok&&t.recovery_required&&f.s.j&&f.s.mod&&!f.s.mod.armed,'failed unload leaves disarmed journal and gate');
f=fixture({});let invalid={...req,accept_exact_snapshot:false};t=run_bounded_test(f.io,invalid,TX,catalog);
assert(!t.ok&&!calls_has(f,'apply'),'missing explicit snapshot scope consent');
printf('Actual native transaction state machine: bounded success, old offload, generation races, ambiguous apply, owner change, crash recovery and refusals PASS\n');
