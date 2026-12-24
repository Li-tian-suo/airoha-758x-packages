#!/usr/bin/env python3
"""Package the private, generation-guarded nft writer; never install it."""
from pathlib import Path
import argparse,hashlib,os,re,shutil,subprocess,tempfile
p=argparse.ArgumentParser();p.add_argument('--apk',required=True,type=Path)
p.add_argument('--nft',required=True,type=Path);p.add_argument('--lib',required=True,type=Path);p.add_argument('--out',required=True,type=Path)
a=p.parse_args()
if os.geteuid()!=0 or os.getegid()!=0:
 raise SystemExit('Use isolated root-mapped user namespace or fakeroot')
def run(*x):return subprocess.check_output([str(v) for v in x],text=True,stderr=subprocess.STDOUT,env=dict(os.environ,SOURCE_DATE_EPOCH='0'))
assert '[libnftables-ponwrt-guard.so.1]' in run('readelf','-d',a.nft) and '[libnftables.so.1]' not in run('readelf','-d',a.nft)
assert '[libnftables-ponwrt-guard.so.1]' in run('readelf','-d',a.lib)
assert 'AArch64' in run('readelf','-h',a.nft) and 'AArch64' in run('readelf','-h',a.lib)
assert b'PonWrt guarded writer requires' in a.lib.read_bytes()
a.out.mkdir(parents=True,exist_ok=True)
out=a.out/'airoha-qos-nft-guard-1.1.7-r1.apk'
assert not out.exists()
with tempfile.TemporaryDirectory(prefix='ponwrt-nft-guard-') as tmp:
 t=Path(tmp);tree=t/'tree';priv=tree/'usr/libexec/airoha-qos-nft-guard';priv.mkdir(parents=True)
 priv.chmod(0o700)
 shutil.copyfile(a.nft,priv/'nft');(priv/'nft').chmod(0o700)
 shutil.copyfile(a.lib,priv/'libnftables-ponwrt-guard.so.1');(priv/'libnftables-ponwrt-guard.so.1').chmod(0o600)
 wrap=tree/'usr/libexec/airoha-qos-nft-guarded'
 wrap.write_text('''#!/bin/sh
# Only an explicit checked batch or commit from stdin; kernel validates genid.
case "${PONWRT_NFT_EXPECT_GENID:-}" in ''|0|*[!0-9]*) exit 2 ;; esac
case "$*" in '-c -f -'|'-f -') ;; *) exit 2 ;; esac
d=/usr/libexec/airoha-qos-nft-guard
[ -r "$d/libnftables-ponwrt-guard.so.1" ] || exit 3
unset LD_PRELOAD LD_LIBRARY_PATH
export LD_LIBRARY_PATH="$d"
exec "$d/nft" "$@"
''')
 wrap.chmod(0o700)
 listing=tree/'lib/apk/packages/airoha-qos-nft-guard.list';listing.parent.mkdir(parents=True)
 listing.write_text(''.join('/'+str(v.relative_to(tree))+'\n' for v in sorted(tree.rglob('*')) if v.is_file()))
 meta={'name':'airoha-qos-nft-guard','version':'1.1.7-r1','arch':'aarch64_cortex-a53','license':'GPL-2.0','origin':'airoha-qos-nft-guard','description':'Private nft generation-guarded writer, no automatic activation','depends':'libc libgcc1 libmnl0 libnftnl11 jansson4 kmod-nft-core'}
 cmd=[a.apk,'mkpkg']
 for k,v in meta.items():cmd+=['--info',k+':'+v]
 run(*cmd,'--files',tree,'--output',out)
 ex=t/'ex';ex.mkdir();run(a.apk,'--allow-untrusted','extract','--no-chown','--destination',ex,out)
 files=lambda d:{str(x.relative_to(d)):hashlib.sha256(x.read_bytes()).hexdigest() for x in d.rglob('*') if x.is_file()}
 assert files(tree)==files(ex) and not (ex/'usr/sbin/nft').exists() and not (ex/'usr/lib/libnftables.so.1').exists() and not (ex/'etc').exists()
 dump=run(a.apk,'adbdump',out);owners=re.findall(r'^\s+(?:user|group):\s+(\S+)',dump,re.M)
 assert owners and set(owners)=={'root'}
 (a.out/'airoha-qos-nft-guard.adbdump.txt').write_text(dump)
 print('Private writer exact extraction and unique SONAME PASS')
 print(hashlib.sha256(out.read_bytes()).hexdigest(),out)
