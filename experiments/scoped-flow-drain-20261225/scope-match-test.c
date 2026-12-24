
#include <assert.h>
#include <arpa/inet.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8; typedef uint32_t u32;
#define NFPROTO_IPV4 2
#define NFPROTO_IPV6 10
#define IP_CT_DIR_MAX 2
#define IP_CT_DIR_ORIGINAL 0
#define IP_CT_DIR_REPLY 1
#define NF_CT_DEFAULT_ZONE_ID 0
#define NF_FLOW_PENDING 0
#define NF_FLOW_HW 1
#define NF_FLOW_HW_DEAD 2
#define NF_FLOW_TEARDOWN 3
union nf_inet_addr { uint32_t ip; struct in6_addr in6; };
struct net { int id; };
struct net_device { struct net *net; int idx; const struct net_device *master; };
struct nf_conntrack_zone { int id[2]; };
struct nf_conntrack_tuple { struct { unsigned int l3num; union nf_inet_addr u3; } src; struct { unsigned protonum; } dst; };
struct nf_conn { struct net *net; struct nf_conntrack_zone z; struct { struct nf_conntrack_tuple tuple; } tuplehash[2]; };
struct flow_offload { struct nf_conn *ct; struct { struct { int iifidx; } tuple; } tuplehash[2]; unsigned long flags; };
struct nf_flowtable {};
static struct net net1={1},net2={2};
static struct net_device bridge={&net1,10,NULL},wan={&net1,20,NULL},lanport={&net1,11,&bridge},other={&net1,30,NULL};
static bool net_eq(const struct net *a,const struct net *b){return a==b;}
static struct net *nf_ct_net(const struct nf_conn *ct){return ct->net;}
static const struct nf_conntrack_zone *nf_ct_zone(const struct nf_conn *ct){return &ct->z;}
static int nf_ct_zone_id(const struct nf_conntrack_zone *z,int d){return z->id[d];}
static struct net_device *dev_get_by_index_rcu(struct net *n,int i){
 struct net_device *all[]={&bridge,&wan,&lanport,&other};
 for(unsigned j=0;j<4;j++)if(all[j]->net==n&&all[j]->idx==i)return all[j];return NULL;
}
static const struct net_device *netdev_master_upper_dev_get_rcu(const struct net_device *d){return d->master;}
static bool ipv6_addr_equal(const struct in6_addr *x,const struct in6_addr *y){return !memcmp(x,y,sizeof(*x));}
static bool test_bit(int n,const unsigned long *v){return !!(*v&(1UL<<n));}
static unsigned marks;
static void flow_offload_teardown(struct flow_offload *f){marks++;f->flags|=1UL<<NF_FLOW_TEARDOWN;}
#define NF_FLOW_SCOPE_MAX 16
struct nf_flow_scope_addr {
    u8 family;
    union nf_inet_addr addr;
};
struct nf_flow_scope_result {
    u32 matched;
    u32 pending;
    u32 hw_live;
    u32 teardown;
    u32 unsupported;
};
struct nf_flow_scope_scan {
    struct net *net;
    const struct net_device *lan, *wan;
    const struct nf_flow_scope_addr *addrs;
    unsigned int n;
    bool mark;
    bool changed;
    struct nf_flow_scope_result *res;
};

static bool nf_flow_scope_valid(const struct nf_flow_scope_addr *a)
{
    if (a->family == NFPROTO_IPV4) {
        u32 h = ntohl(a->addr.ip);
        u8 first = h >> 24, second = h >> 16;

        return first && first != 127 && first < 224 &&
               !(first == 169 && second == 254);
    }
    if (a->family == NFPROTO_IPV6) {
        u8 first = a->addr.in6.s6_addr[0];

        return (first & 0xe0) == 0x20 || (first & 0xfe) == 0xfc;
    }
    return false;
}

static bool nf_flow_scope_matches(const struct nf_conn *ct,
                                  const struct nf_flow_scope_scan *s)
{
    unsigned int dir, i;

    if (!net_eq(nf_ct_net(ct), s->net))
        return false;
    for (dir = 0; dir < IP_CT_DIR_MAX; dir++) {
        const struct nf_conntrack_tuple *t = &ct->tuplehash[dir].tuple;

        if (t->dst.protonum != IPPROTO_TCP &&
            t->dst.protonum != IPPROTO_UDP)
            continue;
        for (i = 0; i < s->n; i++) {
            const struct nf_flow_scope_addr *a = &s->addrs[i];

            if (t->src.l3num != a->family)
                continue;
            if (a->family == NFPROTO_IPV4 &&
                t->src.u3.ip == a->addr.ip)
                return true;
            if (a->family == NFPROTO_IPV6 &&
                ipv6_addr_equal(&t->src.u3.in6, &a->addr.in6))
                return true;
        }
    }
    return false;
}

/* Caller is inside the RCU-protected flowtable walk. Match either the
 * exact LAN bridge or its immediate bridge port, never another interface. */
static int nf_flow_scope_role(const struct nf_flow_scope_scan *s, int ifindex)
{
    struct net_device *dev = dev_get_by_index_rcu(s->net, ifindex);

    if (!dev)
        return 0;
    if (dev == s->wan)
        return 2;
    if (dev == s->lan || netdev_master_upper_dev_get_rcu(dev) == s->lan)
        return 1;
    return 0;
}

static bool nf_flow_scope_supported(const struct flow_offload *flow,
                                   const struct nf_flow_scope_scan *s)
{
    const struct nf_conntrack_zone *z = nf_ct_zone(flow->ct);
    int a, b;

    if (nf_ct_zone_id(z, IP_CT_DIR_ORIGINAL) != NF_CT_DEFAULT_ZONE_ID ||
        nf_ct_zone_id(z, IP_CT_DIR_REPLY) != NF_CT_DEFAULT_ZONE_ID)
        return false;
    a = nf_flow_scope_role(s, flow->tuplehash[0].tuple.iifidx);
    b = nf_flow_scope_role(s, flow->tuplehash[1].tuple.iifidx);
    return (a == 1 && (b == 1 || b == 2)) || (a == 2 && b == 1);
}

static void nf_flow_scope_visit(struct nf_flowtable *ft,
                                struct flow_offload *flow, void *data)
{
    struct nf_flow_scope_scan *s = data;

    if (!nf_flow_scope_matches(flow->ct, s))
        return;
    s->res->matched++;
    if (!nf_flow_scope_supported(flow, s)) {
        s->res->unsupported++;
        return;
    }
    if (test_bit(NF_FLOW_PENDING, &flow->flags))
        s->res->pending++;
    if (test_bit(NF_FLOW_HW, &flow->flags) &&
        !test_bit(NF_FLOW_HW_DEAD, &flow->flags))
        s->res->hw_live++;
    if (s->mark) {
        flow_offload_teardown(flow);
        s->changed = true;
    }
    if (test_bit(NF_FLOW_TEARDOWN, &flow->flags))
        s->res->teardown++;
}


static struct nf_conntrack_tuple v4(const char *ip){
 struct nf_conntrack_tuple t={0}; t.src.l3num=NFPROTO_IPV4; t.dst.protonum=IPPROTO_TCP; assert(inet_pton(AF_INET,ip,&t.src.u3.ip)==1);return t;
}
static struct nf_conntrack_tuple v6(const char *ip){
 struct nf_conntrack_tuple t={0};t.src.l3num=NFPROTO_IPV6;t.dst.protonum=IPPROTO_UDP;assert(inet_pton(AF_INET6,ip,&t.src.u3.in6)==1);return t;
}
int main(void){
 struct nf_flow_scope_addr a[2]={{.family=NFPROTO_IPV4},{.family=NFPROTO_IPV6}};
 assert(inet_pton(AF_INET,"192.0.2.2",&a[0].addr.ip)==1);
 assert(inet_pton(AF_INET6,"2001:db8::2",&a[1].addr.in6)==1);
 assert(nf_flow_scope_valid(&a[0])&&nf_flow_scope_valid(&a[1]));
 struct nf_flow_scope_addr bad={.family=NFPROTO_IPV4,.addr.ip=0};assert(!nf_flow_scope_valid(&bad));
 bad.family=99;assert(!nf_flow_scope_valid(&bad));
 struct nf_flow_scope_result r={0};
 struct nf_flow_scope_scan s={.net=&net1,.lan=&bridge,.wan=&wan,.addrs=a,.n=2,.mark=false,.res=&r};
 struct nf_conn c={.net=&net1};c.tuplehash[0].tuple=v4("192.0.2.2");c.tuplehash[1].tuple=v4("198.51.100.7");
 struct flow_offload f={.ct=&c,.flags=(1UL<<NF_FLOW_HW)|(1UL<<NF_FLOW_PENDING)};
 f.tuplehash[0].tuple.iifidx=11;f.tuplehash[1].tuple.iifidx=20;
 nf_flow_scope_visit(NULL,&f,&s);assert(r.matched==1&&r.pending==1&&r.hw_live==1&&!r.teardown&&!marks);
 s.mark=true;nf_flow_scope_visit(NULL,&f,&s);assert(marks==1&&r.teardown==1&&s.changed);
 c.tuplehash[0].tuple=v4("198.51.100.7");c.tuplehash[1].tuple=v4("192.0.2.2");assert(nf_flow_scope_matches(&c,&s));
 c.tuplehash[1].tuple=v6("2001:db8::2");assert(nf_flow_scope_matches(&c,&s));
 c.net=&net2;nf_flow_scope_visit(NULL,&f,&s);assert(marks==1);c.net=&net1;
 c.z.id[1]=7;nf_flow_scope_visit(NULL,&f,&s);assert(marks==1&&r.unsupported==1);c.z.id[1]=0;
 f.tuplehash[0].tuple.iifidx=30;nf_flow_scope_visit(NULL,&f,&s);assert(marks==1&&r.unsupported==2);
 f.tuplehash[0].tuple.iifidx=20;nf_flow_scope_visit(NULL,&f,&s);assert(marks==1&&r.unsupported==3);
 f.tuplehash[0].tuple.iifidx=11;f.tuplehash[1].tuple.iifidx=10;assert(nf_flow_scope_supported(&f,&s));
 c.tuplehash[1].tuple=v4("192.0.2.3");nf_flow_scope_visit(NULL,&f,&s);assert(marks==1);
 puts("Scope matching: exact v4/v6, original/reply, foreign namespace/zone/interface, read-only and mark-only PASS");
}
