#!/usr/bin/env python3
"""Build independent unsigned bounded-test controller APK from exact staged files."""
from pathlib import Path
import argparse,hashlib,os,re,shutil,subprocess,tempfile
p=argparse.ArgumentParser();p.add_argument('--apk',required=True,type=Path);p.add_argument('--proc-writer',required=True,type=Path);p.add_argument('--out',required=True,type=Path)
a=p.parse_args()
if os.geteuid()!=0 or os.getegid()!=0:
 raise SystemExit('Use isolated root-mapped user namespace or fakeroot')
def run(*x):return subprocess.check_output([str(v) for v in x],text=True,stderr=subprocess.STDOUT,env=dict(os.environ,SOURCE_DATE_EPOCH='0'))
assert 'AArch64' in run('readelf','-h',a.proc_writer)
pkg=Path(__file__).resolve().parent.parent/'airoha-qos-native-controller'
a.out.mkdir(parents=True,exist_ok=True)
out=a.out/'airoha-qos-native-controller-1.0.0-r1.apk';assert not out.exists()
with tempfile.TemporaryDirectory(prefix='native-controller-apk-') as tmp:
 t=Path(tmp);tree=t/'tree';shutil.copytree(pkg/'root',tree)
 wrapper=tree/'usr/sbin/airoha-qos-native';ctl=tree/'usr/libexec/airoha-qos-native-controller.uc'
 wrapper.chmod(0o700);ctl.chmod(0o700)
 helper=tree/'usr/libexec/airoha-qos-native-proc-write'
 shutil.copyfile(a.proc_writer,helper);helper.chmod(0o700)
 listing=tree/'lib/apk/packages/airoha-qos-native-controller.list';listing.parent.mkdir(parents=True)
 listing.write_text(''.join('/'+str(x.relative_to(tree))+'\n' for x in sorted(tree.rglob('*')) if x.is_file()))
 meta={'name':'airoha-qos-native-controller','version':'1.0.0-r1','arch':'aarch64_cortex-a53','license':'GPL-2.0-only','origin':'airoha-qos-native-controller','description':'Root-only bounded scoped native controller; explicit test only','depends':'libc libgcc1 ucode ucode-mod-fs luci-app-airoha-qos-compat>=1.0.0-r4 kmod-airoha-dpi-native airoha-qos-scope-probe>=1.0.0-r2 airoha-qos-nft-guard'}
 cmd=[a.apk,'mkpkg']
 for k,v in meta.items():cmd+=['--info',k+':'+v]
 run(*cmd,'--files',tree,'--output',out)
 ex=t/'ex';ex.mkdir();run(a.apk,'--allow-untrusted','extract','--no-chown','--destination',ex,out)
 files=lambda d:{str(x.relative_to(d)):hashlib.sha256(x.read_bytes()).hexdigest() for x in d.rglob('*') if x.is_file()}
 assert files(tree)==files(ex) and not (ex/'etc').exists()
 dump=run(a.apk,'adbdump',out)
 owners=re.findall(r'^\s+(?:user|group):\s+(\S+)',dump,re.M);assert owners and set(owners)=={'root'}
 (a.out/'airoha-qos-native-controller.adbdump.txt').write_text(dump)
 print('Controller APK exact extraction, root permissions and no service PASS')
 print(hashlib.sha256(out.read_bytes()).hexdigest(),out)
