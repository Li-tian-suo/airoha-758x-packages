#!/usr/bin/env python3
"""Run actual Ucode CLI with an isolated filesystem and fake commands.
Root-mapped user namespace required; never invokes real nft, insmod, PPE, CT or proc writes.
"""
from pathlib import Path
import json,os,re,shutil,subprocess,tempfile
assert os.geteuid()==0 and os.getegid()==0, 'run in isolated root-mapped user namespace'
root=Path(__file__).resolve().parent.parent
ucode=os.environ.get('UCODE','ucode')
owner='02:00:00:00:00:01';a4='192.0.2.2';a6='2001:db8:0:0:0:0:0:2'
tx='0123456789abcdef0123456789abcdef'
req=dict(mac=owner,ipv4=[a4],ipv6=[a6],wan='lan1',app_ids=['04056'],up_kbps=1000,down_kbps=768,seconds=10,accept_exact_snapshot=True)
with tempfile.TemporaryDirectory(prefix='native-adapter-') as tmp:
 t=Path(tmp);state=t/'state';state.mkdir(mode=0o700);bin=t/'bin';bin.mkdir()
 mods=t/'mods';stage=mods/'airoha_compat'
 subprocess.run(['python3',str(root/'scripts/stage-ponwrt-compat-modules.py'),str(root/'luci-app-airoha-qos/root/usr/share/ucode/airoha'),str(stage)],check=True)
 shutil.copyfile(root/'luci-app-airoha-qos-compat/root/usr/share/ucode/airoha_compat/scope_inventory.uc',stage/'scope_inventory.uc')
 shutil.copyfile(root/'airoha-qos-native-controller/root/usr/share/ucode/airoha_compat/native_transaction.uc',stage/'native_transaction.uc')
 paths={'/var/run/airoha-qos-native':state,'/proc/airoha_dpi_native':t/'native-proc','/sys/module/airoha_dpi_native':t/'native-sys','/sys/module/airoha_dpi':t/'old-sys','/proc/airoha_dpi':t/'old-proc',
 '/lib/modules/':str(t/'modules')+'/', '/tmp/sysinfo/board_name':t/'board','/proc/sys/kernel/random/boot_id':t/'boot','/tmp/dhcp.leases':t/'leases',
 '/usr/libexec/airoha-qos-nft-gen-probe':bin/'gen','/usr/libexec/airoha-qos-ct-scope-probe':bin/'ct','/usr/libexec/airoha-qos-ppe-scope-probe':bin/'ppe','/usr/libexec/airoha-qos-nft-guarded':bin/'guard',
 '/usr/libexec/airoha-qos-native-proc-write':bin/'proc-write','/usr/share/airoha-qos-compat/app_signatures.json':root/'luci-app-airoha-qos-compat/root/usr/share/airoha-qos-compat/app_signatures.json'}
 src=(root/'airoha-qos-native-controller/root/usr/libexec/airoha-qos-native-controller.uc').read_text()
 for old,new in paths.items():src=src.replace("'"+old+"'","'"+str(new)+"'")
 runner=t/'controller.uc';runner.write_text(src)
 (t/'board').write_text('fiberhome,hg5585f-ct\n');(t/'boot').write_text('01234567-89ab-cdef-0123-456789abcdef\n')
 (t/'leases').write_text('0 '+owner+' '+a4+' fixture *\n')
 ko=t/'modules/6.18.60/airoha_dpi_native.ko';ko.parent.mkdir(parents=True);ko.write_text('fixture only')
 flow=[{'match':{'op':'==','left':{'meta':{'key':'l4proto'}},'right':{'set':['tcp','udp']}}},{'flow':{'op':'add','flowtable':'@ft'}}]
 def make_rule(h,expr,comment=None):
  r={'family':'inet','table':'fw4','chain':'forward','handle':h,'expr':expr}
  if comment:r['comment']=comment
  return {'rule':r}
 doc={'nftables':[{'chain':{'family':'inet','table':'fw4','name':'forward','type':'filter','hook':'forward'}},{'flowtable':{'family':'inet','table':'fw4','name':'ft','hook':'ingress'}},make_rule(428,flow)]}
 (t/'stock.json').write_text(json.dumps(doc));(t/'data.json').write_text(json.dumps(dict(gen=202,doc=doc,calls=[])))
 # Each fake executable is a regular file to exercise root/permission checks.
 fake=r'''#!/usr/bin/python3
from pathlib import Path
import os,sys,json,re,shutil
t=Path(os.environ['FIXTURE']);p=t/'data.json';s=json.loads(p.read_text());a=sys.argv[1:];name=Path(sys.argv[0]).name
s['calls'].append([name,*a]);p.write_text(json.dumps(s))
def save():p.write_text(json.dumps(s))
def emit(o):print(json.dumps(o))
def status():
 proc=t/'native-proc'
 proc.joinpath('status').write_text('\n'.join(k+'='+str(v) for k,v in s['stat'].items())+'\n')
 proc.joinpath('group_stats').write_text('engine=airoha_dpi_meter enabled=1 hw_acnt=0 groups=31 active_rates='+str(int('rate' in s))+'\n'+('grp=11 label=- ul_kbps=1000 dl_kbps=768 ul_pkts=10 ul_bytes=100 dl_pkts=20 dl_bytes=200 ul_drops=0 dl_drops=10\n' if 'rate' in s else ''))
if name=='uname':print('6.18.60')
elif name=='apk':print('kernel-6.18.60~b5c3e7b676e1943a2384d41d50199f2c-r1')
elif name=='ip':
 assert a==['neigh','show','dev','br-lan']
 print('192.0.2.2 dev br-lan lladdr 02:00:00:00:00:01 REACHABLE\n2001:db8::2 dev br-lan lladdr 02:00:00:00:00:01 STALE')
elif name=='ubus':
 assert a[0]=='call' and a[2]=='status'
 emit(dict(up=True,l3_device='br-lan' if a[1].endswith('.lan') else 'lan1'))
elif name=='gen':print(s['gen'])
elif name=='nft':assert a==['-j','list','ruleset'];emit(s['doc'])
elif name=='ct':
 assert a[0] in ['192.0.2.2','2001:db8:0:0:0:0:0:2']
 emit(dict(snapshot_only=True,complete=True,original=dict(entries=1,software=0,hardware=0),reply=dict(entries=1,software=0,hardware=0)))
elif name=='ppe':
 assert a==['02:00:00:00:00:01','192.0.2.2','2001:db8:0:0:0:0:0:2']
 emit(dict(snapshot_only=True,complete=True,banks=1,entries=2,matched_routed=0,matched_l2=0,matched_bound=0,matched_pending=0,unresolved=0))
elif name=='guard':
 assert a in [['-c','-f','-'],['-f','-']]
 assert int(os.environ['PONWRT_NFT_EXPECT_GENID'])==s['gen']
 batch=sys.stdin.read()
 if a[0]=='-c':sys.exit(0)
 stock=json.loads((t/'stock.json').read_text());flow=stock['nftables'][2]['rule']['expr']
 if batch.startswith('insert rule'):
  tag=re.search(r'ponwrt-qos-compat-v4-([0-9a-f]{32})',batch).group(1)
  def rule(family,addr,handle):
   ip='ip' if family==4 else 'ip6'
   e=[dict(match=dict(left=dict(meta=dict(key='nfproto')),op='==',right='ipv'+str(family)))]
   for d in ['original','reply']:e.append(dict(match=dict(left=dict(ct=dict(key='saddr',family=ip,dir=d)),op='!=',right=addr)))
   return {'rule':dict(family='inet',table='fw4',chain='forward',handle=handle,comment='ponwrt-qos-compat-v'+str(family)+'-'+tag,expr=e+flow)}
  s['doc']={'nftables':stock['nftables'][:2]+[rule(6,'2001:db8:0:0:0:0:0:2',999),rule(4,'192.0.2.2',428)]}
 else:
  assert batch.startswith('replace rule inet fw4 forward handle 428') and 'delete rule inet fw4 forward handle 999' in batch
  s['doc']=stock
 s['gen']+=1;save()
 if os.environ.get('FAULT')=='ambiguous' and batch.startswith('insert rule'):sys.exit(1)
elif name=='insmod':
 assert Path(a[0])==t/'modules/6.18.60/airoha_dpi_native.ko'
 params=dict(x.split('=',1) for x in a[1:]);d=t/'native-sys/parameters';d.mkdir(parents=True)
 for k,v in params.items():(d/k).write_text(v+'\n')
 (t/'native-proc').mkdir()
 s['stat']=dict(native_pair_ready=1,native_armed=0,native_effective=0,native_identity_misses=0,dom_rules=0,sig_rules=0,audit_enabled=0,enabled=0,anti_bt=0,audit_dns=0)
 status();save()
elif name=='proc-write':
 data=sys.stdin.read();assert a[0] in ['config','rules','group_stats']
 if data.startswith('arm='):s['stat']['native_armed']=1;s['stat']['native_effective']=1
 elif data.startswith('disarm='):s['stat']['native_armed']=0;s['stat']['native_effective']=0
 elif data=='audit_enabled=1\n':s['stat']['audit_enabled']=1
 elif a[0]=='rules':s['stat']['dom_rules']=len([x for x in data.splitlines() if x.startswith('dom ')])
 elif a[0]=='group_stats':assert data=='rate 11 1000 768\n';s['rate']=1
 status();save()
elif name=='rmmod':
 assert a==['airoha_dpi_native'] and s['stat']['native_armed']==0
 for d in (t/'native-sys',t/'native-proc'):
  assert d.resolve().parent==t.resolve();shutil.rmtree(d)
 s.pop('rate',None);save()
elif name=='sleep':pass
else:sys.exit(99)
'''
 for name in ('uname','apk','ip','ubus','gen','nft','ct','ppe','guard','insmod','proc-write','rmmod','sleep'):
  p=bin/name;p.write_text(fake);p.chmod(0o700)
 env=dict(os.environ,PATH=str(bin)+':'+os.environ['PATH'],FIXTURE=str(t),PONWRT_NATIVE_WRAPPER='bounded-v1')
 def run(mode,fault=None):
  e=dict(env)
  if fault:e['FAULT']=fault
  p=subprocess.run([ucode,'-L',str(mods),str(runner),mode,json.dumps(req),tx],env=e,text=True,capture_output=True,timeout=30)
  return p,json.loads(p.stdout)
 p,result=run('check')
 assert p.returncode==0 and result['ok'] and not result['ready'],(p.stdout,p.stderr)
 s=json.loads((t/'data.json').read_text());assert s['gen']==202 and not (state/'state.json').exists()
 p,result=run('test')
 assert p.returncode==0 and result['ok'] and result['cleanup']['ok'],(p.stdout,p.stderr)
 s=json.loads((t/'data.json').read_text());assert s['doc']==doc and not (state/'state.json').exists() and not (t/'native-sys').exists()
 p,result=run('test','ambiguous')
 assert p.returncode!=0 and not result['ok'] and result['cleanup']['ok'],(p.stdout,p.stderr)
 s=json.loads((t/'data.json').read_text());assert s['doc']==doc and not (state/'state.json').exists()
 # Exercise the real shell wrapper's check-only entry with fixed fixture
 # substitutions, actual flock descriptors and actual ucode directory check.
 up=bin/'ucode';up.write_text('#!/bin/sh\nexec "'+ucode+'" -L "'+str(mods)+'" "$@"\n');up.chmod(0o700)
 wrapper=(root/'airoha-qos-native-controller/root/usr/sbin/airoha-qos-native').read_text()
 wrapper=wrapper.replace('PATH=/usr/sbin:/usr/bin:/sbin:/bin','PATH="'+str(bin)+':/usr/bin:/bin"')
 wrapper=wrapper.replace('/var/run/airoha-qos-native',str(state)).replace('/var/run/fw4.lock',str(t/'fw4.lock'))
 wrapper=wrapper.replace('ctl=/usr/libexec/airoha-qos-native-controller.uc','ctl='+str(runner))
 wrap=t/'wrapper';wrap.write_text(wrapper);wrap.chmod(0o700)
 w=subprocess.run(['/bin/sh',str(wrap),'check',json.dumps(req)],env=env,text=True,capture_output=True,timeout=30)
 assert w.returncode==0 and json.loads(w.stdout)['ok'],(w.stdout,w.stderr)
 assert not (state/'state.json').exists() and not (t/'native-sys').exists()
 print('Actual CLI adapter: fixed argv, real subprocess pipes, owner inventory, root journal, rate readback and ambiguous commit recovery PASS (isolated fixtures)')
