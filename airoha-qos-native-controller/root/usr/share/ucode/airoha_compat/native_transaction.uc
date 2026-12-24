// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { normalize_addresses, plan_restore_gate } from 'airoha_compat.ponwrt_flow_gate';
import { preview_scoped_app_rate } from 'airoha_compat.ponwrt_policy_plan';

/* Explicit bounded TEST only. All real operating effects go through a fixed
 * adapter under the wrapper's controller/fw4 locks. No production auto-arm. */
const MAX_ADDRS=16;
function require(ok,reason) { if(!ok) die(reason); }
function valid_tx(t) { return type(t)=='string' && !!match(t,/^[0-9a-f]{32}$/); }
function valid_boot(t) { return type(t)=='string' && !!match(t,/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/); }
function uint(n) { return type(n)=='int' && n>=0; }
function generation(g) { return uint(g) && g>0 && g<=4294967295; }
function mac_ok(s) {
	return type(s)=='string' && !!match(s,/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/) &&
	       s!='00:00:00:00:00:00' && !(hex(substr(s,0,2))&1);
}
function iface_ok(s) { return type(s)=='string' && !!match(s,/^[A-Za-z0-9_.-]{1,15}$/) && s!='br-lan'; }
function equal_list(a,b) { return a!=null && b!=null && length(a)==length(b) && join(',',a)==join(',',b); }
function safe_reason(e) {
	/* Never include subprocess output, private tuples or arbitrary exception text. */
	let s=type(e)=='object' ? e.message : e;
	return type(s)=='string' && match(s,/^[A-Z0-9_]{1,100}$/) ? s : 'INTERNAL_CHECK_FAILED';
}

export function validate_request(req) {
	require(type(req)=='object' && req.accept_exact_snapshot==true,'EXPLICIT_SNAPSHOT_ACCEPTANCE_REQUIRED');
	let a4=normalize_addresses(req.ipv4,4), a6=normalize_addresses(req.ipv6,6);
	require(a4!=null && a6!=null && length(a4)+length(a6)>0 && length(a4)+length(a6)<=MAX_ADDRS,'INVALID_ADDRESS_SCOPE');
	require(mac_ok(req.mac) && iface_ok(req.wan),'INVALID_OWNER_OR_WAN');
	require(type(req.app_ids)=='array' && length(req.app_ids)>0 && length(req.app_ids)<=16,'INVALID_APP_IDS');
	let ids=[];
	for(let id in req.app_ids) {
		require(type(id)=='string' && !!match(id,/^[a-zA-Z0-9_]{1,40}$/),'INVALID_APP_ID');
		if(index(ids,id)<0) push(ids,id);
	}
	require(uint(req.up_kbps)&&req.up_kbps<=10000000&&uint(req.down_kbps)&&req.down_kbps<=10000000&&(req.up_kbps||req.down_kbps),'INVALID_RATES');
	require(uint(req.seconds)&&req.seconds>=10&&req.seconds<=60,'INVALID_TEST_DURATION');
	return {mac:req.mac,ipv4:a4,ipv6:a6,wan:req.wan,app_ids:ids,up_kbps:req.up_kbps,down_kbps:req.down_kbps,seconds:req.seconds,accept_exact_snapshot:true};
}

function verify_owner(io,req) {
	let o=io.owner(req.mac);
	require(type(o)=='object' && o.previewable==true && o.mac==req.mac && o.lan=='br-lan' && o.wan==req.wan &&
		equal_list(normalize_addresses(o.ipv4,4),req.ipv4) &&
		equal_list(normalize_addresses(o.ipv6,6),req.ipv6),'OWNER_OR_ADDRESS_CHANGED');
}

function stable_rules(io) {
	let g=io.generation();
	require(generation(g),'NFT_GENERATION_UNAVAILABLE');
	let doc=io.ruleset();
	require(type(doc)=='object' && type(doc.nftables)=='array','NFT_RULESET_UNAVAILABLE');
	require(io.generation()==g,'NFT_GENERATION_CHANGED');
	return {gen:g,doc};
}
function verify_flow_surface(doc,n) {
	/* Verify ALL flow-add statements, not only the fw4 forward subset.
	 * Other unknown rules may exist, but no other flow-add entry point. */
	let count=0,chain=0,table=0;
	for(let x in doc.nftables) {
		let c=x.chain,t=x.flowtable,r=x.rule;
		if(type(c)=='object'&&c.family=='inet'&&c.table=='fw4'&&c.name=='forward'&&c.hook=='forward'&&c.type=='filter')chain++;
		if(type(t)=='object'&&t.family=='inet'&&t.table=='fw4'&&t.name=='ft'&&t.hook=='ingress')table++;
		if(type(r)!='object')continue;
		require(type(r.expr)=='array','UNKNOWN_NFT_RULE_SHAPE');
		for(let e in r.expr) if(type(e)=='object'&&exists(e,'flow')) {
			require(r.family=='inet'&&r.table=='fw4'&&r.chain=='forward'&&type(e.flow)=='object'&&e.flow.op=='add'&&e.flow.flowtable=='@ft','OTHER_FLOW_OFFLOAD_PATH');
			count++;
		}
	}
	require(chain==1&&table==1&&count==n,'UNVERIFIED_FLOWTABLE_SURFACE');
}
function tags(doc,s) {
	let n4=0,n6=0,foreign=false;
	for(let item in doc.nftables) {
		let r=item.rule;
		if(type(r)!='object')continue;
		if(r.comment==s.tag4)n4++;
		else if(r.comment==s.tag6)n6++;
		else if(type(r.comment)=='string'&&match(r.comment,/^ponwrt-qos-compat-v[46]-/))foreign=true;
	}
	return {n4,n6,foreign};
}
function check_gate(snapshot,scope) {
	verify_flow_surface(snapshot.doc,2);
	let t=tags(snapshot.doc,scope);
	require(t.n4==1&&t.n6==1&&!t.foreign,'GATE_TAG_CONFLICT');
	let p=plan_restore_gate(snapshot.doc,scope);
	require(p.ok==true,'GATE_CHANGED');
	return p;
}
function ensure_no_txn_rules(doc) {
	for(let x in doc.nftables) {
		let r=x.rule;
		require(type(r)!='object'||type(r.comment)!='string'||!match(r.comment,/^ponwrt-qos-compat-v[46](?:-|$)/),'EXISTING_SCOPED_TRANSACTION');
	}
}

export function prepare(io,req,tx,catalog) {
	require(valid_tx(tx),'INVALID_TXID');
	req=validate_request(req);
	require(io.preflight()==true,'TARGET_OR_TOOLS_UNVERIFIED');
	require(io.load()==null,'EXISTING_TRANSACTION_JOURNAL');
	let boot=io.boot();
	require(valid_boot(boot),'INVALID_BOOT_ID');
	let m=io.module();
	require(type(m)=='object'&&!m.present&&!m.legacy&&!m.unknown,'CONFLICTING_MODULE');
	verify_owner(io,req);
	let snap=stable_rules(io);
	verify_flow_surface(snap.doc,1);
	ensure_no_txn_rules(snap.doc);
	let plan=preview_scoped_app_rate(snap.doc,req.ipv4,req.ipv6,catalog,'',req.app_ids,req.up_kbps,req.down_kbps,tx);
	require(plan.ok==true&&plan.scope.txid==tx,'POLICY_COMPILE_REFUSED');
	require(type(plan.payload)=='string'&&length(plan.payload)>0&&length(plan.payload)<=65536,'POLICY_PAYLOAD_TOO_LARGE');
	return {request:req,scope:plan.scope,gen:snap.gen,boot,txid:tx,plan};
}

function checked_batch(io,gen,batch) {
	require(io.generation()==gen,'NFT_GENERATION_CHANGED');
	require(io.check_batch(gen,batch)==true,'GUARDED_NFT_CHECK_FAILED');
	require(io.generation()==gen,'NFT_GENERATION_CHANGED');
}

function ct_zero(r) {
	if(type(r)!='object'||r.complete!==true||r.snapshot_only!==true)return -1;
	for(let dir in ['original','reply']) {
		let x=r[dir];
		if(type(x)!='object'||!uint(x.entries)||!uint(x.software)||!uint(x.hardware)||
		   x.software>x.entries||x.hardware>x.entries)return -1;
	}
	return (r.original.software||r.original.hardware||r.reply.software||r.reply.hardware)?0:1;
}
function ppe_zero(r) {
	if(type(r)!='object'||r.complete!==true||r.snapshot_only!==true||!uint(r.banks)||r.banks<1||r.banks>8||
	   !uint(r.entries)||!uint(r.matched_routed)||!uint(r.matched_l2)||!uint(r.matched_bound)||!uint(r.matched_pending)||
	   !uint(r.unresolved)||r.unresolved!=0||r.matched_routed+r.matched_l2>r.entries||
	   r.matched_bound+r.matched_pending!=r.matched_routed+r.matched_l2)return -1;
	return r.matched_routed||r.matched_l2?0:1;
}
export function probe_scope(io,req) {
	let busy=false;
	for(let addr in [...req.ipv4,...req.ipv6]) {
		let a=ct_zero(io.ct(addr));
		if(a<0)return {complete:false,zero:false};
		if(!a)busy=true;
	}
	let b=ppe_zero(io.ppe(req.mac,[...req.ipv4,...req.ipv6]));
	if(b<0)return {complete:false,zero:false};
	return {complete:true,zero:!busy&&b==1};
}
export function check_only(io,req,tx,catalog) {
	try {
		let p=prepare(io,req,tx,catalog);
		checked_batch(io,p.gen,p.scope.batch);
		let old=probe_scope(io,p.request);
		require(io.generation()==p.gen,'NFT_GENERATION_CHANGED');
		verify_owner(io,p.request);
		return {ok:true,ready:false,phase:'checked',ipv4_count:length(p.request.ipv4),ipv6_count:length(p.request.ipv6),
			group:p.plan.group,domain_count:length(p.plan.domains),snapshot_only:true,
			old_offload_snapshot_complete:old.complete,old_offload_snapshot_zero:old.zero,
			reason:'GUARDED_CHECK_ONLY'};
	} catch(e) { return {ok:false,ready:false,reason:safe_reason(e)}; }
}


function stable_gate(io,p,gen) {
	verify_owner(io,p.request);
	let s=stable_rules(io);
	require(s.gen==gen,'NFT_GENERATION_CHANGED');
	check_gate(s,p.scope);
}
function two_zero(io,p,gen) {
	let series=0;
	/* Never delete or flush prior connections. Only wait within bounded window. */
	for(let attempt=0;attempt<8;attempt++) {
		stable_gate(io,p,gen);
		let result=probe_scope(io,p.request);
		stable_gate(io,p,gen);
		require(result.complete,'CT_OR_PPE_UNVERIFIED');
		series=result.zero?series+1:0;
		if(series==2)return;
		io.pause();
	}
	die('OLD_OFFLOAD_STILL_PRESENT');
}
function verify_module(io,p,armed) {
	let m=io.module();
	require(type(m)=='object'&&m.present===true&&!m.legacy&&!m.unknown&&m.txid==p.txid&&m.mac==p.request.mac&&m.lan=='br-lan'&&m.wan==p.request.wan&&
		equal_list(normalize_addresses(m.ipv4,4),p.request.ipv4)&&equal_list(normalize_addresses(m.ipv6,6),p.request.ipv6)&&m.pair_ready===true&&m.armed===armed&&m.effective===armed,'NATIVE_MODULE_STATE_MISMATCH');
	return m;
}
function verify_rates(io,p) {
	let r=io.rates(p.plan.group), m=verify_module(io,p,false);
	require(type(r)=='object'&&r.ok===true&&r.up==p.request.up_kbps&&r.down==p.request.down_kbps&&r.group==p.plan.group&&r.active_rates==1&&r.hw_acnt==0,'NATIVE_RATE_READBACK_MISMATCH');
	require(m.dom_rules==length(p.plan.domains)&&m.sig_rules==0&&m.audit_enabled===true&&m.enabled===false&&m.anti_bt===false&&m.audit_dns===false,'NATIVE_POLICY_READBACK_MISMATCH');
}

function journal(p,phase) {
	return {version:1,phase,txid:p.txid,boot:p.boot,scope:{ok:true,txid:p.scope.txid,tag4:p.scope.tag4,tag6:p.scope.tag6,handle:p.scope.handle,ipv4:p.scope.ipv4,ipv6:p.scope.ipv6},
		request:{mac:p.request.mac,ipv4:p.request.ipv4,ipv6:p.request.ipv6,wan:p.request.wan}};
}
function save(io,p,phase){require(io.save(journal(p,phase))===true,'JOURNAL_WRITE_FAILED');}
function validate_journal(j) {
	require(type(j)=='object'&&j.version==1&&valid_tx(j.txid)&&valid_boot(j.boot)&&type(j.scope)=='object'&&
		j.scope.ok===true&&j.scope.txid==j.txid&&j.scope.tag4=='ponwrt-qos-compat-v4-'+j.txid&&j.scope.tag6=='ponwrt-qos-compat-v6-'+j.txid&&
		uint(j.scope.handle)&&j.scope.handle>0&&type(j.request)=='object'&&mac_ok(j.request.mac)&&iface_ok(j.request.wan),'INVALID_JOURNAL');
	let a4=normalize_addresses(j.request.ipv4,4),a6=normalize_addresses(j.request.ipv6,6);
	require(a4!=null&&a6!=null&&(length(a4)+length(a6)>0)&&equal_list(a4,normalize_addresses(j.scope.ipv4,4))&&equal_list(a6,normalize_addresses(j.scope.ipv6,6)),'JOURNAL_SCOPE_MISMATCH');
}
/* Recovery uses live exact ownership, never a saved executable batch or
 * deletion by tag alone. If firewall was rebuilt and our tags are absent,
 * leave it untouched. Unverified partial/conflicting rules require attention. */
export function recover(io,only_txid) {
	try {
		let j=io.load();
		if(j==null)return {ok:true,idle:true};
		validate_journal(j);
		if(only_txid!=null && j.txid!=only_txid)return {ok:true,unrelated_transaction:true};
		require(io.boot()==j.boot,'JOURNAL_BOOT_MISMATCH');
		let m=io.module();
		require(type(m)=='object'&&!m.unknown,'MODULE_OWNERSHIP_UNVERIFIED');
		if(m.present){
			require(m.txid==j.txid&&m.mac==j.request.mac&&m.lan=='br-lan'&&m.wan==j.request.wan&&
				equal_list(normalize_addresses(m.ipv4,4),normalize_addresses(j.request.ipv4,4))&&
				equal_list(normalize_addresses(m.ipv6,6),normalize_addresses(j.request.ipv6,6)),'FOREIGN_MODULE_REFUSED');
			/* Disarm first; if this is an owned module and status can't be
			 * disarmed, exact rmmod is still the safe cleanup, not others. */
			io.write('config','disarm='+j.txid+'\n');
			require(io.unload(j.txid)===true,'OWNED_MODULE_UNLOAD_FAILED');
			m=io.module();
			require(type(m)=='object'&&!m.present&&!m.unknown,'OWNED_MODULE_STILL_PRESENT');
		}
		let snap=stable_rules(io), t=tags(snap.doc,j.scope);
		if(t.n4||t.n6) {
			require(t.n4==1&&t.n6==1&&!t.foreign,'OWNED_GATE_PARTIAL_OR_CONFLICTING');
			let p=check_gate(snap,j.scope);
			checked_batch(io,snap.gen,p.batch);
			require(io.apply_batch(snap.gen,p.batch)===true,'GUARDED_RESTORE_FAILED');
			let now=stable_rules(io), post=tags(now.doc,j.scope);
			require(!post.n4&&!post.n6,'RESTORE_READBACK_FAILED');
			/* A later firewall reload may have changed stock semantics.
			 * We only assert our tagged pair is gone, not global identity. */
		}
		require(io.clear(j.txid)===true,'JOURNAL_CLEAR_FAILED');
		return {ok:true,restored:true};
	} catch(e){return {ok:false,reason:safe_reason(e),recovery_required:true};}
}

export function run_bounded_test(io,req,tx,catalog) {
	let p=null, recorded=false, result=null, why=null;
	try {
		p=prepare(io,req,tx,catalog);
		checked_batch(io,p.gen,p.scope.batch);
		save(io,p,'gate_attempt');recorded=true;
		require(io.apply_batch(p.gen,p.scope.batch)===true,'GUARDED_GATE_APPLY_FAILED');
		let after=stable_rules(io);
		check_gate(after,p.scope);
		let gen=after.gen;
		require(gen!=p.gen,'GATE_GENERATION_NOT_ADVANCED');
		save(io,p,'gate_installed');
		two_zero(io,p,gen);
		save(io,p,'module_attempt');
		require(io.insmod(p.request,p.txid)===true,'NATIVE_MODULE_LOAD_FAILED');
		verify_module(io,p,false);
		require(io.write('config','audit_enabled=1\n')===true&&io.write('config','audit_quic=1\n')===true,'NATIVE_CONFIG_WRITE_FAILED');
		require(io.write('rules',p.plan.payload)===true,'NATIVE_RULES_WRITE_FAILED');
		require(io.write('group_stats',sprintf('rate %d %d %d\n',p.plan.group,p.request.up_kbps,p.request.down_kbps))===true,'NATIVE_RATE_WRITE_FAILED');
		verify_rates(io,p);
		/* Pending old flows may have changed while staging. Two more independent
		 * complete zero snapshots under unchanged generation before arm. */
		two_zero(io,p,gen);
		verify_rates(io,p);
		save(io,p,'arm_attempt');
		stable_gate(io,p,gen);
		require(io.write('config','arm='+p.txid+'\n')===true,'NATIVE_ARM_FAILED');
		let start=verify_module(io,p,true);
		require(start.identity_misses==0,'UNKNOWN_DEVICE_IDENTITY');
		save(io,p,'armed_test');
		for(let i=0;i<p.request.seconds;i++){
			io.pause();
			stable_gate(io,p,gen);
			let m=verify_module(io,p,true);
			require(m.identity_misses==0,'UNKNOWN_DEVICE_IDENTITY');
			if((i+1)%10==0||i+1==p.request.seconds){
				let z=probe_scope(io,p.request);
				require(z.complete&&z.zero,'ACCELERATED_FLOW_REAPPEARED');
				stable_gate(io,p,gen);
			}
		}
		let rates=io.rates(p.plan.group);
		require(type(rates)=='object'&&rates.ok===true&&rates.group==p.plan.group&&rates.active_rates==1&&rates.hw_acnt==0&&rates.up==p.request.up_kbps&&rates.down==p.request.down_kbps,'RATE_CHANGED_DURING_TEST');
		result={ok:true,phase:'bounded_test_finished',group:p.plan.group,rate:rates,
			physical_enforcement_proven:false,snapshot_only:true};
	} catch(e) {why=safe_reason(e);}
	let cleanup=recorded?recover(io,tx):{ok:true,idle:true};
	if(!cleanup.ok)return {ok:false,reason:why||cleanup.reason,cleanup,recovery_required:true};
	return result&&cleanup.ok?{...result,cleanup}:{ok:false,reason:why||'TEST_FAILED',cleanup,physical_enforcement_proven:false};
}
