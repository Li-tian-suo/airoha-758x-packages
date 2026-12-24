import { inventory } from 'airoha_compat.scope_inventory';
function check(v,why){if(!v)die(why);}
let n='192.0.2.2 dev br-lan lladdr 02:00:00:00:00:01 REACHABLE\n2001:db8::2 dev br-lan lladdr 02:00:00:00:00:01 STALE\nfe80::2 dev br-lan lladdr 02:00:00:00:00:01 REACHABLE\n192.0.2.3 dev br-lan FAILED\n192.0.2.4 dev eth0 lladdr 02:00:00:00:00:02 REACHABLE\n';
let l='200 02:00:00:00:00:01 192.0.2.2 device *\n100 02:00:00:00:00:02 192.0.2.7 expired *\n';
let d=inventory(n,l,150);
check(d.ok&&!d.complete&&length(d.devices)==1,'single peer, snapshot only');
let h=d.devices[0];
check(h.previewable&&h.ipv4[0]=='192.0.2.2'&&h.ipv6[0]=='2001:db8:0:0:0:0:0:2','dual stack canonical');
check(!inventory(n,l+'200 02:00:00:00:00:07 192.0.2.2 conflict *\n',150).devices[0].previewable,'conflicting lease');
check(!inventory(n,l+'200 02:00:00:00:00:01 192.0.2.5 changed *\n',150).devices[0].previewable,'unconfirmed lease');
check(!inventory('',l,150).devices[0].previewable,'lease alone');
check(!inventory(null,l,150).ok,'unavailable');
printf('Native device snapshot tests PASS\n');
