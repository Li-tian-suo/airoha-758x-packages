#!/usr/bin/env python3
"""Plan narrowly scoped routed fw4 offload exclusion. Never calls nft or applies rules."""
import argparse, ipaddress, json
TARGET=("inet","fw4","forward")
TAG4="ponwrt-qos-compat-v4";TAG6="ponwrt-qos-compat-v6"
ORIGINAL=[{"match":{"op":"==","left":{"meta":{"key":"l4proto"}},"right":{"set":["tcp","udp"]}}},{"flow":{"op":"add","flowtable":"@ft"}}]
def target_rules(doc):
 return [x["rule"] for x in doc.get("nftables",[]) if "rule" in x and tuple(x["rule"].get(k) for k in ("family","table","chain"))==TARGET]
def handle(r):
 h=r.get("handle")
 if type(h) is not int or h<1:raise ValueError("missing or invalid rule handle")
 return h
def addresses(items,version):
 result=set()
 for item in items:
  a=ipaddress.ip_address(item)
  if a.version!=version or a.is_unspecified or a.is_multicast or a.is_loopback or a.is_link_local:raise ValueError("unsupported routed address")
  result.add(a)
 if len(result)>64:raise ValueError("test device address limit")
 return [str(a) for a in sorted(result)]
def plan(doc,v4,v6):
 rules=target_rules(doc)
 flows=[r for r in rules if any("flow" in e for e in r.get("expr",[]))]
 if len(flows)!=1 or flows[0].get("expr")!=ORIGINAL or flows[0].get("comment"):raise ValueError("expected one unmodified fw4 flow-add rule")
 x4=addresses(v4,4);x6=addresses(v6,6)
 if not x4 and not x6:raise ValueError("no test device addresses")
 h=handle(flows[0])
 def spec(fam,ips,tag):
  rule=f"meta nfproto ipv{fam}"
  if ips:
   ip='ip' if fam==4 else 'ip6'
   aset="{ "+", ".join(ips)+" }"
   rule+=f" ct original {ip} saddr != {aset} ct reply {ip} saddr != {aset}"
  return rule+' meta l4proto { tcp, udp } flow add @ft comment "'+tag+'"'
 return f"insert rule inet fw4 forward position {h} {spec(6,x6,TAG6)}\nreplace rule inet fw4 forward handle {h} {spec(4,x4,TAG4)}\n"
def rollback(doc):
 rules=target_rules(doc);r4=[r for r in rules if r.get("comment")==TAG4];r6=[r for r in rules if r.get("comment")==TAG6]
 if not r4 and not r6:return ""
 if len(r4)!=1 or len(r6)!=1:raise ValueError("ambiguous partial gate; refusing blind restore")
 for r in [r4[0],r6[0]]:
  if r["expr"][-1]!={"flow":{"op":"add","flowtable":"@ft"}}:raise ValueError("unexpected modified gate")
 return f"replace rule inet fw4 forward handle {handle(r4[0])} meta l4proto {{ tcp, udp }} flow add @ft\ndelete rule inet fw4 forward handle {handle(r6[0])}\n"
if __name__=="__main__":
 a=argparse.ArgumentParser(description=__doc__);a.add_argument("json_file");a.add_argument("--ipv4",action="append",default=[]);a.add_argument("--ipv6",action="append",default=[]);a.add_argument("--rollback",action="store_true");args=a.parse_args()
 with open(args.json_file,encoding="utf8") as f:doc=json.load(f)
 print(rollback(doc) if args.rollback else plan(doc,args.ipv4,args.ipv6),end="")

