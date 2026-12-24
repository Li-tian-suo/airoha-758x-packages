#!/usr/bin/env python3
"""Native ucode runtime test for the read-only compatibility RPC."""
from pathlib import Path
import json, os, subprocess, tempfile
root=Path(__file__).resolve().parent.parent
pkg=root/"luci-app-airoha-qos-compat"
rpc=pkg/"root/usr/share/rpcd/ucode/luci.airoha-qos-compat"
catalog=pkg/"root/usr/share/airoha-qos-compat/app_signatures.json"
source=rpc.read_text(encoding="utf-8")
assert catalog.read_bytes()==(root/"luci-app-airoha-qos/root/usr/share/airoha-qos/app_signatures.json").read_bytes()
acl=json.loads((pkg/"root/usr/share/rpcd/acl.d/luci-app-airoha-qos-compat.json").read_text())
assert "write" not in acl["luci-app-airoha-qos-compat"]
ucode=os.environ.get("UCODE","ucode")
with tempfile.TemporaryDirectory(prefix="qos-compat-rpc-") as tmp:
 t=Path(tmp)
 modules=t/"modules"; modules.mkdir()
 staged=modules/"airoha_compat"
 subprocess.run(["python3",str(root/"scripts/stage-ponwrt-compat-modules.py"),str(root/"luci-app-airoha-qos/root/usr/share/ucode/airoha"),str(staged)],check=True)
 (staged/"scope_inventory.uc").write_bytes((pkg/"root/usr/share/ucode/airoha_compat/scope_inventory.uc").read_bytes())
 ucmd=[ucode,"-L",str(modules)]
 # Compile actual, unchanged production RPC program.
 subprocess.run([*ucmd,"-c,dynlink=fs","-o",str(t/"compiled.uc"),str(rpc)],check=True)
 # Substitute isolated fixture paths only; execute the same actual parser.
 status=t/"status";apps=t/"apps";native=t/"native_status";native_apps=t/"native_apps"
 s=source.replace("/proc/airoha_dpi/status",str(status)).replace("/proc/airoha_dpi/apps",str(apps)).replace("/proc/airoha_dpi_native/status",str(native)).replace("/proc/airoha_dpi_native/apps",str(native_apps)).replace("/usr/share/airoha-qos-compat/app_signatures.json",str(catalog))
 s=s[:s.index("return {\n\t'luci.airoha-qos-compat':")]+"""printf('%J\\n', overview());\n"""
 f=t/"test.uc";f.write_text(s)
 def run():
  return json.loads(subprocess.check_output([*ucmd,str(f)],text=True))
 missing=run()
 assert missing["available"] is False and missing["counters"]=={} and missing["apps"]==[]
 assert missing["catalog_count"]==378 and missing["physical_enforcement"] is False
 status.write_text("dom_rules=879\nsig_rules=25\napps_count=326\nprivate_state_entries=3\nhttp_hits=3\ninvalid_metric=99\nrate_shadow_seen=nope\n")
 apps.write_text("1\toaf_22002\tBilibili\t4\thttp\t3\t2176\t0\t0\t0\nuntrusted invalid row\n")
 res=run()
 assert res["available"] is True and res["counters"]["dom_rules"]=="879" and res["counters"]["apps_count"]=="326"
 assert "invalid_metric" not in res["counters"] and "rate_shadow_seen" not in res["counters"]
 assert res["apps"]==[{"id":"oaf_22002","name":"Bilibili","hits":"3","observed_bytes":"2176"}]
 assert res["hardware_telemetry"] is False and res["physical_enforcement"] is False
 native.write_text("native_pair_ready=1\nnative_armed=0\nnative_effective=0\nnative_identity_misses=2\n")
 conflict=run();assert conflict["module_conflict"] and not conflict["available"] and conflict["apps"]==[]
 status.unlink();native_apps.write_text(apps.read_text())
 n=run();assert n["module_profile"]=="native" and not n["native_kernel_effective"] and n["counters"]["native_identity_misses"]=="2"
 native.write_text("native_pair_ready=1\nnative_armed=1\nnative_effective=1\n")
 n=run();assert n["native_kernel_effective"] and not n["physical_enforcement"]
 native.write_text("native_pair_ready=0\nnative_armed=1\nnative_effective=1\n")
 assert not run()["native_kernel_effective"]
print("Native ucode compile/runtime: catalog 378, absent module, real counter filtering, app rows and no hardware claim PASS")
