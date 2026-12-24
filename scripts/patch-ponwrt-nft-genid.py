#!/usr/bin/env python3
"""Patch an isolated nftables-1.1.7 source tree for a private guarded writer.
Do not replace stock nft/libnftables. The kernel checks the full expected
generation atomically; invalid/unset expected generation aborts the writer.
"""
from pathlib import Path
import argparse,hashlib,shutil
p=argparse.ArgumentParser(description=__doc__)
p.add_argument("source",type=Path)
p.add_argument("output",type=Path)
a=p.parse_args()
source,root=a.source.resolve(),a.output.resolve()
if root.exists() or root==source or source in root.parents:
 p.error("output must be new and outside source tree")
shutil.copytree(source,root,symlinks=True)
m=root/"src/mnl.c"
if not m.resolve().is_relative_to(root): raise SystemExit("refuse external source symlink")
s=m.read_text(encoding="utf-8")
old='''uint32_t mnl_batch_begin(struct nftnl_batch *batch, uint32_t seqnum)
{
	nftnl_batch_begin(nftnl_batch_buffer(batch), seqnum);
	mnl_nft_batch_continue(batch);

	return seqnum;
}'''
new='''uint32_t mnl_batch_begin(struct nftnl_batch *batch, uint32_t seqnum)
{
	struct nlmsghdr *nlh;
	uint32_t expected;
	if (!ponwrt_genid_parse(getenv("PONWRT_NFT_EXPECT_GENID"), &expected)) {
		fputs("PonWrt guarded writer requires nonzero PONWRT_NFT_EXPECT_GENID\\n", stderr);
		exit(EXIT_FAILURE);
	}
	nlh = nftnl_batch_begin(nftnl_batch_buffer(batch), seqnum);
	mnl_attr_put_u32(nlh, PONWRT_NFNL_BATCH_GENID, htonl(expected));
	mnl_nft_batch_continue(batch);

	return seqnum;
}'''
anchor='#include <nftversion.h>'
if s.count(old)!=1 or s.count(anchor)!=1:
 raise SystemExit("Unexpected source; refusing guarded writer patch")
out=s.replace(anchor,anchor+'\n#include <arpa/inet.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include "ponwrt-nft-genid.h"').replace(old,new)
header=Path(__file__).resolve().with_name('ponwrt-nft-genid.h')
(m.parent/header.name).write_bytes(header.read_bytes())
m.write_text(out,encoding="utf-8",newline="\n")
# Exact configured OpenWrt cache uses a single generated Makefile. Give the
# copy a private SONAME, so it can never fall back to the stock shared library.
makefile=root/"Makefile"
if not makefile.resolve().is_relative_to(root): raise SystemExit("refuse external Makefile symlink")
ms=makefile.read_text(encoding="utf-8")
ma="src_libnftables_la_LDFLAGS = "+chr(92)+chr(10)
if ms.count(ma)!=1: raise SystemExit("Unexpected configured libnftables link rule")
makefile.write_text(ms.replace(ma,ma+"\t-release ponwrt-guard "+chr(92)+chr(10)),encoding="utf-8",newline="\n")
print("Guarded writer source",hashlib.sha256(m.read_bytes()).hexdigest())
