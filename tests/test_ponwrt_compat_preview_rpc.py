#!/usr/bin/env python3
"""Exercise actual Ucode RPC/allocator with isolated ip/nft executables.
No commands touch the running host firewall; the real nft -c belongs to the router.
"""
from pathlib import Path
import json,os,subprocess,tempfile
root=Path(__file__).resolve().parent.parent
pkg=root/'luci-app-airoha-qos-compat'
rpc=pkg/'root/usr/share/rpcd/ucode/luci.airoha-qos-compat'
catalog=pkg/'root/usr/share/airoha-qos-compat/app_signatures.json'
ucode=os.environ.get('UCODE','ucode')
with tempfile.TemporaryDirectory(prefix='ponwrt-preview-') as tmp:
 t=Path(tmp);mods=t/'mods';staged=mods/'airoha_compat'
 subprocess.run(['python3',str(root/'scripts/stage-ponwrt-compat-modules.py'),str(root/'luci-app-airoha-qos/root/usr/share/ucode/airoha'),str(staged)],check=True)
 (staged/'scope_inventory.uc').write_bytes((pkg/'root/usr/share/ucode/airoha_compat/scope_inventory.uc').read_bytes())
 args=[ucode,'-L',str(mods)]
 subprocess.run([*args,str(root/'tests/test_ponwrt_scope_inventory.uc')],check=True)
 subprocess.run([*args,'-c,dynlink=fs','-o',str(t/'rpc.ucb'),str(rpc)],check=True)
 env=dict(os.environ,PATH=str(t)+':'+os.environ['PATH'],FIXTURE=str(t))
 # Synthetic device and nft chain are exact documented shapes; not real device data.
 (t/'leases').write_text('0 02:00:00:00:00:01 192.0.2.2 fixture *\n')
 (t/'ip').write_text('#!/bin/sh\n[ "$*" = "neigh show dev br-lan" ] || exit 31\nprintf "%s\\n" "192.0.2.2 dev br-lan lladdr 02:00:00:00:00:01 REACHABLE" "2001:db8::2 dev br-lan lladdr 02:00:00:00:00:01 STALE"\n')
 doc={'nftables':[{'rule':{'family':'inet','table':'fw4','chain':'forward','handle':428,'expr':[{'match':{'op':'==','left':{'meta':{'key':'l4proto'}},'right':{'set':['tcp','udp']}}},{'flow':{'op':'add','flowtable':'@ft'}}]}}]}
 (t/'doc.json').write_text(json.dumps(doc))
 (t/'nft').write_text('#!/bin/sh\ncase "$*" in\n "-j list chain inet fw4 forward") cat "$FIXTURE/doc.json" ;;\n "-c -f -") cat > "$FIXTURE/batch"; test ! -e "$FIXTURE/fail" ;;\n *) exit 32 ;;\nesac\n')
 for x in ('ip','nft'):(t/x).chmod(0o755)
 source=rpc.read_text().replace('/usr/share/airoha-qos-compat/app_signatures.json',str(catalog)).replace('/tmp/dhcp.leases',str(t/'leases')).replace('/usr/sbin/airoha-qos-native',str(t/'controller'))
 source=source[:source.index("return {\n\t'luci.airoha-qos-compat':")]
 runner=t/'preview.uc';runner.write_text(source+"printf('%J\\n',preview(json(ARGV[0])));\n")
 good=dict(mac='02:00:00:00:00:01',app_ids=['04056'],up_kbps=1000,down_kbps=768)
 def run(req):return json.loads(subprocess.check_output([*args,str(runner),json.dumps(req)],env=env,text=True))
 res=run(good)
 assert res['ok'] and not res['ready'] and res['nft_check'],res
 assert res['group']==11 and len(res['domains'])==6
 assert res['scope']['ipv4']==['192.0.2.2'] and len(res['scope']['ipv6'])==1
 assert res['rate']['dl_kbps']==768
 batch=(t/'batch').read_text()
 assert batch==res['scope']['batch'] and 'ct reply ip6 saddr !=' in batch and 'ct original ip saddr !=' in batch
 assert 'flush' not in batch and 'ct mark' not in batch
 rules=res['payload'].strip().splitlines()
 assert rules[0]=='begin' and rules[-1]=='commit' and len(rules)==8
 assert all(r.startswith('dom ') and r.endswith(' 11') for r in rules[1:-1]), rules
 (t/'batch').unlink()
 assert not run(dict(good,mac='02:00:00:00:00:99'))['ok'];assert not (t/'batch').exists()
 assert not run(dict(good,up_kbps=-1))['ok'];assert not (t/'batch').exists()
 assert not run(dict(good,app_ids=['01004']))['ok'];assert not (t/'batch').exists()
 doc['nftables'][0]['rule']['expr'].append({'counter':None})
 (t/'doc.json').write_text(json.dumps(doc))
 assert not run(good)['ok'];assert not (t/'batch').exists()
 doc['nftables'][0]['rule']['expr'].pop();(t/'doc.json').write_text(json.dumps(doc))
 (t/'fail').touch();res=run(good);assert not res['ok'] and not res['ready'] and not res['nft_check'],res
 # Controller RPC is root-only in device; this fixture uses root-mapped test
 # namespace. The new preflight may only request the check entry, never test.
 if os.geteuid()==0:
  (t/'ubus').write_text('#!/bin/sh\n[ "$*" = "call network.interface.wan status" ] || exit 31\nprintf \'%s\\n\' \'{"up":true,"l3_device":"lan1"}\'\n')
  (t/'controller').write_text('#!/usr/bin/python3\nimport sys,json,os\nassert sys.argv[1]=="check" and len(sys.argv)==3\nr=json.loads(sys.argv[2]);assert r["mac"]=="02:00:00:00:00:01" and r["ipv4"]==["192.0.2.2"] and r["wan"]=="lan1"\nopen(os.environ["FIXTURE"]+"/checked","w").write("check")\nprint(json.dumps(dict(ok=True,ready=False,reason="GUARDED_CHECK_ONLY",old_offload_snapshot_complete=True,old_offload_snapshot_zero=False)))\n')
  for x in ('ubus','controller'):(t/x).chmod(0o700)
  runner.write_text(source+"printf('%J\\n',native_check(json(ARGV[0])));\n")
  p=run(good);assert p['ok'] and not p['ready'] and p['old_offload_snapshot_complete'] and not p['old_offload_snapshot_zero'],p
  assert (t/'checked').read_text()=='check';(t/'checked').unlink()
  assert not run(dict(good,mac='02:00:00:00:00:99'))['ok'] and not (t/'checked').exists()
print('Native RPC, actual allocator, exact scoped payload, nft check invocation and negative paths PASS (fixture commands)')
