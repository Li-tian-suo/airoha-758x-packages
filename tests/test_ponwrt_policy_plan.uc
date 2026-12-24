import * as hw from 'airoha.qos_hw';
import { readfile } from 'fs';
import { preview_scoped_app_rate } from 'airoha.ponwrt_policy_plan';
function check(v, why) { if (!v) die(why); }
let catalog=hw.load_app_catalog(ARGV[0]);
let oaf=readfile(ARGV[1]);
let doc={nftables:[{rule:{family:'inet',table:'fw4',chain:'forward',handle:428,expr:[{match:{op:'==',left:{meta:{key:'l4proto'}},right:{set:['tcp','udp']}}},{flow:{op:'add',flowtable:'@ft'}}]}}]};
let p=preview_scoped_app_rate(doc,['192.0.2.10'],['2001:db8::10'],catalog,oaf,['04056'],10000,10000);
check(p.ok && !p.ready, 'Bilibili scoped preview failed: '+sprintf('%J',p.reason));
check(p.group==11&&p.rate.ul_kbps==10000&&p.rate.dl_kbps==10000,'group/rate');
check(length(p.domains)==6&&p.omitted_port_only_selectors==6,'domain-only restriction');
check(index(p.payload,'bilibili.com 11')>=0&&index(p.payload,'bilivideo.com 11')>=0,'real selected domain entries');
check(!preview_scoped_app_rate(doc,['192.0.2.10'],[],catalog,oaf,['01004'],1000,1000).ok,'port-only app refused');
check(!preview_scoped_app_rate(doc,['192.0.2.10'],[],catalog,oaf,['04056'],10000001,1).ok,'rate cap refused');
check(!preview_scoped_app_rate(doc,[],[],catalog,oaf,['04056'],1000,1000).ok,'empty scope refused');
check(!preview_scoped_app_rate(doc,['192.0.2.10'],[],catalog,oaf,['fake'],1000,1000).ok,'unknown app refused');
printf('upstream plan selected group=%d domains=%d omitted nonidentity ports=%d; not ready\n',p.group,length(p.domains),p.omitted_port_only_selectors);
