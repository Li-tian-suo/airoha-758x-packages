<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Airoha Open SoC torture self-test

`scripts/airoha-torture-selftest.sh` is the executable acceptance harness for
the clean-room Airoha stack. It has two deliberately separate modes:

- **Host mode** (default) proves the build/static M1 baseline: clean-room
  gate, three RV32 firmware builds below 48 KiB, Rust OMCI tests, strict C11
  userspace builds, `airoha-flowgen` compilation and the host-patch dry-run.
  It never claims M2-M4 silicon validation.
- **Device mode** runs on an AN7581/AN7583/AN7552 target as root and exercises
  the M2-M4 gates through the JSON contract in `docs/COMMON_CONTRACT.md`. It
  fails closed when required commands are absent and labels every check
  PASS, FAIL or SKIP.

Every executed long test writes its measured values into the human log and,
when `--json-report PATH` is supplied, into a machine-readable report with
the same checks. The harness never turns a shortened run into a full M4 pass.

## Quick start

```sh
# M1 host baseline (all components in this feed)
bash scripts/airoha-torture-selftest.sh --host \
  --json-report /tmp/airoha-m1-report.json

# Syntax and optional lint
bash -n scripts/airoha-torture-selftest.sh
shellcheck -S warning scripts/airoha-torture-selftest.sh

# Short target smoke (requires root, airoha-soc-ctl, jq, iperf3 and a peer)
./scripts/airoha-torture-selftest.sh --device --smoke \
  --peer 192.0.2.10 --json-report /tmp/airoha-smoke.json

# Full M4-spec target run (default 72 h flood, 50 optical / 100 reconfig
# cycles, 24 h microburst, 32000 flows; peer servers must be prepared)
./scripts/airoha-torture-selftest.sh --device \
  --peer 192.0.2.10 --json-report /root/airoha-m4.json
```

Exit status is `0` only when no check has status FAIL. A run with any SKIP is
shown as INCOMPLETE/NOT CLAIMED for the affected gate even though the script
exits `0`; callers that need a complete gate must inspect `result` in the JSON
report (for example `m4_full_spec_gate_complete`).

## Host mode

Host mode runs these checks, each reported independently:

1. `scripts/check_cleanroom.sh`: clean-room symbol ban, SPDX coverage, C11 ABI
   static assertions and SoC invariant/step-reset guards.
2. `make -C airoha-npu-firmware SOC=AN7552 WIFI=NOWIFI`,
   `SOC=AN7583 WIFI=MT7992` and `SOC=AN7581 WIFI=NOWIFI`. Each produced
   `npu_rv32.bin` is independently required to be non-empty and below 49152
   bytes. A missing cross compiler is SKIP with the compiler name; a build
   failure is FAIL.
3. `cargo test` and `cargo check --tests` in
   `airoha-pon-control/airoha-omcid` when its `Cargo.toml` exists.
4. `make -C airoha-pon-control/airoha-oamd` and
   `make -C airoha-pon-control/airoha-soc-ctl` using the component Makefiles.
   The harness verifies the Makefiles contain `-std=c11`, `-Wall`, `-Wextra`
   and `-Werror` before treating the build as a strict C11 check.
5. `gcc -std=c11 -Wall -Wextra -Werror tools/airoha-flowgen.c` into a
   temporary directory (the source tree is not given a stray binary).
6. `bash host-patches/apply-host-patches.sh --check` when present. Pass
   `--host-patch-target DIR` or set `AIROHA_LINUX_TREE` when auto-detection
   is not appropriate.

All directories are configurable with `--repo`, `--firmware-dir`,
`--control-dir`, `--oamd-dir`, `--soc-ctl-dir`, `--host-patches-dir`,
`--host-patch-target`, `--cleanroom` and `--flowgen-src`. Missing optional
components are reported SKIP and name the missing component; an absent
required clean-room script is FAIL.

Host mode prints and records `hardware_validation_performed: false` (field is
derived from device-mode PASS records; in host mode there are none).

## Device prerequisites

Device mode checks and refuses to start tests if any of these is missing:

- effective UID 0 (checked with `id`);
- an executable `airoha-soc-ctl` (default `/usr/bin/airoha-soc-ctl`, override
  with `--ctl`);
- `id`, `jq`, `iperf3`, `ip`, `dmesg`, `timeout`, `awk`, `grep`, `tr`, `head`,
  `tail`, `sed`, `date`, `sleep`, `wc`, `mktemp`, `dirname` and `sh`;
- readable `/proc/stat` and `/proc/uptime` for CPU and duration measurements;
- readable `dmesg` baseline;
- a writable `--json-report` destination when that option is used (a
  preflight temporary file is created and removed before any traffic starts).

`airoha-flowgen` (default `/usr/bin/airoha-flowgen`) is optional. When it is
absent or `--no-flowgen` is given, the PT and microburst tests use iperf3 and
the flow-count-only sub-checks are explicit SKIPs with the reason. When
flowgen is available, the harness raises its own `ulimit -n` to at least
`--flows + 256` so the child inherits enough descriptors; if the system hard
limit cannot satisfy that, device prerequisites fail instead of running a
smaller flow count.

Chip identity is read from `/proc/device-tree/compatible`, the device-tree
model, or a numeric `caps.chip_family` that is literally 7581/7583/7552. The
harness deliberately does not infer the SoC from `caps.hart_count` (that would
make the expected-hart check circular). Pass `--chip AN7581|AN7583|AN7552` if
the target exposes none of those identity sources. Expected NPU online harts
are 8, 6 and 2 respectively.

All commands use `airoha-soc-ctl --json <command>` and validate the object with
`jq`; missing fields, wrong types or non-JSON output are failures, not zeros.

## Peer setup

M2/M3 traffic checks run only when `--peer ADDR` is supplied. Without a peer
those checks are SKIP and the M2/M3 gates are INCOMPLETE. The harness does not
configure bridge/PPPoE/NAT itself; the target must already be forwarding
through the desired PON profile.

Default peer ports are separate so servers can run alongside each other:

| Phase | Default port | Peer server |
| --- | --- | --- |
| M2/M3 iperf3 | 5201 TCP | `iperf3 -s -p 5201` |
| M4 PT flood | 5203 TCP | flowgen `--server --tcp --host 0.0.0.0 --port 5203 --flows 32000 --seconds 400000`; iperf3 fallback: `iperf3 -s -p 5203` |
| M4 microburst | 5204 UDP | flowgen `--server --udp --host 0.0.0.0 --port 5204 --flows 32000 --seconds 400000`; iperf3 fallback: `iperf3 -s -p 5204` |

The flowgen server's defaults are only 1024 flows and 30 seconds. For a long
run the peer server **must** be started with `--flows` at least as large as the
client `--flows` and `--seconds` long enough for the peer process to still be
listening when the client starts that phase. The harness runs the 72 h PT
flood and then the 24 h microburst, so a server started at the beginning of
the run needs to stay up for roughly 96 h + churn overhead (400000 s covers
this); alternatively start the UDP server only shortly before the microburst
phase, with a duration covering that phase. If the peer-side server has
already exited, the PT flood will fail early at the established-socket sample.

Ports are configurable with `--iperf-port`, `--pt-port` and `--burst-port`.
The PT fallback uses `iperf3 -P <--iperf-pt-streams>` for `--duration-sec`;
the UDP microburst fallback uses `iperf3 -u -b 0 -P <--iperf-burst-streams>`
for `--burst-sec`.

## M2 checks

- `caps` JSON schema and summary of chip/revision/hart count/PPE2/FTTR/driver
  ABI.
- `npu status`: `ready_magic == 1329733717` (`0x4F4E5055`), number of
  `online == true` harts at least the chip-family expectation, and zero total
  reported hart faults.
- `ifc counters`: all 64 records with slots 0..63, numeric
  packets/bytes/hits.
- `fe status`: schema check and both QDMA free descriptor counters greater
  than zero.
- Optional iperf3 TCP in both directions (normal and `-R`) when `--peer` is
  given. With `--min-mbps N` each direction must reach at least N Mbps;
  otherwise the measured Mbps are reported without a line-rate floor.
- CPU softirq is computed from the delta of `/proc/stat` over the iperf3
  window. `softirq_pct = 100 * delta(softirq) / delta(total)` must be `< 3%`.
  The measured percentage, tick counts and the CPU0..CPU3 idle percentage
  from the same window are recorded. With no peer this is SKIP because there
  is no traffic window.
- At the end, a new-match dmesg scan (baseline timestamp-normalised) fails on
  new `ponmac-error`, panic, or `airoha`/`npu` error/fail/timeout/hang lines.

## M3 checks

- `xpon state` JSON schema, `line_state == 2` (O5), non-empty `netdev`, and
  `ip link show dev <netdev>` success.
- `xpon tconts` JSON schema and at least one `valid == true` record.
- `ppe overview` JSON schema and initial entry count.
- With a peer, bidirectional iperf3 traffic runs while `/proc/stat`, `ppe
  overview` and `ifc counters` are sampled before and after. The test passes
  only if either PPE `entries` increases or the sum of IFC hits increases, and
  if the aggregate CPU0..CPU3 idle percentage (idle+iowait over user..steal)
  is `>= 96%`. Per-core idle values are reported. A missing cpu2/cpu3 yields
  a FAIL, not an invented idle figure.

## M4 checks and honest coverage

M4 first samples a QDMA free-descriptor baseline, captures IFC baseline
counters, and then starts the PT flood:

1. **PT flood**: `airoha-flowgen --tcp --flows <--flows> --seconds
   <--duration-sec>` when available, otherwise iperf3 `-P ... -t ...` and the
   32000-flow sub-gate remains SKIP. The client run is validated against the
   requested flow count/seconds, positive bytes and send calls. The measured
   wall runtime is compared with `--duration-sec` (a tolerance of one second);
   a client that exits early is a FAIL.
2. **Early no-peer detection**: for flowgen, the harness samples
   `/proc/net/tcp` and `/proc/net/tcp6` for ESTABLISHED sockets to `--pt-port`.
   If zero appear after warmup, it terminates the flood and fails early instead
   of burning 72 h with no load. The maximum sample is recorded. This local
   sample is also what the full 32000-flow gate uses; flowgen's own JSON
   `flows` field is the configured maximum, not proof of established sockets.
3. **Optical/T-CONT churn**: each cycle removes and restores the optical path
   and waits (bounded by `--restore-timeout-sec`) for O5, valid T-CONT records
   and a healthy xPON state. Preferred physical mechanism is
   `AIROHA_FIBER_FAULT_CMD` (or `--fiber-fault-cmd`): the command prefix is
   run with one appended shell-quoted argument, `unplug` or `plug`, and the
   cleanup trap attempts a final `plug`. Without the hook the harness uses
   `airoha-soc-ctl --json xpon set-tx-disable 1` then `0`; every log and report
   names that as `tx-disable-simulation`, never as physical fiber work.
4. **Rate-mode/T-CONT reconfiguration**: each cycle switches `xpon set-mode`
   to the next mode in 0..6, toggles TX disable 1/0 with `--reconfig-hold-sec`,
   returns to the original mode, and again waits for O5 + valid T-CONT. The
   original mode is read before churn and restored on failure and in the
   cleanup trap.
5. **10G -> 1G/2.5G microburst**: after PT/churn, PON must still be O5. With
   flowgen the harness runs UDP with the configured flows and duration;
   otherwise it runs `iperf3 -u -b 0 -P N -t <--burst-sec>` and explicitly
   SKIPs only the per-flow-count part. Measured runtime is checked against
   `--burst-sec`.
6. **QDMA descriptor recovery**: after all traffic and `--settle-sec`, the
   final `fe status` QDMA0/QDMA1 free descriptors must be >= their pre-M4
   baseline. Any decrease is FAIL.
7. **dmesg**: final scan for new `ponmac-error`, kernel panic, NPU/mailbox/MBQ
   timeout or OpenNPU timeout/hang/fault lines. Pre-existing baseline matches
   are reported separately; only new occurrences fail.

The PT flood, churn and microburst are bounded by `--duration-sec`,
`--cycles`, `--optical-cycles`, `--burst-sec`, `--restore-timeout-sec`, and
per-command timeouts. `START_AT=EPOCH` (or `--start-at EPOCH`) delays the PT
launch until that epoch; `BURST=N` (environment) is an alias for
`--burst-sec N`. The script never rewrites a requested parameter into a longer
or shorter one to make a check pass.

### Full-specification M4 gate

The following checks are reported under gate `M4-FULL`. They are PASS only
when both the full parameter target was requested and the executed test
passed. Shorter values produce explicit SKIP messages saying
"shortened ... NOT a 72h pass" (or the corresponding wording):

| Check | Full target |
| --- | --- |
| PT flood duration | `>= 259200` seconds (72 h), measured runtime also checked |
| PT flow count | `--flows >= 32000`, flowgen path, zero socket errors, sampled ESTABLISHED sockets >= requested flows |
| Optical physical churn | physical hook present and >= 50 completed cycles |
| T-CONT/rate reconfiguration | >= 100 completed cycles |
| Microburst duration | `>= 86400` seconds (24 h) |
| Microburst per-flow count | flowgen UDP path used; iperf3 fallback is SKIP |

`result.m4_full_spec_gate_complete` is true only when every normal M4 check
and every M4-FULL check is PASS. `--smoke` never satisfies this. The full
gate also requires the base M4 socket-error and flow-count checks to pass, so
an iperf3-only run can execute useful traffic tests but is accurately reported
as incomplete for the 32000-flow acceptance claim.

## Options

```text
--host | --device         Select mode (default host).
--smoke                   Short device defaults: duration 60s, cycles 2,
                          optical 1, burst 5s, flows 256, iperf 2s.
                          Explicit options override smoke defaults.

Device limits/timing:
  --duration-sec N          default 259200 (72 h)
  --cycles N                default 100
  --optical-cycles N        default cycles/2 (50 at default)
  --burst-sec N             default 86400 (24 h); env BURST=N alias
  --flows N                 default 32000
  --start-at EPOCH          optional; env START_AT=EPOCH alias
  --fault-hold-sec N        default 2 (smoke 1)
  --reconfig-hold-sec N     default 1
  --restore-timeout-sec N   default 60 (smoke 20)
  --settle-sec N            default 10 (smoke 2)
  --cmd-timeout-sec N       default 30
  --iperf-sec N             default 10 (smoke 2)
  --iperf-streams N         default 4 (smoke 2)
  --iperf-pt-streams N      default 32 (smoke 8)
  --iperf-burst-streams N   default 8 (smoke 2)
  --min-mbps N              default 0 (report only; optional M2 floor)
  --peer ADDR               enable traffic checks; default none
  --chip NAME               force AN7581/AN7583/AN7552
  --ctl PATH                default /usr/bin/airoha-soc-ctl
  --flowgen PATH            default /usr/bin/airoha-flowgen
  --no-flowgen              force iperf3 fallbacks
  --iperf-port N            default 5201
  --pt-port N               default 5203
  --burst-port N            default 5204
  --fiber-fault-cmd CMD     physical unplug/plug hook; env
                            AIROHA_FIBER_FAULT_CMD
  --json-report PATH        write full JSON result report
```

Host path options are listed by `--help`; every component directory can be
redirected independently.

## JSON report

The optional report has schema `airoha-torture-selftest/v1`:

- `mode`, `hostname`, `kernel`, `started_at`, `finished_at`;
- `parameters`: resolved paths/targets/limits actually used;
- `result`: PASS/FAIL/SKIP counts, `all_checks_passed` (no FAIL; SKIPs do not
  make it false, so inspect the gate booleans), `hardware_validation_performed`,
  `full_spec_claimed`, and the M1/M2/M3/M4 gate booleans;
- `checks[]`: one `{gate,name,status,detail}` object per printed check. Details
  carry measured values (firmware bytes, throughput, CPU percentages, IFC/PPE
  counts, cycle counts, QDMA descriptors, dmesg match counts, elapsed seconds)
  and the reason for every SKIP.

Report JSON is written atomically through a temporary file in the destination
directory; the destination's parent directories are created when possible.

## Known limitations

- Host mode is a build/static check. It does not establish any silicon
  behavior, and the harness never emits hardware validation claims for it.
- Device mode requires an actual target, drivers and loaded firmware. This
  repository's authoring environment had no AN7581/AN7583/AN7552 board, so
  device results must come from an operator run on real hardware.
- M3 traffic checks use the preconfigured forwarding path; the harness does
  not create bridge VLAN, PPPoE, FullCone NAT or IPv6 profiles. It observes
  O5, netdev, T-CONT, PPE/IFC counters and CPU idle on whatever path the peer
  traffic takes.
- The M2 line-rate ceiling is topology dependent and therefore opt-in through
  `--min-mbps`; the default run reports measured Mbps but does not invent a
  speed target.
- The physical fiber path is exercised only when a hook is supplied. The
  TX-disable path is a controller-level simulation and the report says so.
- UDP has no connection handshake. The microburst check proves the client's
  send calls/bytes, the requested elapsed time and the O5 precondition; it
  does not by itself prove that the peer UDP server received each datagram.
  Run and watch the peer server when validating the 10G -> 1G/2.5G path.
- `flowgen` reports configured flow count and socket errors but does not prove
  established concurrency itself; the harness adds an independent point-in-
  time `/proc/net/tcp{,6}` ESTABLISHED sample. A sampled count below 32000 is
  reported as a SKIP for the full-flow gate rather than a pass.
- A dmesg ring buffer can wrap during very long runs. The scan compares
  timestamp-stripped message multiplicities against the captured baseline;
  it does not claim access to dropped kernel messages.
