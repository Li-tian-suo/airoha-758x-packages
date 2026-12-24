#!/usr/bin/env python3
"""Run actual scope code with mocked CT objects/libc numeric address parser."""
from pathlib import Path
import re,subprocess,tempfile
p=Path(__file__).resolve().parent.parent/'airoha-dataplane-core/kmod-airoha-dpi/src'
s=re.sub(r'^#include.*$', '',(p/'dpi_scope.c').read_text(),flags=re.M)
main=(p/'dpi_main.c').read_text();proc=(p/'dpi_proc.c').read_text()
assert 'if (!ct || ctinfo == IP_CT_UNTRACKED || !dpi_scope_match_ct(ct))' in main
assert main.count('|| !dpi_scope_match_ct(ct))')==2
assert 'if (!dpi_scope_match_ct(ct)) { nf_ct_put(ct); return -EPERM; }' in proc
stub=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <arpa/inet.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint32_t __be32;
#define GFP_KERNEL 0
#define NFPROTO_IPV4 AF_INET
#define NFPROTO_IPV6 AF_INET6
#define IP_CT_DIR_ORIGINAL 0
#define IP_CT_DIR_REPLY 1
#define module_param_string(...)
#define MODULE_PARM_DESC(...)
#define ipv6_addr_equal(a,b) (memcmp((a),(b),16)==0)
#define kfree free
static char *kstrdup(const char *s,int flags){(void)flags;return strdup(s);}
struct nf_conntrack_tuple {struct { unsigned int l3num;union { __be32 ip;struct in6_addr in6;}u3;}src;};
struct nf_conn { bool supported,dying; struct {struct nf_conntrack_tuple tuple;}tuplehash[2]; };
static bool dpi_ct_supported_zone(const struct nf_conn *ct){return ct&&ct->supported;}
static bool nf_ct_is_dying(const struct nf_conn *ct){return ct->dying;}
static bool in4_pton(const char *s,int len,u8 *a,int delim,const char **end){(void)len;(void)delim;*end=s+strlen(s);return inet_pton(AF_INET,s,a)==1;}
static bool in6_pton(const char *s,int len,u8 *a,int delim,const char **end){(void)len;(void)delim;*end=s+strlen(s);return inet_pton(AF_INET6,s,a)==1;}
"""
test=r"""
static void ip4(struct nf_conn *ct,int dir,const char *s) {
 ct->tuplehash[dir].tuple.src.l3num=AF_INET;
 assert(inet_pton(AF_INET,s,&ct->tuplehash[dir].tuple.src.u3.ip)==1);
}
static void ip6(struct nf_conn *ct,int dir,const char *s) {
 ct->tuplehash[dir].tuple.src.l3num=AF_INET6;
 assert(inet_pton(AF_INET6,s,&ct->tuplehash[dir].tuple.src.u3.in6)==1);
}
int main(void) {
 struct nf_conn a={.supported=true},b={.supported=true};
 ip4(&a,0,"192.0.2.10");ip4(&a,1,"198.51.100.3");
 ip4(&b,0,"192.0.2.11");ip4(&b,1,"198.51.100.3");
 assert(dpi_scope_init()==0&&!dpi_scope_match_ct(&a));
 strcpy(scope_ipv4,"192.0.2.10,192.0.2.10");
 strcpy(scope_ipv6,"2001:db8::10,2001:0db8:0:0:0:0:0:10,fd00::12");
 assert(dpi_scope_init()==0&&dpi_scope_count(false)==1&&dpi_scope_count(true)==2);
 assert(dpi_scope_match_ct(&a)&&!dpi_scope_match_ct(&b));
 ip4(&b,0,"198.51.100.3");ip4(&b,1,"192.0.2.10"); assert(dpi_scope_match_ct(&b));
 ip6(&a,0,"2001:db8::10");ip6(&a,1,"2001:db8::20");assert(dpi_scope_match_ct(&a));
 ip6(&b,0,"2001:db8::20");ip6(&b,1,"fd00::12");assert(dpi_scope_match_ct(&b));
 ip6(&b,1,"2001:db8::11");assert(!dpi_scope_match_ct(&b));
 a.supported=false;assert(!dpi_scope_match_ct(&a));a.supported=true;a.dying=true;assert(!dpi_scope_match_ct(&a));a.dying=false;
 const char *bad4[]={"127.0.0.1","169.254.0.1","0.0.0.0","224.0.0.1","192.0.2.10,","192.0.2.999","192.0.2.10/24"};
 for (unsigned i=0;i<sizeof(bad4)/sizeof(bad4[0]);i++){strcpy(scope_ipv4,bad4[i]);assert(dpi_scope_init()==-EINVAL&&dpi_scope_count(false)==0&&dpi_scope_count(true)==0);}
 scope_ipv4[0]=0;
 const char *bad6[]={"::","::1","ff00::1","fe80::1","2001:::1","2001:db8::1/64","2001:db8::1,"};
 for (unsigned i=0;i<sizeof(bad6)/sizeof(bad6[0]);i++){strcpy(scope_ipv6,bad6[i]);assert(dpi_scope_init()==-EINVAL&&dpi_scope_count(true)==0);}
 scope_ipv6[0]=0;assert(dpi_scope_init()==0&&!dpi_scope_match_ct(&a)&&!dpi_scope_match_ct(NULL));
 puts("scope empty-default, exact IPv4/IPv6, reply/NAT, namespaces, invalid inputs PASS");
 return 0;
}
"""
with tempfile.TemporaryDirectory(prefix='qos-scope-') as tmp:
 f=Path(tmp)/'scope.c';f.write_text(stub+s+test);out=Path(tmp)/'scope'
 subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(f),'-o',str(out)],check=True)
 subprocess.run([str(out)],check=True)
