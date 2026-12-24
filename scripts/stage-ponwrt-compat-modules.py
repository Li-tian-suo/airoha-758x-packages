#!/usr/bin/env python3
"""Stage original policy compiler into a private namespace, no upstream service installed."""
from pathlib import Path
import argparse,re
NAMES=("audit_event","qos_hw","qos","ponwrt_flow_gate","ponwrt_policy_plan")
def stage(src,dst):
 src,dst=Path(src),Path(dst)
 dst.mkdir(parents=True,exist_ok=True)
 for name in NAMES:
  text=(src/(name+".uc")).read_text(encoding="utf-8")
  # Only namespace imports, not raw config paths or library semantics.
  text=re.sub(r"(['\"])airoha\.([a-z_]+)\1",lambda m: m[1]+"airoha_compat."+m[2]+m[1] if m[2] in NAMES else m[0],text)
  (dst/(name+".uc")).write_text(text,encoding="utf-8")
if __name__=="__main__":
 p=argparse.ArgumentParser();p.add_argument("src",type=Path);p.add_argument("dst",type=Path);a=p.parse_args();stage(a.src,a.dst)
