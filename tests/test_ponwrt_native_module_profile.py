#!/usr/bin/env python3
"""Generate actual kernel sources, check activation/privacy boundary and drift."""
from pathlib import Path
import tempfile,subprocess,hashlib,re,shutil
root=Path(__file__).resolve().parent.parent
rel=Path('airoha-dataplane-core/kmod-airoha-dpi/src')
generator=root/'scripts/prepare-native-scoped-module.py'
def hashes(tree):
 return {str(p.relative_to(tree)):hashlib.sha256(p.read_bytes()).hexdigest() for p in tree.rglob('*') if p.is_file()}
before=hashes(root/rel)
with tempfile.TemporaryDirectory(prefix='native-profile-') as tmp:
 t=Path(tmp);out=t/'generated'
 subprocess.run(['python3',str(generator),str(root),str(out)],check=True)
 src=out/rel
 main=(src/'dpi_main.c').read_text();proc=(src/'dpi_proc.c').read_text();npu=(src/'dpi_npu.c').read_text();pair=(src/'dpi_native_pair.c').read_text()
 assert 'obj-m += airoha_dpi_native.o' in (src/'Makefile').read_text()
 assert 'nf_flow_table_cleanup(' not in main+proc
 assert '__symbol_get' not in npu and 'symbol_get(' not in npu and 'airoha_npu_mbox_rpc(' not in npu
 assert '.enabled = false' in main and '.anti_bt = false' in main and '.audit_enabled = false' in main
 assert '.hook = dpi_dns_local_in_hook' not in main
 assert 'dpi_audit_ring = NULL; /* Aggregate-only profile. */' in main
 audit=main[main.index('void dpi_audit_emit('):main.index('void dpi_reset_stats_all(')]
 assert 'dpi_npu_enqueue_audit' not in audit and 'ev->' not in audit and 'memcpy(' not in audit
 # Guard ordering: no CT admission/inspection until explicit arm, pair,
 # IP scope and exact observed owner MAC are checked.
 hook=main[main.index('static unsigned int dpi_forward_hook('):main.index('static const struct nf_hook_ops')]
 ordered=['!dpi_native_armed()','qos_enabled = READ_ONCE','!dpi_scope_match_ct(ct)','!dpi_native_owner(owner_observed, owner_mac)','dpi_ct_state_admit(ct']
 assert sorted(hook.index(x) for x in ordered)==[hook.index(x) for x in ordered]
 assert 'n->dev == outdev' in main
 assert 'register_netdevice_notifier_net' in pair and 'NETDEV_UNREGISTER' in pair and 'NETDEV_GOING_DOWN' in pair and 'NETDEV_CHANGENAME' in pair
 assert 'synchronize_net();' in pair
 # All accessible control writes are serialized and forbidden while armed,
 # except strict, token-qualified config disarm.
 registrations=re.findall(r'proc_create\("([^"]+)"',proc)
 assert registrations==['status','apps','config','rules','blocked_macs','group_stats','host_limits'],registrations
 assert 'proc_mkdir("airoha_dpi_native"' in proc
 for name in ['rules_write','blocked_macs_write','group_stats_write','host_limits_write']:
  fn=proc[proc.index('static ssize_t '+name+'('):].split('\n}\n',1)[0]
  assert 'mutex_lock(&dpi_native_control_lock)' in fn and 'dpi_native_armed()' in fn and '-EBUSY' in fn and '_impl(' in fn
 config=proc[proc.index('static ssize_t config_write('):].split('\n}\n',1)[0]
 assert 'dpi_native_arm(line + 7, false)' in config and 'if (staged_rs)' in config and 'ret = -EOPNOTSUPP' in config
 assert 'memchr(kbuf' in config and 'strchr(line' in config
 assert 'WRITE_ONCE(dpi_cfg.enabled,' not in config and 'WRITE_ONCE(dpi_cfg.audit_dns,' not in config
 # Mutation of the upstream anchor must be refused, not auto-adapted.
 drift=t/'drift'
 for path in [rel,Path('airoha-dataplane-core/kmod-airoha-dpi-native/src'),Path('airoha-soc-specs/include'),Path('airoha-dataplane-core/include')]:
  shutil.copytree(root/path,drift/path)
 m=drift/rel/'dpi_main.c';m.write_text(m.read_text().replace('.enabled = true,','.enabled = false,',1))
 assert subprocess.run(['python3',str(generator),str(drift),str(t/'bad')],capture_output=True).returncode!=0
assert hashes(root/rel)==before
print('Generated native module: scoped guard ordering, fixed-off hardware/logs, exact proc surface, frozen writes, drift rejection PASS')
