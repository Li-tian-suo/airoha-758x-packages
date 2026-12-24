import {tc_scope_clear} from 'airoha_compat.native_transaction';
import {popen,lsdir} from 'fs';
let names=lsdir('/sys/class/net');
function call(args){
 let p=popen(['tc','-j',...args],'r');if(!p)return null;
 let raw=p.read(65537),rc=p.close();
 if(rc!=0||type(raw)!='string'||length(raw)>65536)return null;
 try{return json(raw);}catch(e){return null;}
}
let ok=tc_scope_clear(names,call);
printf('Actual local read-only TC JSON scan: %s (%d interfaces)\n',ok?'CLEAR':'REFUSED',length(names));
exit(ok?0:1);
