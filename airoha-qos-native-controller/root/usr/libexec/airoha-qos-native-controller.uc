#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
'use strict';
import { readfile, popen, lstat, stat, lsdir, open, rename, unlink } from 'fs';
import { inventory } from 'airoha_compat.scope_inventory';
import { load_app_catalog } from 'airoha_compat.qos_hw';
import { check_only, run_bounded_test, recover } from 'airoha_compat.native_transaction';

const STATE='/var/run/airoha-qos-native';
const JOURNAL=STATE+'/state.json', TEMP=STATE+'/state.new';
const PROC='/proc/airoha_dpi_native';
const SYS='/sys/module/airoha_dpi_native';
const OLD_SYS='/sys/module/airoha_dpi';
const OLD_PROC='/proc/airoha_dpi';
const KERNEL='6.18.60';
const ABI='kernel-6.18.60~b5c3e7b676e1943a2384d41d50199f2c-r1';
const KO='/lib/modules/'+KERNEL+'/airoha_dpi_native.ko';
const GEN='/usr/libexec/airoha-qos-nft-gen-probe';
const CT='/usr/libexec/airoha-qos-ct-scope-probe';
const PPE='/usr/libexec/airoha-qos-ppe-scope-probe';
const WRITER='/usr/libexec/airoha-qos-nft-guarded';
const PROC_WRITE='/usr/libexec/airoha-qos-native-proc-write';
const CATALOG='/usr/share/airoha-qos-compat/app_signatures.json';
const MAX_OUT=2097152;
function require(ok,msg){if(!ok)die(msg);}
function trimfile(path,max) {
	let fd=open(path,'re');
	if(!fd)return null;
	let s=fd.read(max+1),closed=fd.close();
	if(s==null&&closed===true)s='';
	return closed===true&&type(s)=='string'&&length(s)<=max?trim(s):null;
}
function output(argv,limit) {
	/* All call sites use fixed command/argv plus validated addresses, txid,
	 * generation and interface. No shell string evaluation. */
	let p=popen(['timeout','-k','2','10',...argv],'r');
	if(!p)return {rc:-1};
	let raw=p.read((limit||MAX_OUT)+1);
	let rc=p.close();
	if(raw==null&&rc==0)raw='';
	if(type(raw)!='string'||length(raw)>(limit||MAX_OUT))return {rc:-1};
	return {rc,raw};
}
function object(r) {
	if(r.rc!=0)return null;
	try {return json(r.raw);} catch(e){return null;}
}
function write_pipe(argv,data) {
	if(type(data)!='string'||!length(data)||length(data)>65536)return false;
	let p=popen(['timeout','-k','2','10',...argv],'w');
	if(!p)return false;
	let n=p.write(data), ok=p.flush(), rc=p.close();
	return n==length(data)&&ok===true&&rc==0;
}
function num(s) {
	if(type(s)!='string'||!match(s,/^[0-9]{1,18}$/))return null;
	let n=int(s);
	return type(n)=='int'&&n>=0?n:null;
}
function boolean(s) {return s=='1'?true:s=='0'?false:null;}
function kv_lines(raw) {
	let out={};
	if(type(raw)!='string')return null;
	for(let line in split(raw,'\n')) {
		let i=index(line,'=');
		if(i<1)continue;
		let k=substr(line,0,i),v=substr(line,i+1);
		if(exists(out,k)) return null;
		out[k]=v;
	}
	return out;
}
function token_values(line) {
	let out={};
	for(let tok in split(line,' ')) {
		let i=index(tok,'=');
		if(i<1)continue;
		let k=substr(tok,0,i);
		if(exists(out,k))return null;
		out[k]=substr(tok,i+1);
	}
	return out;
}
function root_file(path) {
	let s=lstat(path);
	return s&&s.type=='file'&&s.uid==0&&s.gid==0&&s.nlink==1&&(s.mode&511)==384;
}
function journal_load() {
	let s=lstat(JOURNAL);
	if(!s) {
		let d=lsdir(STATE);
		require(type(d)=='array'&&index(d,'state.json')<0,'JOURNAL_UNAVAILABLE');
		return null;
	}
	require(root_file(JOURNAL)&&s.size>0&&s.size<=32768,'INVALID_JOURNAL_FILE');
	let raw=readfile(JOURNAL);
	require(type(raw)=='string'&&length(raw)<=32768,'JOURNAL_READ_FAILED');
	let j;
	try{j=json(raw);}catch(e){die('JOURNAL_INVALID_JSON');}
	require(type(j)=='object','JOURNAL_INVALID_JSON');
	return j;
}
function journal_save(j) {
	/* Volatile state survives process death, not a reboot. Root directory and
	 * exclusive controller lock checked by wrapper; write new inode + rename. */
	let s=lstat(TEMP);
	if(s){if(!root_file(TEMP)||!unlink(TEMP))return false;}
	let f=open(TEMP,'wxe',384);
	if(!f)return false;
	let raw=sprintf('%J\n',j),n=f.write(raw),ok=f.flush(),closed=f.close();
	if(n!=length(raw)||ok!==true||closed!==true||!root_file(TEMP))return false;
	return rename(TEMP,JOURNAL)===true&&root_file(JOURNAL);
}
function module_status() {
	let present=!!stat(SYS), proc=!!stat(PROC), legacy=!!stat(OLD_SYS)||!!stat(OLD_PROC);
	if(!present&&!proc)return {present:false,legacy,unknown:false};
	if(!present||!proc)return {present,legacy,unknown:true};
	let s=kv_lines(trimfile(PROC+'/status',65536));
	let txid=trimfile(SYS+'/parameters/ponwrt_txid',128);
	let mac=trimfile(SYS+'/parameters/ponwrt_owner_mac',32),lan=trimfile(SYS+'/parameters/ponwrt_lan',32),wan=trimfile(SYS+'/parameters/ponwrt_wan',32);
	let v4=trimfile(SYS+'/parameters/ponwrt_scope_ipv4',1100),v6=trimfile(SYS+'/parameters/ponwrt_scope_ipv6',2600);
	if(!s||!txid||!mac||!lan||!wan||v4==null||v6==null)return {present:true,legacy,unknown:true};
	return {present:true,legacy,unknown:false,txid,mac,lan,wan,ipv4:v4?split(v4,','):[],ipv6:v6?split(v6,','):[],
		pair_ready:boolean(s.native_pair_ready),armed:boolean(s.native_armed),effective:boolean(s.native_effective),
		identity_misses:num(s.native_identity_misses),dom_rules:num(s.dom_rules),sig_rules:num(s.sig_rules),
		audit_enabled:boolean(s.audit_enabled),enabled:boolean(s.enabled),anti_bt:boolean(s.anti_bt),audit_dns:boolean(s.audit_dns)};
}
function read_rates(group) {
	let raw=trimfile(PROC+'/group_stats',65536);
	if(raw==null)return {ok:false};
	let lines=split(raw,'\n'),head=token_values(lines[0]||''),selected=null;
	if(!head||head.engine!='airoha_dpi_meter')return {ok:false};
	for(let line in slice(lines,1)){
		let row=token_values(line);
		if(row&&num(row.grp)==group){
			if(selected)return {ok:false};
			selected=row;
		}
	}
	if(!selected)return {ok:false};
	let r={ok:true,group,active_rates:num(head.active_rates),hw_acnt:num(head.hw_acnt),up:num(selected.ul_kbps),down:num(selected.dl_kbps),
		ul_pkts:num(selected.ul_pkts),dl_pkts:num(selected.dl_pkts),ul_bytes:num(selected.ul_bytes),dl_bytes:num(selected.dl_bytes),
		ul_drops:num(selected.ul_drops),dl_drops:num(selected.dl_drops)};
	for(let k in keys(r))if(r[k]==null)return {ok:false};
	return r;
}
function executable(path) {
	let s=lstat(path);
	return s&&s.type=='file'&&s.uid==0&&s.perm.user_exec&&!s.perm.group_write&&!s.perm.other_write;
}
function preflight() {
	let board=trimfile('/tmp/sysinfo/board_name',128);
	if(board!='fiberhome,hg5585f-ct')return false;
	let k=output(['uname','-r'],128);
	if(k.rc!=0||trim(k.raw)!=KERNEL)return false;
	let v=output(['apk','info','-v'],262144);
	if(v.rc!=0||index(split(trim(v.raw),'\n'),ABI)<0)return false;
	let ko=lstat(KO);
	if(!ko||ko.type!='file'||ko.uid!=0||ko.perm.group_write||ko.perm.other_write)return false;
	for(let p in [GEN,CT,PPE,WRITER,PROC_WRITE])if(!executable(p))return false;
	return true;
}
const io={
	preflight,
	boot:function(){return trimfile('/proc/sys/kernel/random/boot_id',64);},
	owner:function(mac){
		let lan=object(output(['ubus','call','network.interface.lan','status'],65536));
		let wan=object(output(['ubus','call','network.interface.wan','status'],65536));
		let n=output(['ip','neigh','show','dev','br-lan'],262144);
		let leases=lstat('/tmp/dhcp.leases')?trimfile('/tmp/dhcp.leases',262144):'';
		if(leases==null||!lan||lan.up!==true||lan.l3_device!='br-lan'||!wan||wan.up!==true||
		   type(wan.l3_device)!='string'||n.rc!=0||length(leases)>262144)return null;
		let inv=inventory(n.raw,leases,time());
		if(!inv.ok)return null;
		for(let h in inv.devices)if(h.mac==mac)return {...h,lan:'br-lan',wan:wan.l3_device};
		return null;
	},
	generation:function(){
		let r=output([GEN],64);
		return r.rc==0?num(trim(r.raw)):null;
	},
	ruleset:function(){return object(output(['nft','-j','list','ruleset'],MAX_OUT));},
	check_batch:function(g,b){
		return write_pipe(['env','PONWRT_NFT_EXPECT_GENID='+g,WRITER,'-c','-f','-'],b);
	},
	apply_batch:function(g,b){
		return write_pipe(['env','PONWRT_NFT_EXPECT_GENID='+g,WRITER,'-f','-'],b);
	},
	ct:function(a){
		let r=output([CT,a],2048);
		if(r.rc!=0&&r.rc!=1)return null;
		try {return json(r.raw);}catch(e){return null;}
	},
	ppe:function(mac,addresses){
		let r=output([PPE,mac,...addresses],2048);
		if(r.rc!=0&&r.rc!=1)return null;
		try{return json(r.raw);}catch(e){return null;}
	},
	module:module_status,
	insmod:function(req,tx){
		let m=module_status();
		if(m.present||m.legacy||m.unknown)return false;
		let a=['insmod',KO,'ponwrt_lan=br-lan','ponwrt_wan='+req.wan,'ponwrt_owner_mac='+req.mac,'ponwrt_txid='+tx];
		if(length(req.ipv4))push(a,'ponwrt_scope_ipv4='+join(',',req.ipv4));
		if(length(req.ipv6))push(a,'ponwrt_scope_ipv6='+join(',',req.ipv6));
		return output(a,4096).rc==0;
	},
	write:function(node,payload){
		if(index(['config','rules','group_stats'],node)<0)return false;
		return write_pipe([PROC_WRITE,node],payload);
	},
	rates:read_rates,
	unload:function(tx){
		let m=module_status();
		return m.present&&!m.unknown&&m.txid==tx&&output(['rmmod','airoha_dpi_native'],4096).rc==0;
	},
	pause:function(){require(output(['sleep','1'],16).rc==0,'PAUSE_FAILED');},
	load:journal_load,
	save:journal_save,
	clear:function(tx){
		let j=journal_load();
		return j!=null&&j.txid==tx&&unlink(JOURNAL)===true&&!lstat(JOURNAL);
	}
};

function main() {
	require(getenv('PONWRT_NATIVE_WRAPPER')=='bounded-v1','USE_LOCKED_WRAPPER');
	let dir=lstat(STATE);
	require(dir&&dir.type=='directory'&&dir.uid==0&&dir.gid==0&&(dir.mode&511)==448,'INVALID_STATE_DIRECTORY');
	let mode=ARGV[0]||'', result;
	if(mode=='recover'){
		require(length(ARGV)<=2,'INVALID_ARGUMENTS');
		result=recover(io,ARGV[1]||null);
	}else{
		require(length(ARGV)==3&&(mode=='check'||mode=='test')&&length(ARGV[1])<=8192,'INVALID_ARGUMENTS');
		let req;
		try{req=json(ARGV[1]);}catch(e){die('INVALID_REQUEST_JSON');}
		let cat=load_app_catalog(CATALOG);
		result=mode=='check'?check_only(io,req,ARGV[2],cat):run_bounded_test(io,req,ARGV[2],cat);
	}
	printf('%J\n',result);
	exit(result.ok?0:1);
}
try {main();}catch(e){
	let s=type(e)=='object'?e.message:e;
	printf('%J\n',{ok:false,reason:type(s)=='string'&&match(s,/^[A-Z0-9_]{1,100}$/)?s:'CONTROLLER_FAILED'});
	exit(1);
}
