#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extra coverage on XG2010G lan1<->lan2 (run as root, WSL2). No mid-flow polling.
 ipv6   : TCP x4 over ULA addresses + hop-limit check (bound flow)
 pps    : 64B UDP, 4 flows, seq-numbered, loss/reorder
 mcast  : broadcast + multicast UDP eth2 -> eth4 delivery through the bridge
 soak   : 120 s TCP x2 each direction, then dmesg / counters sanity
Usage: extra_cov.py <test>
"""
import multiprocessing as mp, socket, struct, subprocess, sys, threading, time

SSH = ["/mnt/c/Windows/System32/OpenSSH/ssh.exe", "-o", "StrictHostKeyChecking=no",
       "-o", "UserKnownHostsFile=NUL", "-o", "BatchMode=yes", "root@192.168.1.1"]
def rcmd(c):
    return subprocess.check_output(SSH + [c], stdin=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
KEYS = ("TCPOFOQueue", "TCPSACKReorder", "TCPTSReorder", "TCPFastRetrans", "TcpRetransSegs", "TCPDSACKRecv")
def nstat():
    d = {}
    for l in subprocess.check_output(["nstat", "-az"], text=True).splitlines():
        p = l.split()
        if len(p) >= 2 and p[0].endswith(KEYS):
            d[p[0]] = int(p[1])
    return d
def delta(a, b): return {k: b[k]-a.get(k, 0) for k in sorted(b) if b[k]-a.get(k, 0)}

def ifaddr6(dev):
    out = subprocess.check_output(["ip", "-6", "-o", "addr", "show", "dev", dev, "scope", "global"], text=True)
    for l in out.splitlines():
        a = l.split()[3].split("/")[0]
        if "deprecated" not in l and "temporary" not in l:
            return a
    for l in out.splitlines():
        return l.split()[3].split("/")[0]
    return None

def tcp(af, s_if, s_ip, d_if, d_ip, port, ns, dur):
    n0 = nstat()
    srv = socket.socket(af, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.setsockopt(socket.SOL_SOCKET, 25, (d_if+"\0").encode())
    srv.bind((d_ip, port)); srv.listen(16)
    stop = threading.Event(); rx = [0]; lk = threading.Lock(); ths = []
    def acc():
        srv.settimeout(0.5); rts = []
        while not stop.is_set() or len(rts) < ns:
            try: co, _ = srv.accept()
            except socket.timeout:
                if stop.is_set(): break
                continue
            co.setsockopt(socket.SOL_SOCKET, 25, (d_if+"\0").encode())
            def r(x=co):
                n = 0
                while True:
                    b = x.recv(131072)
                    if not b: break
                    n += len(b)
                x.close()
                with lk: rx[0] += n
            t = threading.Thread(target=r); t.start(); rts.append(t)
        for t in rts: t.join()
    at = threading.Thread(target=acc); at.start(); ths.append(at)
    t0 = time.time()
    for _ in range(ns):
        def snd():
            c = socket.socket(af, socket.SOCK_STREAM)
            c.setsockopt(socket.SOL_SOCKET, 25, (s_if+"\0").encode())
            c.bind((s_ip, 0)); c.connect((d_ip, port))
            b = b"S"*131072
            while not stop.is_set():
                try: c.sendall(b)
                except Exception: break
            c.close()
        t = threading.Thread(target=snd); t.start(); ths.append(t)
    time.sleep(dur); stop.set()
    for t in ths: t.join(5)
    srv.close(); dt = time.time()-t0
    return rx[0]*8/dt/1e6, delta(n0, nstat())

def udp_recv(af, d_if, d_ip, port, q, sz_expect):
    s = socket.socket(af, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, 25, (d_if+"\0").encode())
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32 << 20)
    if af == socket.AF_INET6:
        s.setsockopt(socket.IPPROTO_IPV6, 51, 1)   # IPV6_RECVHOPLIMIT
    s.bind((d_ip, port)); s.settimeout(8)
    mx, n, re, first, hl = -1, 0, 0, True, {}
    while True:
        try: d, anc, fl, a = s.recvmsg(2048, 128)
        except socket.timeout: break
        if first:
            s.sendto(b"R", a); s.settimeout(1.5); first = False
        for lvl, typ, val in anc:
            if af == socket.AF_INET6 and lvl == socket.IPPROTO_IPV6 and typ == 52:  # IPV6_HOPLIMIT
                v = struct.unpack("i", val)[0]; hl[v] = hl.get(v, 0)+1
        seq = struct.unpack_from("!I", d)[0]; n += 1
        if seq < mx: re += 1
        else: mx = seq
    q.put((n, mx+1, re, hl))

def udp_send(af, s_if, s_ip, d_ip, port, pps, dur, psz, q):
    s = socket.socket(af, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, 25, (s_if+"\0").encode())
    if af == socket.AF_INET6: s.setsockopt(socket.IPPROTO_IPV6, 16, 64)  # IPV6_UNICAST_HOPS
    s.bind((s_ip, 0)); pay = b"x"*(psz-4); n = 0
    t0 = time.perf_counter(); end = t0+dur
    while True:
        now = time.perf_counter()
        if now >= end: break
        due = int((now-t0)*pps)
        while n < due:
            s.sendto(struct.pack("!I", n)+pay, (d_ip, port)); n += 1
        time.sleep(0.0004)
    q.put(n)

def udp_seq(af, src, dst, port, flows, pps, dur, psz):
    rq, sq = mp.Queue(), mp.Queue()
    rp = [mp.Process(target=udp_recv, args=(af, dst[0], dst[1], port+i, rq, psz)) for i in range(flows)]
    for p in rp: p.start()
    time.sleep(0.4)
    sp = [mp.Process(target=udp_send, args=(af, src[0], src[1], dst[1], port+i, pps, dur, psz, sq)) for i in range(flows)]
    for p in sp: p.start()
    for p in sp+rp: p.join(40)
    sent = sum(sq.get() for _ in range(flows)); res = [rq.get() for _ in range(flows)]
    rx = sum(r[0] for r in res); re = sum(r[2] for r in res)
    hl = {}
    for r in res:
        for k, v in r[3].items(): hl[k] = hl.get(k, 0)+v
    return sent, rx, re, hl

test = sys.argv[1]
E2, E4 = ("eth2", "192.168.1.150"), ("eth4", "192.168.1.121")
if test == "ipv6":
    a2, a4 = ifaddr6("eth2"), ifaddr6("eth4")
    print("v6 addrs:", a2, a4, flush=True)
    s2, s4 = ("eth2", a2), ("eth4", a4)
    for i in range(2):
        thr, d = tcp(socket.AF_INET6, "eth2", a2, "eth4", a4, 23001+i, 4, 5)
        print(f"v6 TCP x4 lan1->lan2 rep{i+1}: {thr:.1f} Mbps {d}", flush=True)
    for i in range(2):
        thr, d = tcp(socket.AF_INET6, "eth4", a4, "eth2", a2, 23011+i, 4, 5)
        print(f"v6 TCP x4 lan2->lan1 rep{i+1}: {thr:.1f} Mbps {d}", flush=True)
    sent, rx, re, hl = udp_seq(socket.AF_INET6, s2, s4, 23100, 4, 12500, 4, 1400)
    print(f"v6 UDP seq x4: sent={sent} recv={rx} lost={sent-rx} REORDERED={re} hoplimit_seen(sent=64)={hl}", flush=True)
    print("router PPE v6 bound:", rcmd("grep -c 'IPv6 5T' /sys/kernel/debug/ppe/bind || true").strip(), flush=True)
elif test == "pps":
    for label, src, dst in (("lan1->lan2", E2, E4), ("lan2->lan1", E4, E2)):
        sent, rx, re, hl = udp_seq(socket.AF_INET, src, dst, 24000, 4, 25000, 5, 64)
        print(f"64B UDP x4 {label}: target 100kpps sent={sent} recv={rx} lost={sent-rx} REORDERED={re}", flush=True)
elif test == "mcast":
    # broadcast + multicast across the bridge, eth2 -> eth4
    got = {"bcast": 0, "mcast": 0}
    def listener(kind, bindaddr, port, mcast=None):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.setsockopt(socket.SOL_SOCKET, 25, b"eth4\0")
        s.bind((bindaddr, port))
        if mcast:
            s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(mcast)+socket.inet_aton(E4[1]))
        s.settimeout(3)
        try:
            while True:
                s.recvfrom(2048); got[kind] += 1
        except socket.timeout:
            pass
    tb = threading.Thread(target=listener, args=("bcast", "", 25001)); tb.start()
    tm = threading.Thread(target=listener, args=("mcast", "", 25002, "239.1.2.3")); tm.start()
    time.sleep(0.5)
    sb = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sb.setsockopt(socket.SOL_SOCKET, 25, b"eth2\0"); sb.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sb.bind((E2[1], 0))
    sm = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sm.setsockopt(socket.SOL_SOCKET, 25, b"eth2\0"); sm.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(E2[1]))
    sm.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 4)
    for i in range(100):
        sb.sendto(b"B%d" % i, ("255.255.255.255", 25001)); sm.sendto(b"M%d" % i, ("239.1.2.3", 25002)); time.sleep(0.01)
    tb.join(); tm.join()
    print(f"broadcast delivered {got['bcast']}/100, multicast delivered {got['mcast']}/100", flush=True)
elif test == "v6reps":
    # repeatability probe for the lan1->lan2 retransmit bursts: N x (TCP x4, 5 s)
    a2, a4 = ifaddr6("eth2"), ifaddr6("eth4")
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 8
    out = []
    for i in range(n):
        thr, d = tcp(socket.AF_INET6, "eth2", a2, "eth4", a4, 28000+i, 4, 5)
        out.append(d.get("TcpRetransSegs", 0))
        print(f"rep{i+1}: {thr:.0f} Mbps retrans={d.get('TcpRetransSegs', 0)} ofo={d.get('TcpExtTCPOFOQueue', 0)}", flush=True)
    print(f"SUMMARY retrans per rep: {out}  bursts(>500)={sum(1 for x in out if x > 500)}/{n}", flush=True)
elif test == "mix":
    # alternate IPv4/IPv6 TCP x4 lan1->lan2 in one session; router-side drop counters AND
    # host receive-side drop counters per rep (tells router loss from test-host loss)
    a2, a4 = ifaddr6("eth2"), ifaddr6("eth4")
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 6
    HK = ("TCPBacklogDrop", "TCPRcvQDrop", "PruneCalled", "RcvPruned", "TCPMemoryPressures",
          "TCPZeroWindowDrop", "TCPOFODrop", "TcpInErrs", "TcpInCsumErrors", "TCPRcvCollapsed",
          "TCPSmallQueueFailure", "TCPLossProbes", "TCPTimeouts", "TCPSpuriousRTOs", "TCPLostRetransmit")
    def hostc():
        d = {}
        for k in ("rx_dropped", "rx_errors", "rx_missed_errors", "rx_fifo_errors", "rx_over_errors"):
            try: d["eth4." + k] = int(open(f"/sys/class/net/eth4/statistics/{k}").read())
            except OSError: pass
        for k in ("tx_dropped", "tx_errors", "tx_carrier_errors"):
            try: d["eth2." + k] = int(open(f"/sys/class/net/eth2/statistics/{k}").read())
            except OSError: pass
        try:
            q = subprocess.check_output(["tc", "-s", "qdisc", "show", "dev", "eth2"], text=True)
            import re as _re
            m = _re.search(r"dropped (\d+), overlimits (\d+)", q)
            if m: d["eth2.qdisc_dropped"], d["eth2.qdisc_overlimits"] = int(m.group(1)), int(m.group(2))
        except Exception: pass
        d["softnet_drop"] = sum(int(l.split()[1], 16) for l in open("/proc/net/softnet_stat"))
        d["softnet_squeeze"] = sum(int(l.split()[2], 16) for l in open("/proc/net/softnet_stat"))
        for l in subprocess.check_output(["nstat", "-az"], text=True).splitlines():
            p_ = l.split()
            if len(p_) >= 2 and p_[0].endswith(HK): d[p_[0]] = int(p_[1])
        return d
    def rdev():
        o = {}
        for l in rcmd("grep -E 'lan1:|lan2:' /proc/net/dev").splitlines():
            k, v = l.split(":", 1); f = list(map(int, v.split()))
            o[k.strip()] = (f[2], f[3], f[10], f[11])   # rx_err rx_drop tx_err tx_drop
        return o
    for i in range(n):
        for fam, af, sip, dip in (("v4", socket.AF_INET, E2[1], E4[1]), ("v6", socket.AF_INET6, a2, a4)):
            r0, h0 = rdev(), hostc()
            thr, d = tcp(af, "eth2", sip, "eth4", dip, 29000+i*2+(fam == "v6"), 4, 5)
            r1, h1 = rdev(), hostc()
            dd = {k: tuple(r1[k][j]-r0[k][j] for j in range(4)) for k in r0}
            hd = {k: h1[k]-h0.get(k, 0) for k in h1 if h1[k]-h0.get(k, 0)}
            print(f"{fam} rep{i+1}: {thr:.0f} Mbps retrans={d.get('TcpRetransSegs', 0)} ofo={d.get('TcpExtTCPOFOQueue', 0)} "
                  f"router_drops(rxE,rxD,txE,txD)={dd} HOST_RX_SIDE={hd}", flush=True)
elif test == "ttl":
    # TTL must stay 64 for every packet of a bridged flow, including the ones
    # forwarded before the PPE binds (software flowtable path).
    IP_RECVTTL = 12
    for rnd in range(3):
        port = 27000 + rnd
        rs = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        rs.setsockopt(socket.SOL_SOCKET, 25, b"eth4\0"); rs.setsockopt(socket.IPPROTO_IP, IP_RECVTTL, 1)
        rs.bind((E4[1], port)); rs.settimeout(1.0)
        ss = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        ss.setsockopt(socket.SOL_SOCKET, 25, b"eth2\0"); ss.setsockopt(socket.IPPROTO_IP, socket.IP_TTL, 64)
        ss.bind((E2[1], 0)); sport = ss.getsockname()[1]
        ttl = {}
        stop = threading.Event()
        def rx():
            first = True
            while not stop.is_set():
                try: d, anc, fl, a = rs.recvmsg(2048, 128)
                except socket.timeout: continue
                if first:
                    rs.sendto(b"R", a); first = False
                for lvl, typ, val in anc:
                    if lvl == socket.IPPROTO_IP and typ == socket.IP_TTL:
                        v = struct.unpack("i", val)[0]; ttl[v] = ttl.get(v, 0)+1
        t = threading.Thread(target=rx); t.start()
        t0 = time.time()
        while time.time()-t0 < 2.0:
            ss.sendto(b"T"*1000, (E4[1], port)); time.sleep(0.0003)
        time.sleep(0.3); stop.set(); t.join(); rs.close(); ss.close()
        print(f"round{rnd+1} TTL histogram (sent 64): {ttl}", flush=True)
elif test == "soak":
    t0 = time.time(); tot = []
    for rnd in range(8):
        for label, src, dst in (("lan1->lan2", E2, E4), ("lan2->lan1", E4, E2)):
            thr, d = tcp(socket.AF_INET, src[0], src[1], dst[0], dst[1], 26000+rnd*2+(label[3]=='2'), 2, 7)
            tot.append(thr)
            print(f"[{int(time.time()-t0):3d}s] {label}: {thr:.0f} Mbps {d}", flush=True)
    print(f"soak min/avg/max Mbps: {min(tot):.0f}/{sum(tot)/len(tot):.0f}/{max(tot):.0f}", flush=True)
    print(rcmd("uptime; grep -E 'lan1:|lan2:' /proc/net/dev; dmesg | tail -n 5; grep -c . /sys/kernel/debug/ppe/bind || true"), flush=True)
