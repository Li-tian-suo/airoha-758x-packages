import { plan_flow_gate, plan_restore_gate } from 'airoha.ponwrt_flow_gate';
function check(v,why){if(!v)die(why);}
let flow=[{match:{op:'==',left:{meta:{key:'l4proto'}},right:{set:['tcp','udp']}}},{flow:{op:'add',flowtable:'@ft'}}];
function rule(h,e,c){let r={family:'inet',table:'fw4',chain:'forward',handle:h,expr:e};if(c!=null)r.comment=c;return {rule:r};}
let stock={nftables:[rule(428,flow)]};
let tx='0123456789abcdef0123456789abcdef';
let plan=plan_flow_gate(stock,['192.0.2.2'],['2001:db8::2'],tx);
check(plan.ok&&!plan.ready&&index(plan.batch,tx)>=0,'tagged unique plan');
check(!plan_flow_gate(stock,['192.0.2.2'],[], 'x; flush').ok,'txid validation');
function scoped(f,a,tag,h) {
	let ip=f==4?'ip':'ip6', expr=[{match:{left:{meta:{key:'nfproto'}},op:'==',right:'ipv'+f}}];
	for(let d in ['original','reply']) if(length(a))
		push(expr,{match:{left:{ct:{key:'saddr',family:ip,dir:d}},op:'!=',right:length(a)==1?a[0]:{set:a}}});
	return rule(h,[...expr,...flow],tag);
}
let r6=scoped(6,['2001:db8::2'],plan.tag6,999),r4=scoped(4,['192.0.2.2'],plan.tag4,428);
let live={nftables:[r6,r4]};
let r=plan_restore_gate(live,plan);check(r.ok&&!r.ready&&index(r.batch,'handle 428')>=0&&index(r.batch,'handle 999')>=0,'exact restore');
check(!plan_restore_gate(live,plan_flow_gate(stock,['192.0.2.2'],['2001:db8::2'])).ok,'preview cannot rollback');
check(!plan_restore_gate({nftables:[r4]},plan).ok,'partial');
check(!plan_restore_gate({nftables:[r4,r6]},plan).ok,'reverse order');
check(!plan_restore_gate({nftables:[r6,rule(222,[{counter:null}]),r4]},plan).ok,'adjacency');
check(!plan_restore_gate({nftables:[r6,r4,rule(434,flow)]},plan).ok,'unknown flow');
check(!plan_restore_gate({nftables:[r6,r4,rule(431,[{counter:null}],plan.tag4)]},plan).ok,'duplicate ownership tag');
r4.rule.handle=429;check(!plan_restore_gate(live,plan).ok,'original handle');r4.rule.handle=428;
r4.rule.expr[2].match.right='192.0.2.3';check(!plan_restore_gate(live,plan).ok,'wrong address');r4.rule.expr[2].match.right='192.0.2.2';
r4.rule.expr[2].match.left.ct.dir='original';check(!plan_restore_gate(live,plan).ok,'wrong direction');r4.rule.expr[2].match.left.ct.dir='reply';
r4.rule.comment+='ff';check(!plan_restore_gate(live,plan).ok,'wrong transaction');r4.rule.comment=plan.tag4;
check(plan_restore_gate(live,plan).ok,'restored fixture');
let v4=plan_flow_gate(stock,['192.0.2.2'],[],tx);
check(plan_restore_gate({nftables:[scoped(6,[],v4.tag6,999),scoped(4,['192.0.2.2'],v4.tag4,428)]},v4).ok,'one family exact restore');
printf('Transaction-specific exact nft rollback plan PASS\n');
