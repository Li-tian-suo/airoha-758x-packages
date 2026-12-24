#!/bin/sh
# LAB ONLY. Prepare the three exact artifacts in /tmp/native-qos-lab24.
# Do not invoke on a live device without permission and a recovery channel.
set -eu
D=/tmp/native-qos-lab24
P=/proc/airoha_dpi_lab
L=dlab24l
R=dlab24r
NL=dlab24-ln
NR=dlab24-wn
TAG=native-qos-lab24-isolated
MAC=02:00:00:24:01:02
dpi_loaded=0
veth_loaded=0
created_l=0
created_r=0
created_nl=0
created_nr=0
serverpid=
test "$(cat /tmp/sysinfo/board_name)" = fiberhome,hg5585f-ct
test "$(uname -r)" = 6.18.60
test "$(apk info -v | grep '^kernel-')" = 'kernel-6.18.60~b5c3e7b676e1943a2384d41d50199f2c-r1'
test ! -e /proc/airoha_dpi
test ! -e "$P"
test ! -e /sys/module/airoha_dpi
test ! -e /sys/module/airoha_dpi_lab
test ! -e /sys/class/net/"$L"
test ! -e /sys/class/net/"$R"
test -z "$(ip netns list | grep -F dlab24 || true)"
test -z "$(ip -4 route show table all | grep -E '192\.0\.2\.|198\.51\.100\.' || true)"
test -z "$(ip -6 route show table all | grep -F '2001:db8:24:' || true)"
test -z "$(nft -a list chain inet fw4 forward | grep -F "$TAG" || true)"
test -z "$(nft -a list chain inet fw4 input | grep -F "$TAG" || true)"
test "$(cat /proc/sys/net/ipv6/conf/all/forwarding)" = 1
# Pin the separately built lab module and earlier exact-kernel helper binaries.
test "$(sha256sum "$D/airoha_dpi_lab.ko" | awk '{print $1}')" = 77c0a3b06bc75c13654f8bf576115cd7f412f3d8c301ff2380460e943db49d32
test "$(sha256sum "$D/veth.ko" | awk '{print $1}')" = 7aa30baf95678331cca8471af2ee9642669028d3510f92d1fa9c6b738b54ab83
test "$(sha256sum "$D/lab-udp" | awk '{print $1}')" = 7a04b077ebec8cabd39d5a9d63f7ab7c84a4444ae79866da26b024d688fba5db
boot_before=$(cat /proc/sys/kernel/random/boot_id)
flow_before=$(nft list flowtables | sha256sum)
cleanup() {
 set +e
 [ -z "$serverpid" ] || kill "$serverpid" 2>/dev/null
 if [ "$dpi_loaded" = 1 ]; then rmmod airoha_dpi_lab; fi
 for chain in input forward; do
  for h in $(nft -a list chain inet fw4 "$chain" | awk -v tag="$TAG" 'index($0,"comment \""tag"\"") {print $NF}'); do
   nft delete rule inet fw4 "$chain" handle "$h"
  done
 done
 [ "$created_l" = 0 ] || ip link del "$L"
 [ "$created_r" = 0 ] || ip link del "$R"
 [ "$created_nl" = 0 ] || ip netns del "$NL"
 [ "$created_nr" = 0 ] || ip netns del "$NR"
 [ "$veth_loaded" = 0 ] || rmmod veth
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
chmod 700 "$D/lab-udp"
if [ ! -e /sys/module/veth ]; then insmod "$D/veth.ko"; veth_loaded=1; fi
# Must reject exact addresses before the dedicated veth pair exists.
if insmod "$D/airoha_dpi_lab.ko" ponwrt_scope_ipv4=192.0.2.2 ponwrt_scope_ipv6=2001:db8:24:1::2; then
 dpi_loaded=1; echo ERROR_MISSING_PAIR_ALLOWED; exit 2
fi
test ! -e "$P"
test ! -e /sys/module/airoha_dpi_lab
ip netns add "$NL"; created_nl=1
ip netns add "$NR"; created_nr=1
ip link add "$L" type veth peer name dlab24lp; created_l=1
ip link add "$R" type veth peer name dlab24rp; created_r=1
ip link set dlab24lp netns "$NL"
ip link set dlab24rp netns "$NR"
ip netns exec "$NL" ip link set dlab24lp address "$MAC"
ip netns exec "$NR" ip link set dlab24rp address 02:00:00:24:02:02
ip addr add 192.0.2.1/30 dev "$L"
ip addr add 198.51.100.1/30 dev "$R"
ip link set "$L" up; ip link set "$R" up
ip netns exec "$NL" ip link set lo up
ip netns exec "$NR" ip link set lo up
ip netns exec "$NL" ip addr add 192.0.2.2/30 dev dlab24lp
ip netns exec "$NR" ip addr add 198.51.100.2/30 dev dlab24rp
ip netns exec "$NL" ip link set dlab24lp up
ip netns exec "$NR" ip link set dlab24rp up
ip netns exec "$NL" ip route add 198.51.100.2/32 via 192.0.2.1
ip netns exec "$NR" ip route add 192.0.2.2/32 via 198.51.100.1
# Only the exact synthetic interface pair bypasses stock forward-chain offload.
nft 'insert rule inet fw4 forward iifname "dlab24l" oifname "dlab24r" counter accept comment "native-qos-lab24-isolated"'
nft 'insert rule inet fw4 forward iifname "dlab24r" oifname "dlab24l" counter accept comment "native-qos-lab24-isolated"'
nft 'insert rule inet fw4 input iifname { "dlab24l", "dlab24r" } icmpv6 type { nd-neighbor-solicit, nd-neighbor-advert } counter accept comment "native-qos-lab24-isolated"'
ip -6 addr add 2001:db8:24:1::1/64 dev "$L" nodad
ip -6 addr add 2001:db8:24:2::1/64 dev "$R" nodad
ip netns exec "$NL" ip -6 addr add 2001:db8:24:1::2/64 dev dlab24lp nodad
ip netns exec "$NR" ip -6 addr add 2001:db8:24:2::2/64 dev dlab24rp nodad
ip netns exec "$NL" ip -6 route add 2001:db8:24:2::2/128 via 2001:db8:24:1::1
ip netns exec "$NR" ip -6 route add 2001:db8:24:1::2/128 via 2001:db8:24:2::1
# Verify default empty scope and wrong addresses cannot activate even on the veth pair.
for args in '' 'ponwrt_scope_ipv4=192.0.2.3 ponwrt_scope_ipv6=2001:db8:24:1::2'; do
 if insmod "$D/airoha_dpi_lab.ko" $args; then
  dpi_loaded=1; echo ERROR_WRONG_SCOPE_ALLOWED; exit 2
 fi
 test ! -e "$P"
 test ! -e /sys/module/airoha_dpi_lab
done
run_udp() {
 ip netns exec "$NR" "$D/lab-udp" server "$1" > "$D/server.log" 2>&1 &
 serverpid=$!
 sleep 1
 ip netns exec "$NL" "$D/lab-udp" client "$1" > "$D/client.log"
 wait "$serverpid"
 serverpid=
 cat "$D/client.log" "$D/server.log"
}
for mode in baseline group host combined; do
 for address in 198.51.100.2 2001:db8:24:2::2; do
  echo "==== $mode $address"
  insmod "$D/airoha_dpi_lab.ko" ponwrt_scope_ipv4=192.0.2.2 ponwrt_scope_ipv6=2001:db8:24:1::2
  dpi_loaded=1
  test ! -e "$P/reclassify"; test ! -e "$P/npu_offload"; test ! -e "$P/hw_hosts"
  if printf 'flush_offload\n' > "$P/config"; then echo ERROR_GLOBAL_FLUSH_ALLOWED; exit 2; fi
  printf 'wan_devs=dlab24r\nenabled=0\nanti_bt=0\naudit_enabled=1\naudit_dns=0\n' > "$P/config"
  printf 'begin\n' > "$P/rules"
  printf 'sig 6 LAB_04056 LabUDP 17 18081 18081 0 0 00:44|01:50|02:49|03:4c - 11\n' > "$P/rules"
  printf 'commit\n' > "$P/rules"
  printf 'name 11 LabUDP\n' > "$P/group_stats"
  case "$mode" in group|combined) printf 'rate 11 64 64\n' > "$P/group_stats";; esac
  case "$mode" in host|combined) printf 'add %s 64 64\n' "$MAC" > "$P/host_limits";; esac
  run_udp "$address"
  cat "$P/group_stats"; cat "$P/host_limits"
  # Measurements are pass/fail, not a published exact Mbps benchmark.
  awk -v mode="$mode" '/UDP sent=/ {split($3,a,"="); split($4,b,"="); if(a[2]!=100 || b[2]<=0 || b[2]>100 || (mode=="baseline" ? b[2]!=100 : b[2]>=100)) exit 1; n++} END{if(n!=2)exit 1}' "$D/client.log" "$D/server.log"
  if [ "$mode" = group ]; then
   awk '/^grp=11 / {for(i=1;i<=NF;i++){split($i,a,"=");if(a[1]=="ul_drops")u=a[2];if(a[1]=="dl_drops")d=a[2]}} END{exit !(u>0&&d>0)}' "$P/group_stats"
  fi
  if [ "$mode" = host ]; then
   awk -v mac="$MAC" 'index($0,"mac="mac" ") {for(i=1;i<=NF;i++){split($i,a,"=");if(a[1]=="tx_drops")u=a[2];if(a[1]=="rx_drops")d=a[2]}} END{exit !(u>0&&d>0)}' "$P/host_limits"
  fi
  if [ "$mode" = combined ]; then
   awk '/^grp=11 / {for(i=1;i<=NF;i++){split($i,a,"=");if(a[1]=="ul_drops")u=a[2];if(a[1]=="dl_drops")d=a[2]}} END{print "combined group drops",u+0,d+0}' "$P/group_stats"
  fi
  rmmod airoha_dpi_lab; dpi_loaded=0
  test ! -e "$P"; test ! -e /sys/module/airoha_dpi_lab
 done
done
cleanup
set -e
trap - EXIT
test ! -e "$P"; test ! -e /sys/module/airoha_dpi_lab
test ! -e /sys/class/net/"$L"; test ! -e /sys/class/net/"$R"
test -z "$(ip netns list | grep -F dlab24 || true)"
test -z "$(nft -a list chain inet fw4 forward | grep -F "$TAG" || true)"
test -z "$(nft -a list chain inet fw4 input | grep -F "$TAG" || true)"
test "$(nft list flowtables | sha256sum)" = "$flow_before"
test "$(cat /proc/sys/kernel/random/boot_id)" = "$boot_before"
echo NATIVE_VETH_LAB_COMPLETE
