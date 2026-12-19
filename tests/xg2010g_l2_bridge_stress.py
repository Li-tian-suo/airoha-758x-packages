#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Audit test: L2 bridge lan1<->lan2. NO mid-flow debugfs/ssh polling.
 - TCP 4-stream, 3 reps per direction  (nstat deltas)
 - UDP sequence-numbered 4 flows: measures real reordering vs loss
Run as root inside WSL2. Usage: audit_l2.py hw|sw [reps]
"""
import multiprocessing as mp
import socket
import struct
import subprocess
import sys
import threading
import time

SSH = ["/mnt/c/Windows/System32/OpenSSH/ssh.exe", "-o", "StrictHostKeyChecking=no",
       "-o", "UserKnownHostsFile=NUL", "-o", "BatchMode=yes", "root@192.168.1.1"]
KEYS = ("TCPOFOQueue", "TCPSACKReorder", "TCPTSReorder", "TCPFastRetrans",
        "TcpRetransSegs", "TCPDSACKRecv", "TCPSackRecovery")
E2 = ("eth2", "192.168.1.150")   # I226-V 2.5G  <-> lan1
E4 = ("eth4", "192.168.1.121")   # AQtion 10G   <-> lan2


def rcmd(c):
    return subprocess.check_output(SSH + [c], stdin=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL, text=True)


def nstat():
    d = {}
    for line in subprocess.check_output(["nstat", "-az"], text=True).splitlines():
        p = line.split()
        if len(p) >= 2 and p[0].endswith(KEYS):
            d[p[0]] = int(p[1])
    return d


def delta(a, b):
    return {k: b[k] - a.get(k, 0) for k in sorted(b) if b[k] - a.get(k, 0)}


def rdev():
    out = {}
    for l in rcmd("grep -E 'lan1:|lan2:' /proc/net/dev").splitlines():
        k, v = l.split(":", 1)
        f = list(map(int, v.split()))
        out[k.strip()] = (f[2], f[3], f[11])  # rx_err rx_drop tx_drop
    return out


def tcp_run(src, dst, port, ns, dur):
    s_if, s_ip = src
    d_if, d_ip = dst
    n0 = nstat()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.setsockopt(socket.SOL_SOCKET, 25, (d_if + "\0").encode())
    srv.bind((d_ip, port))
    srv.listen(16)
    stop = threading.Event()
    rx = [0]
    lk = threading.Lock()
    ths = []

    def acc():
        srv.settimeout(0.5)
        rts = []
        while not stop.is_set() or len(rts) < ns:
            try:
                co, _ = srv.accept()
            except socket.timeout:
                if stop.is_set():
                    break
                continue
            co.setsockopt(socket.SOL_SOCKET, 25, (d_if + "\0").encode())

            def r(x=co):
                n = 0
                while True:
                    b = x.recv(131072)
                    if not b:
                        break
                    n += len(b)
                x.close()
                with lk:
                    rx[0] += n
            t = threading.Thread(target=r)
            t.start()
            rts.append(t)
        for t in rts:
            t.join()
    at = threading.Thread(target=acc)
    at.start()
    ths.append(at)
    t0 = time.time()
    for _ in range(ns):
        def snd():
            c = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            c.setsockopt(socket.SOL_SOCKET, 25, (s_if + "\0").encode())
            c.bind((s_ip, 0))
            c.connect((d_ip, port))
            b = b"S" * 131072
            while not stop.is_set():
                try:
                    c.sendall(b)
                except Exception:
                    break
            c.close()
        t = threading.Thread(target=snd)
        t.start()
        ths.append(t)
    time.sleep(dur)
    stop.set()
    for t in ths:
        t.join(5)
    srv.close()
    dt = time.time() - t0
    return rx[0] * 8 / dt / 1e6, delta(n0, nstat())


def udp_recv(d_if, d_ip, port, q):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, 25, (d_if + "\0").encode())
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32 << 20)
    s.bind((d_ip, port))
    s.settimeout(8)
    mx, n, re_all, re_early, disp, first = -1, 0, 0, 0, 0, True
    while True:
        try:
            d, a = s.recvfrom(2048)
        except socket.timeout:
            break
        if first:
            s.sendto(b"R", a)       # reply => conntrack ESTABLISHED => flowtable eligible
            s.settimeout(1.5)
            first = False
        seq = struct.unpack_from("!I", d)[0]
        n += 1
        if seq < mx:
            re_all += 1
            if seq < 3000:
                re_early += 1
            disp = max(disp, mx - seq)
        else:
            mx = seq
    q.put((port, n, mx + 1, re_all, re_early, disp))


def udp_send(s_if, s_ip, d_ip, port, pps, dur, q):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, 25, (s_if + "\0").encode())
    s.bind((s_ip, 0))
    pay = b"x" * 1380
    n = 0
    t0 = time.perf_counter()
    end = t0 + dur
    while True:
        now = time.perf_counter()
        if now >= end:
            break
        due = int((now - t0) * pps)
        while n < due:
            s.sendto(struct.pack("!I", n) + pay, (d_ip, port))
            n += 1
        time.sleep(0.0004)
    q.put((port, n))


def udp_run(src, dst, base_port, flows=4, pps=12500, dur=4):
    rq, sq = mp.Queue(), mp.Queue()
    rps = [mp.Process(target=udp_recv, args=(dst[0], dst[1], base_port + i, rq)) for i in range(flows)]
    for p in rps:
        p.start()
    time.sleep(0.4)
    sps = [mp.Process(target=udp_send, args=(src[0], src[1], dst[1], base_port + i, pps, dur, sq)) for i in range(flows)]
    for p in sps:
        p.start()
    for p in sps + rps:
        p.join(30)
    sent = dict(sq.get() for _ in range(flows))
    res = [rq.get() for _ in range(flows)]
    tot_sent = sum(sent.values())
    tot_rx = sum(r[1] for r in res)
    re_all = sum(r[3] for r in res)
    re_early = sum(r[4] for r in res)
    disp = max(r[5] for r in res)
    return tot_sent, tot_rx, re_all, re_early, disp


mode = sys.argv[1] if len(sys.argv) > 1 else "hw"
reps = int(sys.argv[2]) if len(sys.argv) > 2 else 3
v = "1" if mode == "hw" else "0"
rcmd(f"uci set firewall.@defaults[0].flow_offloading={v}; uci set firewall.@defaults[0].flow_offloading_hw={v}; "
     "uci commit firewall; /etc/init.d/firewall restart >/dev/null 2>&1")
time.sleep(4)
print(f"##### MODE={mode} (no mid-flow polling) #####", flush=True)
port = 21000 if mode == "hw" else 22000
for label, src, dst in (("lan1(2.5G)->lan2(10G)", E2, E4), ("lan2(10G)->lan1(2.5G)", E4, E2)):
    for r in range(reps):
        thr, d = tcp_run(src, dst, port, 4, 5)
        port += 1
        print(f"[{mode}] TCP x4 {label} rep{r+1}: {thr:7.1f} Mbps  {d}", flush=True)
    d0 = rdev()
    ts, tr, ra, re_, dp = udp_run(src, dst, port)
    port += 10
    d1 = rdev()
    dd = {k: tuple(d1[k][i] - d0[k][i] for i in range(3)) for k in d0}
    print(f"[{mode}] UDP seq x4 {label}: sent={ts} recv={tr} lost={ts-tr} "
          f"REORDERED={ra} (early<3000seq={re_}) maxdisp={dp} router(rxE,rxD,txD)={dd}", flush=True)
