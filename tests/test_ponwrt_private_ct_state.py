#!/usr/bin/env python3
"""Compile actual private state engine with a tiny capacity and mocked kernel APIs."""
from pathlib import Path
import re, subprocess, tempfile
p=Path(__file__).resolve().parent.parent/'airoha-dataplane-core/kmod-airoha-dpi'
state=(p/'src/dpi_ct_state.c').read_text()
main=(p/'src/dpi_main.c').read_text()
proc=(p/'src/dpi_proc.c').read_text()
header=(p/'src/airoha-dpi.h').read_text()
for s in (state,main,proc):
    stripped=re.sub(r'/\*.*?\*/|//[^\n]*','',s,flags=re.S)
    stripped=stripped.replace('(READ_ONCE(ct->mark) & 0x00ffffffU) | dpi_ct_state_peek(ct)','private_and_mwan_bits')
    assert not re.search(r'\bct\s*->\s*mark\b',stripped), 'shared mark access beyond lower MultiWAN bits'
assert 'nf_ct_iterate_cleanup_net' not in main
assert 'return enforce ? NF_DROP : NF_ACCEPT;' in main
assert 'dpi_ct_state_admit(ct, &mark)' in main
assert 'dpi_ct_state_admit(ct, &bits)' in proc
assert 'dpi_ct_state_reap(false)' in main and 'dpi_ct_state_reap(true)' in main
assert 'dpi_ct_state_sweep(cur_epoch' in main
assert 'nf_conntrack_get(&ct->ct_general);' in state
assert 'nf_ct_put(st->ct);' in state
assert state.count('kzalloc(')==1
state=re.sub(r'^#include.*$', '',state,flags=re.M).replace('#define DPI_CT_STATE_CAP 16384U','#define DPI_CT_STATE_CAP 4U')
bits=header[header.index('#define DPI_MARK_MASK'):header.index('#define DPI_APP_NAME_LEN')]
mock=r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32;
typedef uint8_t u8;
typedef uint64_t u64;
typedef uint64_t atomic64_t;
#define ATOMIC64_INIT(x) (x)
#define atomic64_inc(x) (++*(x))
#define atomic64_read(x) (*(x))
#define READ_ONCE(x) (x)
struct nf_conntrack { unsigned use; };
struct nf_conn { struct nf_conntrack ct_general; bool confirmed, dying, supported; u32 shared_mark; };
static unsigned lock_depth, puts, gets;
static bool oom;
static bool dpi_ct_supported_zone(const struct nf_conn *ct){return ct && ct->supported;}
static bool nf_ct_is_dying(const struct nf_conn *ct){return ct->dying;}
static bool nf_ct_is_confirmed(const struct nf_conn *ct){return ct->confirmed;}
static unsigned refcount_read(const unsigned *p){return *p;}
static void nf_conntrack_get(struct nf_conntrack *p){++p->use;++gets;}
static void nf_ct_put(struct nf_conn *ct){assert(lock_depth==0 && ct->ct_general.use);--ct->ct_general.use;++puts;}
#define DEFINE_SPINLOCK(x) int x
static void spin_lock_bh(int *l){assert(*l==0);*l=1;++lock_depth;}
static void spin_unlock_bh(int *l){assert(*l==1 && lock_depth);*l=0;--lock_depth;}
#define GFP_ATOMIC 0
static void *kzalloc(size_t n,int flags){(void)flags;return oom?NULL:calloc(1,n);}
#define kfree free
struct hlist_node { struct hlist_node *next, **pprev; };
struct hlist_head { struct hlist_node *first; };
#define DEFINE_HASHTABLE(n,b) struct hlist_head n
#define HLIST_HEAD(n) struct hlist_head n={0}
static void hlist_add_head(struct hlist_node *n,struct hlist_head *h){n->next=h->first;if(n->next)n->next->pprev=&n->next;h->first=n;n->pprev=&h->first;}
static void hlist_del(struct hlist_node *n){*n->pprev=n->next;if(n->next)n->next->pprev=n->pprev;n->next=NULL;n->pprev=NULL;}
#define hash_add(h,n,key) do{(void)(key);hlist_add_head(n,&h);}while(0)
#define hash_del(n) hlist_del(n)
#define entry(ptr,obj,member) ((typeof(obj))((char *)(ptr)-offsetof(typeof(*(obj)),member)))
/* One bucket in mock, preserve linked-list and identity semantics. */
#define hash_for_each_possible(h,obj,member,key) for(struct hlist_node *_n=((void)(key),(h).first);_n&&((obj)=entry(_n,obj,member),1);_n=_n->next)
#define hash_for_each(h,bkt,obj,member) for(struct hlist_node *_n=((bkt)=0,(void)(bkt),(h).first);_n&&((obj)=entry(_n,obj,member),1);_n=_n->next)
#define hlist_for_each_entry_safe(obj,tmp,h,member) for(struct hlist_node *_n=(h)->first;_n&&((tmp)=_n->next,(obj)=entry(_n,obj,member),1);_n=(tmp))
#define hash_for_each_safe(h,bkt,tmp,obj,member) for(struct hlist_node *_n=((bkt)=0,(void)(bkt),(h).first);_n&&((tmp)=_n->next,(obj)=entry(_n,obj,member),1);_n=(tmp))
"""
test=r"""
int main(void) {
 struct nf_conn a={{1},true,false,true,0xdeadbeef}, b={{1},true,false,true,0x87654321},
 c={{1},false,false,true,0x11111111}, d={{1},true,false,true,0x22222222},
 e={{1},true,false,true,0x33333333}, foreign={{1},true,false,false,0}, dying={{1},true,true,true,0};
 u32 bits=123;
 char app[DPI_APP_ID_LEN]; u8 source;
 assert(!dpi_ct_state_admit(NULL,&bits)&&bits==0);
 assert(!dpi_ct_state_admit(&foreign,&bits));
 assert(!dpi_ct_state_admit(&dying,&bits));
 dpi_ct_mark_update(&a,DPI_MARK_DONE,0);assert(dpi_ct_state_entries()==0);
 oom=true;assert(!dpi_ct_state_admit(&a,&bits));oom=false;
 assert(dpi_ct_state_admit(&a,&bits)&&bits==0&&a.ct_general.use==2);
 assert(dpi_ct_state_peek(&a)==0 && dpi_ct_state_peek(&foreign)==0 && dpi_ct_state_entries()==1);
 dpi_ct_mark_update(&a,DPI_MARK_BLOCKED_VAL(3)|0xff,DPI_MARK_BLOCKED_MASK);
 assert(dpi_ct_state_admit(&a,&bits)&&bits==DPI_MARK_BLOCKED_VAL(3)&&a.ct_general.use==2);
 assert(a.shared_mark==0xdeadbeef); assert(dpi_ct_state_peek(&a)==DPI_MARK_BLOCKED_VAL(3));
 assert(dpi_ct_state_admit(&b,&bits)&&bits==0&&b.ct_general.use==2);
 assert(!dpi_ct_identity_get(&b,1,app,&source));
 dpi_ct_identity_set(&b,"qq",DPI_SRC_PORT_SIG,1);
 assert(!dpi_ct_identity_get(&b,1,app,&source));
 dpi_ct_identity_set(&b,"qq",DPI_SRC_TLS_SNI,1);
 assert(dpi_ct_identity_get(&b,1,app,&source)&&!strcmp(app,"qq")&&source==DPI_SRC_TLS_SNI);
 assert(!dpi_ct_identity_get(&b,2,app,&source)&&!app[0]&&source==DPI_SRC_NONE);
 assert(!dpi_ct_identity_get(&a,1,app,&source)); /* distinct CT */
 dpi_ct_mark_update(&b,DPI_MARK_MANUAL,0);
 assert(!dpi_ct_identity_get(&b,1,app,&source));
 dpi_ct_mark_update(&b,0,DPI_MARK_MANUAL);
 assert(dpi_ct_identity_get(&b,1,app,&source));
 dpi_ct_identity_set(&b,"qq",DPI_SRC_HTTP_HOST,1);
 assert(dpi_ct_identity_get(&b,1,app,&source)&&source==DPI_SRC_HTTP_HOST);
 dpi_ct_identity_set(&b,"wechat",DPI_SRC_OAF_BYTES,1);
 assert(!dpi_ct_identity_get(&b,1,app,&source));
 dpi_ct_identity_set(&b,"qq",DPI_SRC_TLS_SNI,1);
 assert(!dpi_ct_identity_get(&b,1,app,&source)); /* sticky ambiguity */
 dpi_ct_identity_set(&b,"different",DPI_SRC_QUIC_SNI,2);
 assert(dpi_ct_identity_get(&b,2,app,&source)&&!strcmp(app,"different"));
 dpi_ct_identity_set(&b,"01234567890123456789012345678901",DPI_SRC_TLS_SNI,2);
 assert(dpi_ct_identity_get(&b,2,app,&source)&&!strcmp(app,"different"));
 dpi_ct_mark_update(&b,DPI_MARK_EXEMPT,0);
 assert(!dpi_ct_identity_get(&b,2,app,&source));
 dpi_ct_mark_update(&b,0,DPI_MARK_EXEMPT);
 dpi_ct_identity_set(&a,"qq",DPI_SRC_TLS_SNI,1);
 assert(!dpi_ct_identity_get(&a,1,app,&source)); /* block wins */
 assert(dpi_ct_state_admit(&c,&bits)&&bits==0);
 assert(dpi_ct_state_admit(&d,&bits)&&bits==0&&dpi_ct_state_entries()==4);
 assert(!dpi_ct_state_admit(&e,&bits)&&e.ct_general.use==1);
 assert(dpi_ct_state_dropped_admissions()==2);
 dpi_ct_state_reap(false);assert(dpi_ct_state_entries()==4); /* no live eviction */
 assert(dpi_ct_state_admit(&a,&bits)&&dpi_ct_blocked_epoch(bits)==3);
 dpi_ct_state_sweep(3,true,true);
 assert(!dpi_ct_identity_get(&b,2,app,&source)); /* invalidated despite same gen */
 assert(dpi_ct_state_admit(&a,&bits)&&dpi_ct_blocked_epoch(bits)==3);
 dpi_ct_mark_update(&b,DPI_MARK_DONE|DPI_MARK_COS_VALID,0);
 dpi_ct_state_sweep(4,true,true);
 assert(dpi_ct_state_admit(&a,&bits)&&dpi_ct_blocked_epoch(bits)==4);
 assert(dpi_ct_state_admit(&b,&bits)&&bits==DPI_MARK_COS_VALID);
 /* Multiple partial removals and epoch wrap cannot unblock a live CT. */
 for (u8 ep=5; ep<=7; ep++) {
  dpi_ct_state_sweep(ep,true,true);
  assert(dpi_ct_state_admit(&a,&bits)&&dpi_ct_blocked_epoch(bits)==ep);
 }
 dpi_ct_state_sweep(1,true,false);
 assert(dpi_ct_state_admit(&a,&bits)&&dpi_ct_blocked_epoch(bits)==1);
 /* Full policy removal releases unresolved state, leaving unrelated CoS. */
 dpi_ct_state_sweep(2,false,true);
 assert(dpi_ct_state_admit(&a,&bits)&&bits==0);
 assert(dpi_ct_state_admit(&b,&bits)&&bits==DPI_MARK_COS_VALID);
 /* An unconfirmed reference held by a packet/flow is retained. After its
    last external reference is gone it cannot be confirmed; reap orphan. */
 assert(c.ct_general.use==2);c.ct_general.use--;
 dpi_ct_state_reap(false);assert(c.ct_general.use==0&&dpi_ct_state_entries()==3);
 assert(dpi_ct_state_admit(&e,&bits)&&bits==0&&dpi_ct_state_entries()==4);
 a.dying=true;dpi_ct_state_reap(false);
 assert(a.ct_general.use==1&&dpi_ct_state_entries()==3);
 assert(!dpi_ct_state_admit(&a,&bits));
 assert(b.shared_mark==0x87654321&&a.shared_mark==0xdeadbeef);
 dpi_ct_state_reap(true);assert(dpi_ct_state_entries()==0&&gets==puts);
 assert(b.ct_general.use==1&&d.ct_general.use==1&&e.ct_general.use==1);
 return 0;
}
"""
with tempfile.TemporaryDirectory(prefix='dpi-private-state-') as tmp:
    f=Path(tmp)/'test.c';exe=Path(tmp)/'test'
    f.write_text(mock+bits+state+test)
    subprocess.run(['cc','-std=gnu11','-Wall','-Wextra','-Werror',str(f),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('Private CT state capacity, identity, mask isolation, epoch sweep, GC, OOM and teardown: partial removal and epoch wrap assertions PASS')
