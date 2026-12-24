#!/usr/bin/env python3
"""Compile the exact generated lab guard with minimal host mocks."""
import argparse
import pathlib
import subprocess
import tempfile

def function(s, name):
    start = s.index(name + "(")
    start = s.rfind("\n", 0, start) + 1
    i = s.index("{", start)
    depth = 1
    j = i + 1
    while depth:
        depth += (s[j] == "{") - (s[j] == "}")
        j += 1
    return s[start:j]

MOCK = r'''
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include <arpa/inet.h>
#include <stdio.h>
typedef uint32_t __be32;
#define READ_ONCE(x) (x)
#define NFPROTO_IPV4 2
#define NFPROTO_IPV6 10
#define IP_CT_DIR_ORIGINAL 0
#define IP_CT_DIR_REPLY 1
struct rtnl_link_ops { const char *kind; };
struct net_device { const char *name; const struct rtnl_link_ops *rtnl_link_ops; };
union addr { uint32_t ip; struct in6_addr in6; };
struct nf_conntrack_tuple { struct { int l3num; union addr u3; } src; struct { union addr u3; } dst; };
struct nf_conn { struct { struct nf_conntrack_tuple tuple; } tuplehash[2]; };
static bool in6_pton(const char *s, int n, unsigned char *out, int delim, const char **end) {
    (void)n; (void)delim; (void)end;
    return inet_pton(AF_INET6, s, out) == 1;
}
static bool ipv6_addr_equal(const struct in6_addr *a,const struct in6_addr *b) {
    return !memcmp(a,b,sizeof(*a));
}
static unsigned n4,n6;
static __be32 scoped4[64];
static struct in6_addr scoped6[64];
'''
CASES = r'''
int main(void) {
    struct rtnl_link_ops v={"veth"}, eth={"ether"}, none={NULL};
    struct net_device l={"dlab24l",&v},r={"dlab24r",&v},
        wrong={"lan1",&v}, fake={"dlab24r",&eth}, invalid={"dlab24r",&none}, noops={"dlab24r",NULL};
    assert(lab_pair(&l,&r) && lab_pair(&r,&l));
    assert(!lab_pair(&l,&l) && !lab_pair(&l,&wrong) && !lab_pair(&l,&fake));
    assert(!lab_pair(&l,&invalid) && !lab_pair(&l,&noops) && !lab_pair(NULL,&r));
    struct nf_conn c={0};
    struct nf_conntrack_tuple *o=&c.tuplehash[0].tuple,*q=&c.tuplehash[1].tuple;
    o->src.l3num=q->src.l3num=NFPROTO_IPV4;
    o->src.u3.ip=q->dst.u3.ip=htonl(0xc0000202U);
    o->dst.u3.ip=q->src.u3.ip=htonl(0xc6336402U);
    assert(lab_exact_ct(&c));
    q->dst.u3.ip=htonl(0xc0000203U); assert(!lab_exact_ct(&c));
    q->dst.u3.ip=htonl(0xc0000202U); o->dst.u3.ip=htonl(0x08080808U);
    assert(!lab_exact_ct(&c));
    o->src.l3num=q->src.l3num=NFPROTO_IPV6;
    assert(inet_pton(AF_INET6,"2001:db8:24:1::2",&o->src.u3.in6)==1);
    assert(inet_pton(AF_INET6,"2001:db8:24:2::2",&o->dst.u3.in6)==1);
    q->dst.u3.in6=o->src.u3.in6; q->src.u3.in6=o->dst.u3.in6;
    assert(lab_exact_ct(&c));
    q->dst.u3.in6.s6_addr[15]=3; assert(!lab_exact_ct(&c));
    q->dst.u3.in6=o->src.u3.in6; o->src.l3num=0; assert(!lab_exact_ct(&c));
    assert(!dpi_lab_scope_exact());
    n4=n6=1;scoped4[0]=htonl(0xc0000202U);scoped6[0]=q->dst.u3.in6;
    assert(dpi_lab_scope_exact());
    n4=2;assert(!dpi_lab_scope_exact()); n4=1;
    scoped4[0]=htonl(0xc0000203U);assert(!dpi_lab_scope_exact());
    scoped4[0]=htonl(0xc0000202U);scoped6[0].s6_addr[15]=3;
    assert(!dpi_lab_scope_exact());
    puts("native lab guard: veth identity, IPv4/IPv6 exact endpoint pair and immutable scope PASS");
    return 0;
}
'''
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("generated_src",type=pathlib.Path)
    a=p.parse_args()
    m=(a.generated_src/"dpi_main.c").read_text()
    q=(a.generated_src/"dpi_scope.c").read_text()
    code=MOCK+"\n".join(function(m,n) for n in ["lab_veth","lab_pair","lab_tuple_pair","lab_exact_ct"])+function(q,"dpi_lab_scope_exact")+CASES
    # Exact generated hooks must guard before normal private conntrack admission.
    hook=m[m.index("static unsigned int dpi_forward_hook"):]
    assert hook.index("!lab_pair(state->in, state->out)") < hook.index("dpi_ct_state_admit")
    assert hook.index("!lab_exact_ct(ct)") < hook.index("dpi_ct_state_admit")
    assert "nf_flow_table_cleanup(NULL)" not in m
    proc=(a.generated_src/"dpi_proc.c").read_text()
    assert "nf_flow_table_cleanup(NULL)" not in proc
    assert 'proc_mkdir("airoha_dpi_lab", NULL)' in proc
    for endpoint in ["reclassify","hw_hosts","npu_offload"]:
        assert 'proc_create("'+endpoint+'"' not in proc
    with tempfile.TemporaryDirectory() as td:
        d=pathlib.Path(td); c=d/"guard.c";binary=d/"guard"
        c.write_text(code)
        subprocess.run(["cc","-std=c11","-Wall","-Wextra","-Werror","-fsanitize=undefined",str(c),"-o",str(binary)],check=True)
        subprocess.run([str(binary)],check=True)
if __name__=="__main__":
    main()
