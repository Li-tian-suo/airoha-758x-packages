#!/usr/bin/env python3
"""Package only the read-only native LuCI compatibility view, no services or kmods."""
from pathlib import Path
import argparse, hashlib, os, shutil, subprocess, tempfile
a=argparse.ArgumentParser();a.add_argument('--apk',required=True,type=Path);a.add_argument('--out',required=True,type=Path);args=a.parse_args()
if os.geteuid()!=0 or os.getegid()!=0:
 raise SystemExit('Use an isolated root-mapped user namespace or fakeroot for root:root APK metadata')
pkg=Path(__file__).resolve().parent.parent/'luci-app-airoha-qos-compat'
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
env=dict(os.environ,SOURCE_DATE_EPOCH='0')
def run(*x):return subprocess.check_output([str(v) for v in x],env=env,text=True,stderr=subprocess.STDOUT)
name='luci-app-airoha-qos-compat';ver='1.0.0-r2'
args.out.mkdir(parents=True,exist_ok=True);out=args.out/(name+'-'+ver+'.apk')
assert not out.exists()
with tempfile.TemporaryDirectory(prefix=name) as tmp:
 d=Path(tmp)/'root';d.mkdir()
 shutil.copytree(pkg/'root',d,dirs_exist_ok=True)
 run('python3',pkg.parent/'scripts/stage-ponwrt-compat-modules.py',pkg.parent/'luci-app-airoha-qos/root/usr/share/ucode/airoha',d/'usr/share/ucode/airoha_compat')
 shutil.copytree(pkg/'htdocs',d/'www')
 for p in d.rglob('*'):
  if p.is_file():p.chmod(0o644)
 listing=d/'lib/apk/packages'/(name+'.list');listing.parent.mkdir(parents=True,exist_ok=True)
 listing.write_text(''.join('/'+str(p.relative_to(d))+'\n' for p in sorted(d.rglob('*')) if p.is_file()))
 assert not (d/'etc').exists()
 meta={'name':name,'version':ver,'arch':'noarch','license':'GPL-2.0-only',
       'origin':'luci-app-airoha-qos-compat','description':'PonWrt native scoped policy preview, no activation',
       'depends':'luci-base rpcd-mod-ucode ucode-mod-fs nftables-json'}
 cmd=[args.apk,'mkpkg']
 for k,v in meta.items():cmd+=['--info',f'{k}:{v}']
 cmd+=['--files',d,'--output',out]
 run(*cmd)
 ext=Path(tmp)/'extracted';ext.mkdir()
 run(args.apk,'--allow-untrusted','extract','--no-chown','--destination',ext,out)
 files=lambda x:{str(p.relative_to(x)):sha(p) for p in x.rglob('*') if p.is_file()}
 assert files(d)==files(ext),'APK payload mismatch'
 dump=run(args.apk,'adbdump',out)
 import re
 owners=re.findall(r'^\s+(?:user|group):\s+(\S+)',dump,re.M)
 assert owners and set(owners)=={'root'},'APK file ownership is not root:root'
 (args.out/(name+'.adbdump.txt')).write_text(dump)
 print('APK exact extracted payload: PASS; no daemon or kmod. Unsigned test package.')
 print(sha(out),out)
