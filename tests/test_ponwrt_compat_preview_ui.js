/* Exercise the real LuCI entry with RPC and DOM doubles, no actual network. */
const assert = require('assert/strict'), fs=require('fs'), path=require('path');
const file=path.join(__dirname,'../luci-app-airoha-qos-compat/htdocs/luci-static/resources/view/airoha-qos-compat/overview.js');
const code=fs.readFileSync(file,'utf8');
const calls=[], nodes=[];
class Node {
 constructor(tag,attrs,children) { this.tag=tag;this.attrs=attrs;this.children=children;this.value=attrs.value||'';this.events={};this.selectedOptions=[];nodes.push(this); }
 appendChild(x){this.children.push(x);}
 addEventListener(name,fn){this.events[name]=fn;}
}
function E(tag,attrs,children) {
 if(Array.isArray(attrs)||typeof attrs==='string'){children=attrs;attrs={};}
 return new Node(tag,attrs||{},Array.isArray(children)?children:children==null?[]:[children]);
}
const host={mac:'02:00:00:00:00:01',ipv4:['192.0.2.2'],ipv6:['2001:db8::2'],previewable:true};
const data={
 overview:{counters:{},apps:[],catalog_count:378},
 devices:{ok:true,devices:[host],complete:false,reason:'Observed only'},
 catalog:{apps:[{id:'04056',name:'Bilibili',domains:6},{id:'01004',name:'Generic port',domains:0}]},
 preview:{ok:true,ready:false,nft_check:true,group:11,rate:{ul_kbps:1000,dl_kbps:768},domains:['bilibili.com'],omitted_port_only_selectors:6,scope:{batch:'fixture only'}},
 native_check:{ok:true,ready:false,old_offload_snapshot_complete:true,old_offload_snapshot_zero:false}
};
const rpc={declare(d){assert.equal(d.object,'luci.airoha-qos-compat');return (...args)=>{calls.push([d.method,...args]);return Promise.resolve(data[d.method]);};}};
const app=new Function('view','rpc','poll','dom','ui','E','_',code)({extend:x=>x},rpc,{add(){}},{content(n,c){n.children=Array.isArray(c)?c:[c];}},{createHandlerFn(_ctx,fn){return fn;}},E,s=>s);
(async()=>{
 const loaded=await app.load(); app.render(loaded);
 const mult=nodes.find(n=>n.tag==='select'&&n.attrs.multiple);
 const single=nodes.find(n=>n.tag==='select'&&!n.attrs.multiple);
 assert.equal(mult.children.length,2);assert.equal(mult.children[1].attrs.disabled,'disabled');
 const check=nodes.find(n=>n.tag==='button'&&n.attrs.class==='btn cbi-button-action');
 await check.attrs.click();assert.equal(calls.filter(c=>c[0]==='preview').length,0);
 single.value=host.mac;single.events.change();mult.selectedOptions=[mult.children[0]];
 await check.attrs.click();assert.deepEqual(calls.find(c=>c[0]==='preview'),['preview',host.mac,['04056'],1000,768]);
 assert(nodes.some(n=>n.tag==='p'&&n.children.some(c=>typeof c==='string'&&c.includes('nft -c: PASS'))));
 const full=nodes.find(n=>n.tag==='button'&&n.children.includes('原生完整预检（只读）'));assert(full);await full.attrs.click();
 assert.deepEqual(calls.find(c=>c[0]==='native_check'),['native_check',host.mac,['04056'],1000,768]);
 assert(calls.every(c=>['overview','devices','catalog','preview','native_check'].includes(c[0])));
 console.log('LuCI actual load/render/input validation/preview RPC PASS');
})().catch(e=>{console.error(e);process.exit(1);});
