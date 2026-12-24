import { normalize_addresses, plan_flow_gate } from 'ponwrt_flow_gate';
function check(v, name) { if (!v) die(name); }
let valid = {nftables:[{rule:{family:'inet',table:'fw4',chain:'forward',handle:428,expr:[{match:{op:'==',left:{meta:{key:'l4proto'}},right:{set:['tcp','udp']}}},{flow:{op:'add',flowtable:'@ft'}}]}}]};
let plan=plan_flow_gate(valid,['192.0.2.10'],['2001:db8::10','2001:0db8:0000:0000:0000:0000:0000:0010']);
check(plan.ok&&!plan.ready&&plan.requires_existing_ct_verification, 'ready guard');
check(length(plan.ipv6)==1&&plan.ipv6[0]=='2001:db8:0:0:0:0:0:10','IPv6 canonical');
check(index(plan.batch,'ct reply ip saddr != { 192.0.2.10 }')>=0,'IPv4 reply guard');
check(index(plan.batch,'ct reply ip6 saddr != { 2001:db8:0:0:0:0:0:10 }')>=0,'IPv6 reply guard');
for (let ip in ['0.0.0.0','127.0.0.1','169.254.1.1','224.0.0.1','192.168.001.1','192.0.2.1; delete table inet fw4','255.0.0.1','1.1.1.256'])
 check(normalize_addresses([ip],4)==null, 'invalid IPv4 '+ip);
for (let ip in ['::','::1','fe80::1','ff00::1','2001:::1','2001:db8::12345','2001:db8::1/64','2001:db8::1%eth0','2001:db8::1; flush ruleset','::ffff:192.0.2.1','2001:db8:0:0:0:0:0:0:1','2001:db8::1::2'])
 check(normalize_addresses([ip],6)==null, 'invalid IPv6 '+ip);
check(normalize_addresses(['fd00::1'],6)[0]=='fd00:0:0:0:0:0:0:1','ULA');
check(!plan_flow_gate(valid,[],[]).ok,'empty');
push(valid.nftables[0].rule.expr, {counter:{}});
check(!plan_flow_gate(valid,['192.0.2.10'],[]).ok,'modified expression refusal');
printf('%J\n',plan);
printf('ucode scoped planner checks PASS\n');
