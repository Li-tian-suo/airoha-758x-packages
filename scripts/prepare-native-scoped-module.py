#!/usr/bin/env python3
"""Generate the independent, disarmed PonWrt native scope module.
Never modifies the original package or device. Exact anchors fail on drift.
"""
import argparse, hashlib, json, pathlib, shutil, re

def once(s,old,new):
    if s.count(old)!=1:
        raise ValueError("expected one source anchor: "+repr(old[:100]))
    return s.replace(old,new,1)

def function(s,signature,replacement):
    if s.count(signature)!=1:
        raise ValueError("function anchor: "+signature)
    start=s.index(signature)
    end=s.index('\n}\n',start)+3
    return s[:start]+replacement.strip()+'\n'+s[end:]

def transform_main(s):
    s=once(s,'#include "airoha_npu_mbox.h"','#include "airoha_npu_mbox.h"\n#include "dpi_native_pair.h"')
    for k in ('enabled','anti_bt','audit_enabled'):
        s=once(s,'\t.'+k+' = true,','\t.'+k+' = false,')
    # Global cleanup is never requested by these scoped private-state updates.
    s=once(s,'\tif (any_added || any_removed)\n\t\tnf_flow_table_cleanup(NULL);',
        '\t/* Retain private-state updates only. Controller owns scoped admission. */')
    s=once(s,'\tspin_unlock_bh(&dpi_flow_lock);\n\tnf_flow_table_cleanup(NULL);',
        '\tspin_unlock_bh(&dpi_flow_lock);\n\t/* Do not flush other conntrack/PPE entries. */')
    s=once(s,'\t\t\tnf_flow_table_cleanup(NULL);','\t\t\t/* ACNT excluded in this profile. */')
    # The vendor ACNT path is not part of this independently generated module.
    if s.count('#ifdef AIROHA_SOC_BUS_HAS_ACNT') != 6:
        raise ValueError("ACNT guard count changed")
    s=s.replace('#ifdef AIROHA_SOC_BUS_HAS_ACNT','#if 0 /* Native scope has no vendor ACNT callbacks. */')
    s=function(s,'void dpi_audit_emit(const struct dpi_tuple_key *key,',
        r'''void dpi_audit_emit(const struct dpi_tuple_key *key, const u8 *lan_mac,
                    bool has_mac, u8 cos, u8 source, u8 audit_grp,
                    u16 app_slot, const char *host, u64 bytes)
{
	/* Keep aggregate classification counters; do not record/export tuples. */
	(void)key; (void)lan_mac; (void)has_mac; (void)cos; (void)source;
	(void)audit_grp; (void)app_slot; (void)host; (void)bytes;
}''')
    s=function(s,'void dpi_format_wan_devs(char *buf, size_t buf_sz)\n{',
        r'''void dpi_format_wan_devs(char *buf, size_t buf_sz)
{
	if (buf && buf_sz)
		scnprintf(buf, buf_sz, "%s", dpi_native_wan_name());
}''')
    s=function(s,'static bool dpi_is_wan_ifname(const char *name)\n{',
        r'''static bool dpi_is_wan_ifname(const char *name)
{
	return name && !strcmp(name, dpi_native_wan_name());
}''')
    s=function(s,'static int dpi_pkt_dir_is_lan_in(const struct nf_hook_state *state)\n{',
        r'''static int dpi_pkt_dir_is_lan_in(const struct nf_hook_state *state)
{
	return dpi_native_direction(state);
}''')
    # Do not trust a source MAC without a complete Ethernet header. WAN->LAN
    # neighbor must belong to the exact routed bridge, not another interface.
    s=once(s,'\teh = eth_hdr(skb);\n\tif (!eh || !is_valid_ether_addr(eh->h_source))',
        '\tif (skb_mac_header(skb) < skb->head ||\n\t    skb_mac_header(skb) > skb_tail_pointer(skb) ||\n\t    skb_tail_pointer(skb) - skb_mac_header(skb) < ETH_HLEN)\n\t\treturn false;\n\teh = eth_hdr(skb);\n\tif (!is_valid_ether_addr(eh->h_source))')
    s=once(s,'\tif ((READ_ONCE(n->nud_state) & NUD_VALID) && n->dev &&\n\t    n->dev->addr_len == ETH_ALEN)',
        '\tif ((READ_ONCE(n->nud_state) & NUD_VALID) && n->dev == outdev &&\n\t    n->dev->addr_len == ETH_ALEN)')
    s=once(s,'\tbool qos_enabled = READ_ONCE(dpi_cfg.enabled);\n\tbool audit_enabled = READ_ONCE(dpi_cfg.audit_enabled);',
        '\tbool qos_enabled, audit_enabled;')
    s=once(s,'\tu32 rate_grp_mask = (u32)atomic_read(&dpi_rate_grp_mask);\n\tint host_lim_cnt = atomic_read(&dpi_host_lim_count);',
        '\tu32 rate_grp_mask;\n\tint host_lim_cnt;')
    s=once(s,'\tbool hw_host_has_mac = false;\n\tu8 hw_host_mac[ETH_ALEN];',
        '\tbool hw_host_has_mac = false;\n\tu8 hw_host_mac[ETH_ALEN];\n\tu8 owner_mac[ETH_ALEN];\n\tbool owner_observed;\n\tint native_dir = dpi_native_direction(state);')
    s=once(s,'\tif (!qos_enabled && !audit_enabled',
        '\tif (!dpi_native_armed() || native_dir < 0)\n\t\treturn NF_ACCEPT;\n\tqos_enabled = READ_ONCE(dpi_cfg.enabled);\n\taudit_enabled = READ_ONCE(dpi_cfg.audit_enabled);\n\trate_grp_mask = (u32)atomic_read(&dpi_rate_grp_mask);\n\thost_lim_cnt = atomic_read(&dpi_host_lim_count);\n\n\tif (!qos_enabled && !audit_enabled')
    s=once(s,'\tot = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;',
        '''	/* Exact owner proof before private CT admission or observation. */
	owner_observed = native_dir == 1 ?
		dpi_extract_lan_mac(skb, state->in, owner_mac) :
		dpi_extract_dst_lan_mac(skb, state->out, owner_mac);
	if (!dpi_native_owner(owner_observed, owner_mac)) {
		dpi_native_note_identity_miss();
		return NF_ACCEPT;
	}
	ot = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;''')
    # No DNS-local hook; no raw audit ring allocation.
    s=once(s,'static unsigned int dpi_dns_local_in_hook','static __maybe_unused unsigned int dpi_dns_local_in_hook')
    s=once(s,'\t{\n\t\t.hook = dpi_dns_local_in_hook,\n\t\t.pf = NFPROTO_INET,\n\t\t.hooknum = NF_INET_LOCAL_IN,\n\t\t.priority = NF_IP_PRI_MANGLE + 4,\n\t},\n','')
    s=once(s,'''	dpi_audit_ring = vzalloc(DPI_AUDIT_RING_SIZE * sizeof(*dpi_audit_ring));
	if (!dpi_audit_ring) {
		kvfree(dpi_app_ht);
		dpi_app_ht = NULL;
		kvfree(dpi_apps);
		dpi_apps = NULL;
		return -ENOMEM;
	}
''','\tdpi_audit_ring = NULL; /* Aggregate-only profile. */\n')
    # Hook registration occurs after proc setup, but remains inert until arm.
    # Pair-init failure shares the normal allocation cleanup path, without
    # attempting notifier removal when registration itself failed.
    s=once(s,'''	ret = nf_register_net_hooks(&init_net, dpi_nf_hooks, ARRAY_SIZE(dpi_nf_hooks));
	if (ret) {''','''	ret = dpi_native_pair_init();
	if (!ret) {
		ret = nf_register_net_hooks(&init_net, dpi_nf_hooks, ARRAY_SIZE(dpi_nf_hooks));
		if (ret)
			dpi_native_pair_exit();
	}
	if (ret) {'''.replace('dpi_native_pair_exit();','dpi_native_pair_exit();'))
    s=once(s,'\tnf_unregister_net_hooks(&init_net, dpi_nf_hooks, ARRAY_SIZE(dpi_nf_hooks));',
        '\tnf_unregister_net_hooks(&init_net, dpi_nf_hooks, ARRAY_SIZE(dpi_nf_hooks));\n\tdpi_native_pair_exit();')
    s=once(s,'MODULE_DESCRIPTION("Airoha clean-room first-packet L7 DPI, QUIC SNI, OpenAppFilter signature & audit ring engine")',
        'MODULE_DESCRIPTION("PonWrt native scoped DPI and app/host meter (disarmed by default)")')
    if 'nf_flow_table_cleanup(' in s:
        raise ValueError('global cleanup left in generated main')
    return s

CONFIG=r'''static ssize_t config_write(struct file *file, const char __user *ubuf,
				    size_t count, loff_t *ppos)
{
	char *kbuf, *line;
	ssize_t ret = -EOPNOTSUPP;
	if (!count || count > 128)
		return -EINVAL;
	kbuf = memdup_user_nul(ubuf, count);
	if (IS_ERR(kbuf))
		return PTR_ERR(kbuf);
	if (memchr(kbuf, '\0', count)) {
		kfree(kbuf);
		return -EINVAL;
	}
	line = strim(kbuf);
	if (strchr(line, '\n') || strchr(line, '\r') || !*line) {
		kfree(kbuf);
		return -EINVAL;
	}
	mutex_lock(&dpi_native_control_lock);
	if (!strncmp(line, "disarm=", 7)) {
		ret = dpi_native_arm(line + 7, false);
		goto out;
	}
	if (!strncmp(line, "arm=", 4)) {
		if (staged_rs)
			ret = -EBUSY;
		else
			ret = dpi_native_arm(line + 4, true);
		goto out;
	}
	/* Policy and settings are immutable for an armed transaction. */
	if (dpi_native_armed()) {
		ret = -EBUSY;
		goto out;
	}
	if (!dpi_native_pair_ready()) {
		ret = -ENODEV;
		goto out;
	}
	if (!strcmp(line, "audit_enabled=1") || !strcmp(line, "audit_enabled=0")) {
		WRITE_ONCE(dpi_cfg.audit_enabled, line[strlen(line)-1] == '1');
		ret = 0;
	} else if (!strcmp(line, "audit_quic=1") || !strcmp(line, "audit_quic=0")) {
		WRITE_ONCE(dpi_cfg.audit_quic, line[strlen(line)-1] == '1');
		ret = 0;
	} else if (!strcmp(line, "reset_stats")) {
		dpi_reset_stats_all();
		ret = 0;
	} else if (!strcmp(line, "clear_flows")) {
		dpi_clear_all_flows();
		ret = 0;
	} else if (!strcmp(line, "reset_block_stats")) {
		dpi_reset_block_stats();
		ret = 0;
	} else if (!strcmp(line, "enabled=0") || !strcmp(line, "anti_bt=0") ||
		   !strcmp(line, "audit_dns=0")) {
		/* Explicitly supported fixed-off modes, not silent success on enable. */
		ret = 0;
	} else if (!strncmp(line, "wan_devs=", 9) &&
		   !strcmp(line + 9, dpi_native_wan_name())) {
		ret = 0; /* Exact same immutable WAN, no state change. */
	}
out:
	mutex_unlock(&dpi_native_control_lock);
	kfree(kbuf);
	return ret ? ret : (ssize_t)count;
}'''

def wrap_mutation(s,name):
    signature='static ssize_t '+name+'(struct file *file, const char __user *ubuf,'
    if s.count(signature)!=1:
        raise ValueError('write anchor '+name)
    start=s.index(signature)
    end=s.index('\n}\n',start)+3
    old=s[start:end]
    impl=old.replace('static ssize_t '+name+'(', 'static ssize_t '+name+'_impl(',1)
    wrapper=r'''
static ssize_t NAME(struct file *file, const char __user *ubuf,
			    size_t count, loff_t *ppos)
{
	ssize_t ret;
	mutex_lock(&dpi_native_control_lock);
	if (dpi_native_armed())
		ret = -EBUSY;
	else if (!dpi_native_pair_ready())
		ret = -ENODEV;
	else
		ret = NAME_impl(file, ubuf, count, ppos);
	mutex_unlock(&dpi_native_control_lock);
	return ret;
}
'''.replace('NAME',name)
    return s[:start]+impl+'\n'+wrapper+s[end:]

def transform_proc(s):
    s=once(s,'#include "airoha-dpi.h"','#include "airoha-dpi.h"\n#include "dpi_native_pair.h"')
    s=function(s,'static ssize_t config_write(struct file *file, const char __user *ubuf,',CONFIG)
    # Do not expose an arbitrary-flow classifier or hardware control.
    s=function(s,'static ssize_t reclassify_write(struct file *file, const char __user *ubuf,',
        r'''static ssize_t reclassify_write(struct file *file, const char __user *ubuf,
				    size_t count, loff_t *ppos)
{
	return -EOPNOTSUPP;
}''')
    for name in ('rules_write','blocked_macs_write','group_stats_write','host_limits_write'):
        s=wrap_mutation(s,name)
    for name in ('flows','audit_log','reclassify'):
        s=once(s,'\t    !proc_create("'+name+'", '+('0200' if name=='reclassify' else '0400')+', dpi_proc_dir, &'+name+'_fops) ||\n','')
        s=once(s,'static const struct proc_ops '+name+'_fops','static const struct proc_ops '+name+'_fops __maybe_unused')
    s=once(s,'\t    !proc_create("host_limits", 0600, dpi_proc_dir, &host_limits_fops) ||\n\t    !proc_create("hw_hosts", 0600, dpi_proc_dir, &hw_hosts_fops) ||\n\t    !proc_create("npu_offload", 0600, dpi_proc_dir, &npu_offload_fops)) {',
        '\t    !proc_create("host_limits", 0600, dpi_proc_dir, &host_limits_fops)) {')
    for name in ('hw_hosts','npu_offload'):
        s=once(s,'static const struct proc_ops '+name+'_fops','static const struct proc_ops '+name+'_fops __maybe_unused')
    s=s.replace('"airoha_dpi"', '"airoha_dpi_native"')
    s=once(s,'\tseq_printf(m, "enabled=%u\\n", READ_ONCE(dpi_cfg.enabled) ? 1 : 0);',
        '''	seq_printf(m, "native_pair_ready=%u\\n", dpi_native_pair_ready());
	seq_printf(m, "native_armed=%u\\n", dpi_native_armed());
	seq_printf(m, "native_effective=%u\\n", dpi_native_armed() && dpi_native_pair_ready());
	seq_printf(m, "native_identity_misses=%llu\\n", (unsigned long long)dpi_native_identity_misses());
	seq_printf(m, "enabled=%u\\n", READ_ONCE(dpi_cfg.enabled) ? 1 : 0);''')
    if 'nf_flow_table_cleanup(' in s:
        raise ValueError('global cleanup left in generated proc')
    return s

NPU_STUB=r'''// SPDX-License-Identifier: GPL-2.0-only
/* Native profile: explicit inert NPU bridge. No symbol resolution or RPC. */
#include <linux/errno.h>
#include <linux/seq_file.h>
#include "airoha-dpi.h"
int dpi_npu_init(void) { return 0; }
void dpi_npu_exit(void) { }
void dpi_npu_enqueue_audit(const u8 mac[6], u8 grp_id, u8 l7_proto,
                           u32 rx_bytes, u32 tx_bytes) { }
void dpi_npu_schedule_rule_sync(void) { }
int dpi_npu_offload_show(struct seq_file *m, void *v) { return -EOPNOTSUPP; }
ssize_t dpi_npu_offload_write(struct file *file, const char __user *ubuf,
                              size_t count, loff_t *ppos) { return -EOPNOTSUPP; }
'''

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('source',type=pathlib.Path);p.add_argument('output',type=pathlib.Path)
    a=p.parse_args();src,out=a.source.resolve(),a.output.resolve()
    if out.exists() or out==src or src in out.parents:
        p.error('output must be new and outside source tree')
    rel=pathlib.Path('airoha-dataplane-core/kmod-airoha-dpi/src')
    own=src/'airoha-dataplane-core/kmod-airoha-dpi-native/src'
    dest=out/rel;dest.mkdir(parents=True)
    for inc in ['airoha-soc-specs/include','airoha-dataplane-core/include']:
        shutil.copytree(src/inc,out/inc)
    manifest={}
    for f in sorted((src/rel).iterdir()):
        if not f.is_file() or (f.suffix not in ('.c','.h') and f.name!='Makefile') or f.name.endswith('.mod.c'):
            continue
        s=f.read_text(encoding='utf-8')
        if f.name=='dpi_main.c':s=transform_main(s)
        if f.name=='dpi_proc.c':s=transform_proc(s)
        if f.name=='dpi_npu.c':s=NPU_STUB
        if f.name=='Makefile':
            s=once(s,'obj-m += airoha_dpi.o','obj-m += airoha_dpi_native.o')
            s=once(s,'airoha_dpi-y :=','airoha_dpi_native-y :=')
            s=once(s,'dpi_rate_lab_skb.o dpi_scope.o','dpi_rate_lab_skb.o dpi_scope.o dpi_native_pair.o')
        f2=dest/f.name;f2.write_text(s,encoding='utf-8',newline='\n')
        manifest[f.name]={'source':hashlib.sha256(f.read_bytes()).hexdigest(),'generated':hashlib.sha256(f2.read_bytes()).hexdigest()}
    for name in ('dpi_native_gate.h','dpi_native_pair.h','dpi_native_pair.c'):
        f=own/name;f2=dest/name;f2.write_text(f.read_text(encoding='utf-8'),encoding='utf-8',newline='\n')
        manifest[name]={'source':hashlib.sha256(f.read_bytes()).hexdigest(),'generated':hashlib.sha256(f2.read_bytes()).hexdigest()}
    (out/'native-source-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n',encoding='utf-8')
    print(dest)

if __name__=='__main__':
    main()
