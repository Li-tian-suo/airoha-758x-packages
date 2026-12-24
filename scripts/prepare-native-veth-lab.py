#!/usr/bin/env python3
"""Prepare a disposable native QoS test module; never build into the package tree."""
import argparse
import hashlib
import json
import pathlib
import shutil

def once(s, old, new):
    if s.count(old) != 1:
        raise ValueError("expected one exact source anchor: " + repr(old[:100]))
    return s.replace(old, new, 1)

def transform_main(s):
    s = once(s, '#include <net/net_namespace.h>', '#include <net/net_namespace.h>\n#include <net/rtnetlink.h>')
    guard = r'''
/* Generated lab-only source. Both endpoints and interface types are immutable. */
#if defined(AIROHA_SOC_BUS_HAS_ACNT) || defined(AIROHA_QOS_VERIFIED_OPENNPU_RPC)
#error "native QoS lab must not register hardware callbacks"
#endif
static bool lab_veth(const struct net_device *d, const char *name)
{
	const struct rtnl_link_ops *ops;
	if (!d || strcmp(d->name, name))
		return false;
	ops = READ_ONCE(d->rtnl_link_ops);
	return ops && ops->kind && !strcmp(ops->kind, "veth");
}
static bool lab_pair(const struct net_device *in, const struct net_device *out)
{
	return (lab_veth(in, "dlab24l") && lab_veth(out, "dlab24r")) ||
	       (lab_veth(in, "dlab24r") && lab_veth(out, "dlab24l"));
}
static bool lab_devices_ready(void)
{
	bool ok;
	rcu_read_lock();
	ok = lab_pair(dev_get_by_name_rcu(&init_net, "dlab24l"),
		      dev_get_by_name_rcu(&init_net, "dlab24r"));
	rcu_read_unlock();
	return ok;
}
static bool lab_tuple_pair(const struct nf_conntrack_tuple *t)
{
	if (t->src.l3num == NFPROTO_IPV4) {
		__be32 a = htonl(0xc0000202U), b = htonl(0xc6336402U);
		return (t->src.u3.ip == a && t->dst.u3.ip == b) ||
		       (t->src.u3.ip == b && t->dst.u3.ip == a);
	}
	if (t->src.l3num == NFPROTO_IPV6) {
		struct in6_addr a, b;
		if (!in6_pton("2001:db8:24:1::2", -1, a.s6_addr, -1, NULL) ||
		    !in6_pton("2001:db8:24:2::2", -1, b.s6_addr, -1, NULL))
			return false;
		return (ipv6_addr_equal(&t->src.u3.in6, &a) && ipv6_addr_equal(&t->dst.u3.in6, &b)) ||
		       (ipv6_addr_equal(&t->src.u3.in6, &b) && ipv6_addr_equal(&t->dst.u3.in6, &a));
	}
	return false;
}
static bool lab_exact_ct(const struct nf_conn *ct)
{
	return lab_tuple_pair(&ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple) &&
	       lab_tuple_pair(&ct->tuplehash[IP_CT_DIR_REPLY].tuple);
}
extern bool dpi_lab_scope_exact(void);
static void lab_no_global_flush(void) { }
'''
    s = once(s, '#include "airoha_npu_mbox.h"\n', '#include "airoha_npu_mbox.h"\n#include <linux/inet.h>\n' + guard)
    s = once(s, '\t.enabled = true,', '\t.enabled = false,')
    s = once(s, '\t.anti_bt = true,', '\t.anti_bt = false,')
    s = once(s, '\t.audit_enabled = true,', '\t.audit_enabled = false,')
    s = once(s, '\tif (!qos_enabled && !audit_enabled', '\tif (!state || !lab_pair(state->in, state->out))\n\t\treturn NF_ACCEPT;\n\n\tif (!qos_enabled && !audit_enabled')
    s = once(s, '\tot = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;', '\tif (!lab_exact_ct(ct))\n\t\treturn NF_ACCEPT;\n\tot = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;')
    s = once(s, "static unsigned int dpi_dns_local_in_hook", "static __maybe_unused unsigned int dpi_dns_local_in_hook")
    # Do not register a local-DNS hook in the lab.
    s = once(s, '\t{\n\t\t.hook = dpi_dns_local_in_hook,\n\t\t.pf = NFPROTO_INET,\n\t\t.hooknum = NF_INET_LOCAL_IN,\n\t\t.priority = NF_IP_PRI_MANGLE + 4,\n\t},\n', '')
    s = once(s, '\tret = dpi_scope_init();\n\tif (ret)\n\t\treturn ret;', '\tret = dpi_scope_init();\n\tif (ret)\n\t\treturn ret;\n\tif (!dpi_lab_scope_exact() || !lab_devices_ready())\n\t\treturn -EINVAL;\n\tpr_info("LAB ONLY: native QoS veth test\\n");')
    if s.count('nf_flow_table_cleanup(NULL);') != 3:
        raise ValueError('unexpected global cleanup sites')
    s = s.replace('nf_flow_table_cleanup(NULL);', 'lab_no_global_flush();')
    s = once(s, 'MODULE_DESCRIPTION("', 'MODULE_DESCRIPTION("LAB ONLY: ')
    return s

def transform_proc(s):
    s = once(s, 'if (strcmp(line, "flush_offload") == 0) {\n\t\t\tnf_flow_table_cleanup(NULL);\n\t\t\tcontinue;\n\t\t}', 'if (strcmp(line, "flush_offload") == 0) {\n\t\t\tkfree(kbuf);\n\t\t\treturn -EOPNOTSUPP;\n\t\t}')
    s = once(s, '\tif (was_offloaded)\n\t\tnf_flow_table_cleanup(NULL);', '\t/* Lab reclassification is not exposed; never flush production flows. */\n\t(void)was_offloaded;')
    s = s.replace('"airoha_dpi"', '"airoha_dpi_lab"')
    s = once(s, '\t    !proc_create("reclassify", 0200, dpi_proc_dir, &reclassify_fops) ||\n', '')
    s = once(s, '\t    !proc_create("hw_hosts", 0600, dpi_proc_dir, &hw_hosts_fops) ||\n\t    !proc_create("npu_offload", 0600, dpi_proc_dir, &npu_offload_fops)) {', '\t    false) {')
    if 'nf_flow_table_cleanup(NULL)' in s:
        raise ValueError('global cleanup left in proc')
    return s

def transform_scope(s):
    return s + r'''
/* The test module refuses to load with ANY other scope. */
bool dpi_lab_scope_exact(void);
bool dpi_lab_scope_exact(void)
{
	struct in6_addr a;
	return n4 == 1 && scoped4[0] == htonl(0xc0000202U) &&
	       n6 == 1 && in6_pton("2001:db8:24:1::2", -1, a.s6_addr, -1, NULL) &&
	       ipv6_addr_equal(&scoped6[0], &a);
}
'''

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=pathlib.Path)
    p.add_argument('output', type=pathlib.Path)
    a = p.parse_args()
    src, out = a.source.resolve(), a.output.resolve()
    if out.exists() or out == src or src in out.parents:
        p.error("output must be a new directory outside the source tree")
    rel = pathlib.Path("airoha-dataplane-core/kmod-airoha-dpi/src")
    d = out / rel
    d.mkdir(parents=True)
    for include in ["airoha-soc-specs/include", "airoha-dataplane-core/include"]:
        shutil.copytree(src / include, out / include)
    manifest = {}
    transforms = {"dpi_main.c":transform_main,"dpi_proc.c":transform_proc,
                  "dpi_scope.c":transform_scope}
    for f in sorted((src / rel).iterdir()):
        if not f.is_file() or (f.suffix not in (".c", ".h") and f.name != "Makefile"):
            continue
        data = f.read_text(encoding="utf-8")
        if f.name in transforms:
            data = transforms[f.name](data)
        if f.name == "Makefile":
            data = once(data, "obj-m += airoha_dpi.o", "obj-m += airoha_dpi_lab.o")
            data = once(data, "airoha_dpi-y :=", "airoha_dpi_lab-y :=")
        dest = d/f.name
        dest.write_text(data,encoding="utf-8",newline="\n")
        manifest[f.name] = {"baseline":hashlib.sha256(f.read_bytes()).hexdigest(),
                            "lab":hashlib.sha256(dest.read_bytes()).hexdigest()}
    (out/"lab-source-manifest.json").write_text(json.dumps(manifest,indent=2)+"\n",encoding="utf-8")
    print(d)

if __name__ == "__main__":
    main()
