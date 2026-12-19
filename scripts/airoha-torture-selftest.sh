#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Honest self-test harness for the Airoha Open SoC enablement stack.
#
# Host mode exercises the build/static baseline (spec M1): clean-room gate,
# three RV32 firmware configurations, Rust OMCI tests, C userspace builds,
# flowgen compile and the host patch dry-run.  Host mode never claims silicon
# validation for M2-M4.
#
# Device mode must run as root on the target with the real
# /usr/bin/airoha-soc-ctl, jq and iperf3.  It samples the documented JSON
# contract in docs/COMMON_CONTRACT.md and records every PASS/FAIL/SKIP.  Long
# tests are bounded by explicit parameters and are never reported as a 72 h /
# 50-cycle / 100-cycle / 24 h acceptance run when shortened.
#
# See docs/SELFTEST.md for prerequisites, peer-server setup and limitations.

set -euo pipefail
export LC_ALL=C
# Cargo is often installed in the invoking user's home rather than on the
# non-interactive PATH used by build scripts.  Add it when present.
if [ -d "${HOME:-/root}/.cargo/bin" ]; then
	PATH="$PATH:${HOME:-/root}/.cargo/bin"
fi
export PATH

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

MODE=""
SMOKE=0

# Host-mode paths (empty means derive from --repo after parsing).
REPO_ROOT="$DEFAULT_REPO_ROOT"
CLEANROOM=""
FIRMWARE_DIR=""
CONTROL_DIR=""
HOST_PATCHES_DIR=""
HOST_PATCH_TARGET="${AIROHA_LINUX_TREE:-}"
FLOWGEN_SRC=""
OAMD_DIR=""
SOC_CTL_DIR=""

# Device-mode paths and targets.
CTL="/usr/bin/airoha-soc-ctl"
FLOWGEN_BIN="/usr/bin/airoha-flowgen"
NO_FLOWGEN=0
PEER="${AIROHA_PEER:-}"
CHIP=""
FIBER_FAULT_CMD="${AIROHA_FIBER_FAULT_CMD:-}"

IPERF_PORT=5201
PT_PORT=5203
BURST_PORT=5204

# Device numeric parameters (empty means derive defaults after parsing).
DURATION_SEC=""
CYCLES=""
OPTICAL_CYCLES=""
BURST_SEC_CLI=""
FLOWS=""
IPERF_SEC=""
IPERF_STREAMS=""
IPERF_PT_STREAMS=""
IPERF_BURST_STREAMS=""
FAULT_HOLD_SEC=""
RECONFIG_HOLD_SEC=""
RESTORE_TIMEOUT_SEC=""
SETTLE_SEC=""
CMD_TIMEOUT_SEC=""
MIN_MBPS=""
START_AT="${START_AT:-}"
BURST_ENV="${BURST:-}"

JSON_REPORT=""

PASS_COUNT=0
FAIL_COUNT=0
SKIP_COUNT=0
CHECK_LOG=""
WORK_DIR=""
BG_PIDS=""
PT_PID=""
RESTORE_NEEDED=0
PHYSICAL_UNPLUGGED=0
ORIG_MODE=""
CHIP_KERNEL=""
HOST_NAME=""
HAVE_FLOWGEN=0

# M4 result state used by the full-spec coverage rows.
PT_ATTEMPTED=0
PT_OK=0
PT_TOOL=""
PT_ERRORS="0"
PT_EST_SAMPLE=0
PT_OVERLAP=1
OPTICAL_PHYSICAL=0
OPTICAL_DONE=0
OPTICAL_OK=0
RECONFIG_DONE=0
RECONFIG_OK=0
BURST_ATTEMPTED=0
BURST_OK=0
BURST_TOOL=""
BURST_ERRORS="0"
M4_BASELINE_OK=0
M4_TRAFFIC_ATTEMPTED=0
CTL_FAIL_MSG=""
STARTED_ISO=""
PT_RC=""
PT_ERR_MSG=""
PT_BYTES="0"
PT_SENDS="0"
PT_FAIL_EARLY=""
PT_START_UPTIME=""
PT_END_UPTIME=""
PT_ELAPSED_SEC="0"
BURST_START_UPTIME=""
BURST_END_UPTIME=""
BURST_ELAPSED_SEC="0"
OPTICAL_ERR_MSG=""
RECONFIG_ERR_MSG=""
IPERF_FWD_MBPS=""
IPERF_REV_MBPS=""
IPERF_FAIL_MSG=""
RECOVERY_MSG=""

usage() {
	cat <<'USAGE_EOF'
Airoha Open SoC torture self-test

Usage:
  scripts/airoha-torture-selftest.sh [--host] [host options]
  scripts/airoha-torture-selftest.sh --device [device options]

Modes:
  --host                     Build/static M1 checks (default). Never claims
                             M2-M4 hardware validation.
  --device                   Root-only target run; requires airoha-soc-ctl,
                             jq, iperf3, ip, dmesg and timeout. Fails closed if
                             any prerequisite is missing.
  --smoke                    Short device smoke defaults (60s flood, 2
                             reconfig cycles, 1 optical cycle, 5s burst,
                             256 flows, 2s iperf). Explicit options override
                             smoke defaults. A smoke run is never a full M4
                             acceptance run.

Host path options:
  --repo PATH                Package root (default: parent of scripts/).
  --firmware-dir PATH        airoha-npu-firmware directory.
  --control-dir PATH         airoha-pon-control directory.
  --oamd-dir PATH            airoha-oamd directory (Makefile build).
  --soc-ctl-dir PATH         airoha-soc-ctl directory (Makefile build).
  --host-patches-dir PATH    host-patches directory.
  --host-patch-target PATH   Kernel tree passed to apply-host-patches.sh;
                             omitted means let that script auto-detect.
  --cleanroom PATH           scripts/check_cleanroom.sh path.
  --flowgen-src PATH         tools/airoha-flowgen.c path.

Device path/server options:
  --peer ADDR                Peer address for traffic tests. Without it the
                             traffic-dependent M2/M3/M4 checks are SKIP.
  --ctl PATH                 airoha-soc-ctl binary (default
                             /usr/bin/airoha-soc-ctl).
  --flowgen PATH             airoha-flowgen binary (default
                             /usr/bin/airoha-flowgen).
  --no-flowgen               Ignore airoha-flowgen and use iperf3 fallbacks;
                             per-flow count checks remain explicit SKIPs.
  --iperf-port N             iperf3 port for M2/M3 (default 5201).
  --pt-port N                flowgen/iperf3 port for the PT flood (5203).
  --burst-port N             flowgen/iperf3 UDP port for microburst (5204).
  --chip NAME                AN7581, AN7583 or AN7552. Auto-detected from
                             device-tree when omitted; pass this when the
                             target identity cannot be read.
  --fiber-fault-cmd CMD      Physical optical plug/unplug hook. CMD is run
                             through sh with one extra argument, "unplug" or
                             "plug". Env: AIROHA_FIBER_FAULT_CMD.

Device load/test parameters:
  --duration-sec N           PT flood duration; default 259200 (72 h).
  --cycles N                 T-CONT/rate reconfiguration cycles; default 100.
  --optical-cycles N         Optical/T-CONT loss cycles; default cycles/2
                             (50 with the default --cycles 100).
  --burst-sec N              UDP microburst duration; default 86400 (24 h).
                             Env BURST=N is an alias.
  --flows N                  flowgen per-flow count; default 32000.
  --start-at EPOCH           Unix epoch at which to start the PT flood.
                             Env START_AT=EPOCH is an alias. Default now.
  --iperf-sec N              Seconds per iperf3 direction for M2/M3 (10;
                             smoke 2).
  --iperf-streams N          iperf3 -P for M2/M3 (4; smoke 2).
  --iperf-pt-streams N       iperf3 -P for the PT fallback (32; smoke 8).
  --iperf-burst-streams N    iperf3 -P for UDP microburst fallback (8;
                             smoke 2).
  --min-mbps N               Optional minimum throughput for each M2
                             iperf3 direction; 0 (default) reports measured
                             throughput without asserting a line-rate floor.
  --fault-hold-sec N         Seconds the optical path stays down (2; smoke 1).
  --reconfig-hold-sec N      Seconds TX stays disabled per reconfig cycle (1).
  --restore-timeout-sec N    Seconds to wait for O5 + valid T-CONT after a
                             loss/reconfig (60; smoke 20).
  --settle-sec N             Quiet time before final QDMA descriptor read
                             (10; smoke 2).
  --cmd-timeout-sec N        Per airoha-soc-ctl timeout (30).
  --json-report PATH         Write a JSON result report to PATH.

Notes:
  * Peer services for a full run: iperf3 server on --iperf-port; flowgen TCP
    server on --pt-port; flowgen UDP server on --burst-port (or iperf3 servers
    on the same ports when using --no-flowgen / when flowgen is absent).
    A flowgen server must be started with --flows >= this test's --flows and
    --seconds long enough to remain listening for the entire test schedule
    (for the default 72 h + 24 h sequence use e.g. --seconds 400000); its
    defaults (1024 flows / 30 s) are far too small.  See docs/SELFTEST.md.
  * Emergency cleanup always tries to terminate background flows and restore
    TX-disable=0 / original xPON mode when this harness changed them.
USAGE_EOF
}

die_usage() {
	printf 'airoha-torture-selftest: %s\n\n' "$*" >&2
	usage >&2
	exit 2
}

option_value() {
	local opt="$1" count="$2"
	if [ "$count" -lt 2 ]; then
		die_usage "$opt requires a value"
	fi
}

set_mode() {
	local wanted="$1"
	if [ -n "$MODE" ] && [ "$MODE" != "$wanted" ]; then
		die_usage "choose either --host or --device, not both"
	fi
	MODE="$wanted"
}

# Tiny JSON string escaper; keeps host mode independent of jq.
json_escape() {
	local s="$1"
	s="${s//\\/\\\\}"
	s="${s//\"/\\\"}"
	s="${s//$'\n'/\\n}"
	s="${s//$'\r'/\\r}"
	s="${s//$'\t'/\\t}"
	printf '%s' "$s"
}

b2() {
	if [ "$1" = 1 ]; then printf 'true'; else printf 'false'; fi
}

while [ $# -gt 0 ]; do
	case "$1" in
	--host) set_mode host; shift ;;
	--device) set_mode device; shift ;;
	--smoke) SMOKE=1; shift ;;
	--help|-h) usage; exit 0 ;;
	--repo) option_value "$1" "$#"; REPO_ROOT="$2"; shift 2 ;;
	--firmware-dir) option_value "$1" "$#"; FIRMWARE_DIR="$2"; shift 2 ;;
	--control-dir) option_value "$1" "$#"; CONTROL_DIR="$2"; shift 2 ;;
	--oamd-dir) option_value "$1" "$#"; OAMD_DIR="$2"; shift 2 ;;
	--soc-ctl-dir) option_value "$1" "$#"; SOC_CTL_DIR="$2"; shift 2 ;;
	--host-patches-dir) option_value "$1" "$#"; HOST_PATCHES_DIR="$2"; shift 2 ;;
	--host-patch-target) option_value "$1" "$#"; HOST_PATCH_TARGET="$2"; shift 2 ;;
	--cleanroom) option_value "$1" "$#"; CLEANROOM="$2"; shift 2 ;;
	--flowgen-src) option_value "$1" "$#"; FLOWGEN_SRC="$2"; shift 2 ;;
	--peer) option_value "$1" "$#"; PEER="$2"; shift 2 ;;
	--ctl) option_value "$1" "$#"; CTL="$2"; shift 2 ;;
	--flowgen) option_value "$1" "$#"; FLOWGEN_BIN="$2"; shift 2 ;;
	--no-flowgen) NO_FLOWGEN=1; shift ;;
	--iperf-port) option_value "$1" "$#"; IPERF_PORT="$2"; shift 2 ;;
	--pt-port) option_value "$1" "$#"; PT_PORT="$2"; shift 2 ;;
	--burst-port) option_value "$1" "$#"; BURST_PORT="$2"; shift 2 ;;
	--chip) option_value "$1" "$#"; CHIP="$2"; shift 2 ;;
	--fiber-fault-cmd) option_value "$1" "$#"; FIBER_FAULT_CMD="$2"; shift 2 ;;
	--duration-sec) option_value "$1" "$#"; DURATION_SEC="$2"; shift 2 ;;
	--cycles) option_value "$1" "$#"; CYCLES="$2"; shift 2 ;;
	--optical-cycles) option_value "$1" "$#"; OPTICAL_CYCLES="$2"; shift 2 ;;
	--burst-sec) option_value "$1" "$#"; BURST_SEC_CLI="$2"; shift 2 ;;
	--flows) option_value "$1" "$#"; FLOWS="$2"; shift 2 ;;
	--start-at) option_value "$1" "$#"; START_AT="$2"; shift 2 ;;
	--iperf-sec) option_value "$1" "$#"; IPERF_SEC="$2"; shift 2 ;;
	--iperf-streams) option_value "$1" "$#"; IPERF_STREAMS="$2"; shift 2 ;;
	--iperf-pt-streams) option_value "$1" "$#"; IPERF_PT_STREAMS="$2"; shift 2 ;;
	--iperf-burst-streams) option_value "$1" "$#"; IPERF_BURST_STREAMS="$2"; shift 2 ;;
	--min-mbps) option_value "$1" "$#"; MIN_MBPS="$2"; shift 2 ;;
	--fault-hold-sec) option_value "$1" "$#"; FAULT_HOLD_SEC="$2"; shift 2 ;;
	--reconfig-hold-sec) option_value "$1" "$#"; RECONFIG_HOLD_SEC="$2"; shift 2 ;;
	--restore-timeout-sec) option_value "$1" "$#"; RESTORE_TIMEOUT_SEC="$2"; shift 2 ;;
	--settle-sec) option_value "$1" "$#"; SETTLE_SEC="$2"; shift 2 ;;
	--cmd-timeout-sec) option_value "$1" "$#"; CMD_TIMEOUT_SEC="$2"; shift 2 ;;
	--json-report) option_value "$1" "$#"; JSON_REPORT="$2"; shift 2 ;;
	*) die_usage "unknown option: $1" ;;
	esac
done

[ -n "$MODE" ] || MODE="host"

# A --repo override should also move the default sub-paths; explicit paths win.
[ -n "$CLEANROOM" ] || CLEANROOM="$REPO_ROOT/scripts/check_cleanroom.sh"
[ -n "$FIRMWARE_DIR" ] || FIRMWARE_DIR="$REPO_ROOT/airoha-npu-firmware"
[ -n "$CONTROL_DIR" ] || CONTROL_DIR="$REPO_ROOT/airoha-pon-control"
[ -n "$OAMD_DIR" ] || OAMD_DIR="$CONTROL_DIR/airoha-oamd"
[ -n "$SOC_CTL_DIR" ] || SOC_CTL_DIR="$CONTROL_DIR/airoha-soc-ctl"
[ -n "$HOST_PATCHES_DIR" ] || HOST_PATCHES_DIR="$REPO_ROOT/host-patches"
[ -n "$FLOWGEN_SRC" ] || FLOWGEN_SRC="$REPO_ROOT/tools/airoha-flowgen.c"

# Smoke defaults are deliberately short; explicit options always win.
if [ "$SMOKE" = 1 ]; then
	# Long enough to cover warmup + one optical churn + one reconfiguration
	# cycle even when each recovery reaches --restore-timeout-sec.
	: "${DURATION_SEC:=60}"
	: "${CYCLES:=2}"
	: "${OPTICAL_CYCLES:=1}"
	: "${BURST_SEC:=5}"
	: "${FLOWS:=256}"
	: "${IPERF_SEC:=2}"
	: "${IPERF_STREAMS:=2}"
	: "${IPERF_PT_STREAMS:=8}"
	: "${IPERF_BURST_STREAMS:=2}"
	: "${FAULT_HOLD_SEC:=1}"
	: "${RECONFIG_HOLD_SEC:=1}"
	: "${RESTORE_TIMEOUT_SEC:=20}"
	: "${SETTLE_SEC:=2}"
else
	: "${DURATION_SEC:=259200}"
	: "${CYCLES:=100}"
	: "${OPTICAL_CYCLES:=$((CYCLES / 2))}"
	[ "$OPTICAL_CYCLES" -ge 1 ] || OPTICAL_CYCLES=1
	: "${BURST_SEC:=86400}"
	: "${FLOWS:=32000}"
	: "${IPERF_SEC:=10}"
	: "${IPERF_STREAMS:=4}"
	: "${IPERF_PT_STREAMS:=32}"
	: "${IPERF_BURST_STREAMS:=8}"
	: "${FAULT_HOLD_SEC:=2}"
	: "${RECONFIG_HOLD_SEC:=1}"
	: "${RESTORE_TIMEOUT_SEC:=60}"
	: "${SETTLE_SEC:=10}"
fi
: "${CMD_TIMEOUT_SEC:=30}"
: "${MIN_MBPS:=0}"

# --burst-sec wins over the BURST environment alias, which in turn wins over
# the normal/smoke default chosen above.
if [ -n "$BURST_SEC_CLI" ]; then
	BURST_SEC="$BURST_SEC_CLI"
elif [ -n "$BURST_ENV" ]; then
	BURST_SEC="$BURST_ENV"
fi

uint_or_die() {
	local name="$1" value="$2" min="$3"
	if ! [[ "$value" =~ ^[0-9]+$ ]] || [ "$value" -lt "$min" ]; then
		die_usage "$name must be an integer >= $min (got '$value')"
	fi
}

port_or_die() {
	local value="$1"
	if ! [[ "$value" =~ ^[0-9]+$ ]] || [ "$value" -lt 1 ] || [ "$value" -gt 65535 ]; then
		die_usage "port must be 1..65535 (got '$value')"
	fi
}

uint_or_die --duration-sec "$DURATION_SEC" 1
uint_or_die --cycles "$CYCLES" 1
uint_or_die --optical-cycles "$OPTICAL_CYCLES" 1
uint_or_die --burst-sec "$BURST_SEC" 1
uint_or_die --flows "$FLOWS" 1
uint_or_die --iperf-sec "$IPERF_SEC" 1
uint_or_die --iperf-streams "$IPERF_STREAMS" 1
uint_or_die --iperf-pt-streams "$IPERF_PT_STREAMS" 1
uint_or_die --iperf-burst-streams "$IPERF_BURST_STREAMS" 1
uint_or_die --min-mbps "$MIN_MBPS" 0
uint_or_die --fault-hold-sec "$FAULT_HOLD_SEC" 1
uint_or_die --reconfig-hold-sec "$RECONFIG_HOLD_SEC" 1
uint_or_die --restore-timeout-sec "$RESTORE_TIMEOUT_SEC" 1
uint_or_die --settle-sec "$SETTLE_SEC" 0
uint_or_die --cmd-timeout-sec "$CMD_TIMEOUT_SEC" 1
port_or_die "$IPERF_PORT"
port_or_die "$PT_PORT"
port_or_die "$BURST_PORT"
if [ -n "$START_AT" ]; then
	uint_or_die START_AT "$START_AT" 0
fi
case "$CHIP" in
	""|AN7581|AN7583|AN7552) ;;
	*) die_usage "--chip must be AN7581, AN7583 or AN7552" ;;
esac
if [ "$SMOKE" = 1 ] && [ "$MODE" = host ]; then
	# Harmless, but make the semantics obvious: --smoke does not shorten host
	# builds and does not turn them into hardware validation.
	printf 'Note: --smoke only affects device-mode defaults; host mode runs its full checks.\n'
fi

init_runtime() {
	WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/airoha-selftest.XXXXXX")"
	CHECK_LOG="$WORK_DIR/checks.tsv"
	: > "$CHECK_LOG"
	HOST_NAME="$(hostname 2>/dev/null || cat /proc/sys/kernel/hostname 2>/dev/null || printf unknown)"
	CHIP_KERNEL="$(uname -r 2>/dev/null || printf unknown)"
	STARTED_ISO="$(date -u +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || true)"
	trap cleanup EXIT
	trap 'exit 130' INT
	trap 'exit 143' TERM
}

cleanup() {
	local rc=$?
	local pid
	trap - EXIT INT TERM

	# Stop every background traffic wrapper first so it cannot compete with
	# the optical/mode restoration below.
	for pid in $BG_PIDS; do
		if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
			kill -TERM "$pid" 2>/dev/null || true
		fi
	done
	if [ -n "$BG_PIDS" ]; then
		sleep 0.2 2>/dev/null || sleep 1
		for pid in $BG_PIDS; do
			if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
				kill -KILL "$pid" 2>/dev/null || true
			fi
		done
	fi
	for pid in $BG_PIDS; do
		if [ -n "$pid" ]; then
			wait "$pid" 2>/dev/null || true
		fi
	done

	if [ "${MODE:-host}" = device ] && [ "$PHYSICAL_UNPLUGGED" = 1 ] && [ -n "$FIBER_FAULT_CMD" ]; then
		if command -v timeout >/dev/null 2>&1; then
			timeout 10 sh -c "$FIBER_FAULT_CMD \"\$1\"" airoha-selftest-fiber plug >/dev/null 2>&1 || true
		else
			sh -c "$FIBER_FAULT_CMD \"\$1\"" airoha-selftest-fiber plug >/dev/null 2>&1 || true
		fi
	fi

	if [ "${MODE:-host}" = device ] && [ "$RESTORE_NEEDED" = 1 ] && [ -x "$CTL" ]; then
		if command -v timeout >/dev/null 2>&1; then
			timeout 10 "$CTL" --json xpon set-tx-disable 0 >/dev/null 2>&1 || true
			if [ -n "$ORIG_MODE" ]; then
				timeout 10 "$CTL" --json xpon set-mode "$ORIG_MODE" >/dev/null 2>&1 || true
			fi
		else
			"$CTL" --json xpon set-tx-disable 0 >/dev/null 2>&1 || true
			if [ -n "$ORIG_MODE" ]; then
				"$CTL" --json xpon set-mode "$ORIG_MODE" >/dev/null 2>&1 || true
			fi
		fi
	fi

	if [ -n "${WORK_DIR:-}" ] && [ -d "$WORK_DIR" ]; then
		rm -rf -- "$WORK_DIR"
	fi
	exit "$rc"
}

record_check() {
	local gate="$1" name="$2" status="$3" detail="${4:-}"
	detail="$(printf '%s' "$detail" | tr '\r\n\t' '   ')"
	case "$status" in
	PASS) PASS_COUNT=$((PASS_COUNT + 1)) ;;
	FAIL) FAIL_COUNT=$((FAIL_COUNT + 1)) ;;
	SKIP) SKIP_COUNT=$((SKIP_COUNT + 1)) ;;
	*) printf 'internal error: invalid check status %s\n' "$status" >&2; exit 2 ;;
	esac
	if [ -n "$detail" ]; then
		printf '[%s] %-6s %s: %s\n' "$gate" "$status" "$name" "$detail"
	else
		printf '[%s] %-6s %s\n' "$gate" "$status" "$name"
	fi
	printf '%s\t%s\t%s\t%s\n' "$gate" "$name" "$status" "$detail" >> "$CHECK_LOG"
}

show_log_tail() {
	local file="$1" lines="${2:-20}"
	[ -s "$file" ] || return 0
	printf '        --- last %s lines of output ---\n' "$lines"
	tail -n "$lines" "$file" | sed 's/^/        /'
}

run_timeout() {
	local secs="$1"
	shift
	if command -v timeout >/dev/null 2>&1; then
		timeout "$secs" "$@"
	else
		"$@"
	fi
}

monotonic_now() {
	awk '{ print $1 }' /proc/uptime 2>/dev/null || true
}

elapsed_between() {
	awk -v a="$1" -v b="$2" 'BEGIN { printf "%.2f", (b - a) }'
}

gate_complete() {
	local gate="$1"
	[ -n "$CHECK_LOG" ] && [ -f "$CHECK_LOG" ] || return 1
	awk -F '\t' -v g="$gate" '
		$1 == g {
			if ($3 == "PASS") p++
			else if ($3 == "FAIL") f++
			else if ($3 == "SKIP") s++
		}
		END { exit !(p > 0 && f == 0 && s == 0) }
	' "$CHECK_LOG"
}


# ---------------------------------------------------------------------------
# Host mode: spec M1 build/static baseline only.
# ---------------------------------------------------------------------------

host_cleanroom() {
	local log="$WORK_DIR/host-cleanroom.log"
	if [ ! -f "$CLEANROOM" ]; then
		record_check M1 "cleanroom gate" FAIL "scripts/check_cleanroom.sh missing at $CLEANROOM"
		return
	fi
	if run_timeout 600 bash "$CLEANROOM" "$REPO_ROOT" >"$log" 2>&1; then
		record_check M1 "cleanroom gate" PASS "scripts/check_cleanroom.sh passed (SPDX, banned symbols, ABI, invariants)"
	else
		record_check M1 "cleanroom gate" FAIL "scripts/check_cleanroom.sh failed"
		show_log_tail "$log" 30
	fi
}

host_firmware() {
	local cross="${CROSS_COMPILE:-riscv64-unknown-elf-}"
	local cc="${cross}gcc"
	local soc wifi bin log size
	if [ ! -f "$FIRMWARE_DIR/Makefile" ]; then
		record_check M1 "firmware builds" SKIP "component airoha-npu-firmware missing Makefile at $FIRMWARE_DIR"
		return
	fi
	if ! command -v "$cc" >/dev/null 2>&1; then
		record_check M1 "firmware builds" SKIP "cross toolchain $cc not found (component airoha-npu-firmware not built)"
		return
	fi
	for cfg in "AN7552 NOWIFI" "AN7583 MT7992" "AN7581 NOWIFI"; do
		read -r soc wifi <<<"$cfg"
		log="$WORK_DIR/host-fw-${soc}_${wifi}.log"
		bin="$FIRMWARE_DIR/build/${soc}_${wifi}/npu_rv32.bin"
		if run_timeout 300 make -C "$FIRMWARE_DIR" SOC="$soc" WIFI="$wifi" \
			CROSS_COMPILE="$cross" >"$log" 2>&1; then
			if [ ! -f "$bin" ]; then
				record_check M1 "firmware $soc/$wifi" FAIL "build succeeded but $bin is missing"
				continue
			fi
			size="$(wc -c < "$bin" | tr -d '[:space:]')"
			if awk -v s="$size" 'BEGIN { exit !(s > 0 && s < 49152) }'; then
				record_check M1 "firmware $soc/$wifi" PASS "npu_rv32.bin is $size bytes (< 49152); build via Makefile"
			else
				record_check M1 "firmware $soc/$wifi" FAIL "npu_rv32.bin is $size bytes; limit is < 49152"
			fi
		else
			record_check M1 "firmware $soc/$wifi" FAIL "make SOC=$soc WIFI=$wifi failed"
			show_log_tail "$log" 25
		fi
	done
}

host_rust() {
	local crate="$CONTROL_DIR/airoha-omcid"
	local log
	if [ ! -f "$crate/Cargo.toml" ]; then
		record_check M1 "Rust airoha-omcid" SKIP "component airoha-pon-control/airoha-omcid missing (Cargo.toml not found at $crate)"
		return
	fi
	if ! command -v cargo >/dev/null 2>&1; then
		record_check M1 "Rust airoha-omcid" SKIP "cargo toolchain not found (component airoha-omcid not built)"
		return
	fi
	log="$WORK_DIR/host-cargo-test.log"
	if (cd "$crate" && run_timeout 900 cargo test) >"$log" 2>&1; then
		record_check M1 "cargo test airoha-omcid" PASS "cd airoha-omcid && cargo test"
	else
		record_check M1 "cargo test airoha-omcid" FAIL "cargo test failed"
		show_log_tail "$log" 35
	fi
	log="$WORK_DIR/host-cargo-check-tests.log"
	if (cd "$crate" && run_timeout 900 cargo check --tests) >"$log" 2>&1; then
		record_check M1 "cargo check --tests airoha-omcid" PASS "cd airoha-omcid && cargo check --tests"
	else
		record_check M1 "cargo check --tests airoha-omcid" FAIL "cargo check --tests failed"
		show_log_tail "$log" 35
	fi
}

host_c_make_tool() {
	local name="$1" dir="$2" log="$WORK_DIR/host-${1}.log"
	if [ ! -f "$dir/Makefile" ]; then
		record_check M1 "C11 $name" SKIP "component $name missing Makefile at $dir/Makefile"
		return
	fi
	if ! command -v make >/dev/null 2>&1; then
		record_check M1 "C11 $name" SKIP "make not found (component $name not built)"
		return
	fi
	if ! grep -q -- '-std=c11' "$dir/Makefile" || 	   ! grep -q -- '-Wall' "$dir/Makefile" || 	   ! grep -q -- '-Wextra' "$dir/Makefile" || 	   ! grep -q -- '-Werror' "$dir/Makefile"; then
		record_check M1 "C11 $name" FAIL "Makefile does not specify -std=c11 -Wall -Wextra -Werror"
		return
	fi
	if run_timeout 600 make -C "$dir" >"$log" 2>&1; then
		record_check M1 "C11 $name" PASS "make -C $name via its Makefile (-std=c11 -Wall -Wextra -Werror)"
	else
		record_check M1 "C11 $name" FAIL "make -C $dir failed"
		show_log_tail "$log" 35
	fi
}

host_flowgen() {
	local cc="${CC:-gcc}"
	local log="$WORK_DIR/host-flowgen.log"
	local out="$WORK_DIR/airoha-flowgen"
	if [ ! -f "$FLOWGEN_SRC" ]; then
		record_check M1 "compile airoha-flowgen" SKIP "component tools/airoha-flowgen.c missing at $FLOWGEN_SRC"
		return
	fi
	if ! command -v "$cc" >/dev/null 2>&1; then
		record_check M1 "compile airoha-flowgen" SKIP "C compiler $cc not found (component airoha-flowgen not built)"
		return
	fi
	if run_timeout 120 "$cc" -std=c11 -Wall -Wextra -Werror "$FLOWGEN_SRC" -o "$out" >"$log" 2>&1; then
		record_check M1 "compile airoha-flowgen" PASS "$cc -std=c11 -Wall -Wextra -Werror tools/airoha-flowgen.c"
	else
		record_check M1 "compile airoha-flowgen" FAIL "airoha-flowgen compile failed with -std=c11 -Wall -Wextra -Werror"
		show_log_tail "$log" 30
	fi
}

host_patches() {
	local script="$HOST_PATCHES_DIR/apply-host-patches.sh"
	local log="$WORK_DIR/host-patches.log"
	local args=()
	if [ ! -f "$script" ]; then
		record_check M1 "host patch dry-run" SKIP "component host-patches/apply-host-patches.sh missing at $script"
		return
	fi
	args+=(--check)
	if [ -n "$HOST_PATCH_TARGET" ]; then
		args+=(--target "$HOST_PATCH_TARGET")
	fi
	if run_timeout 180 bash "$script" "${args[@]}" >"$log" 2>&1; then
		record_check M1 "host patch dry-run" PASS "apply-host-patches.sh --check"
	else
		record_check M1 "host patch dry-run" FAIL "apply-host-patches.sh --check failed (pass --host-patch-target or AIROHA_LINUX_TREE if auto-detect failed)"
		show_log_tail "$log" 25
	fi
}

run_host_mode() {
	printf 'Airoha torture self-test: HOST MODE (build/static M1 checks only)\n'
	printf 'Repository: %s\n\n' "$REPO_ROOT"
	host_cleanroom
	host_firmware
	host_rust
	host_c_make_tool "airoha-oamd" "$OAMD_DIR"
	host_c_make_tool "airoha-soc-ctl" "$SOC_CTL_DIR"
	host_flowgen
	host_patches
}

# ---------------------------------------------------------------------------
# Device-mode helpers: JSON access, CPU/dmesg sampling, chip identity.
# ---------------------------------------------------------------------------

fetch_ctl() {
	local label="$1"
	shift
	local out="$WORK_DIR/ctl_${label}.json"
	local err="$WORK_DIR/ctl_${label}.err"
	local rc
	if timeout "$CMD_TIMEOUT_SEC" "$CTL" --json "$@" >"$out" 2>"$err"; then
		rc=0
	else
		rc=$?
	fi
	if [ "$rc" -ne 0 ]; then
		CTL_FAIL_MSG="airoha-soc-ctl --json $* exited $rc: $(head -c 400 "$err" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	if ! jq -e 'type == "object"' "$out" >/dev/null 2>&1; then
		CTL_FAIL_MSG="airoha-soc-ctl --json $*: stdout is not one JSON object: $(head -c 200 "$out" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	CTL_FAIL_MSG=""
	return 0
}

ctl_control_ok() {
	local label="$1"
	shift
	if ! fetch_ctl "$label" "$@"; then
		return 1
	fi
	if jq -e '.ok == true' "$WORK_DIR/ctl_${label}.json" >/dev/null 2>&1; then
		CTL_FAIL_MSG=""
		return 0
	fi
	CTL_FAIL_MSG="control command '$*' returned $(head -c 300 "$WORK_DIR/ctl_${label}.json" 2>/dev/null | tr '\n' ' ')"
	return 1
}

schema_caps() {
	jq -e '
		type == "object" and
		((.chip_family | type) == "number") and
		((.chip_revision | type) == "number") and
		((.hart_count | type) == "number") and
		((.has_ppe2 | type) == "boolean") and
		((.has_fttr_olt | type) == "boolean") and
		((.driver_abi | type) == "number")
	' "$1" >/dev/null 2>&1
}

schema_npu() {
	jq -e '
		type == "object" and
		((.ready_magic | type) == "number") and
		((.harts | type) == "array") and
		all(.harts[];
			(type == "object") and
			((.hart | type) == "number") and
			((.online | type) == "boolean") and
			((.clock_on | type) == "boolean") and
			((.heartbeat | type) == "number") and
			((.role | type) == "number") and
			((.faults | type) == "number") and
			((.app | type) == "string"))
	' "$1" >/dev/null 2>&1
}

schema_ifc() {
	jq -e '
		type == "object" and
		((.counters | type) == "array") and
		((.counters | length) == 64) and
		((.counters | map(.slot) | sort) == [range(0; 64)]) and
		all(.counters[];
			(type == "object") and
			((.slot | type) == "number") and
			((.packets | type) == "number") and
			((.bytes | type) == "number") and
			((.hits | type) == "number"))
	' "$1" >/dev/null 2>&1
}

schema_fe() {
	jq -e '
		type == "object" and
		((.p2_iq_pcnt | type) == "number") and
		((.total_iq_pcnt | type) == "number") and
		((.gdma2_rx_ok | type) == "number") and
		((.gdma2_rx_drop | type) == "number") and
		((.qdma0_free_dscp | type) == "number") and
		((.qdma1_free_dscp | type) == "number")
	' "$1" >/dev/null 2>&1
}

schema_xpon_state() {
	jq -e '
		type == "object" and
		((.mode | type) == "number") and
		((.line_state | type) == "number") and
		((.ploam_state | type) == "number") and
		((.netdev | type) == "string")
	' "$1" >/dev/null 2>&1
}

schema_tconts() {
	jq -e '
		type == "object" and
		((.tconts | type) == "array") and
		all(.tconts[];
			(type == "object") and
			((.tcont | type) == "number") and
			((.gem_or_llid | type) == "number") and
			((.outer_vid | type) == "number") and
			((.valid | type) == "boolean"))
	' "$1" >/dev/null 2>&1
}

schema_ppe() {
	jq -e '
		type == "object" and
		((.ppe1_present | type) == "boolean") and
		((.ppe2_present | type) == "boolean") and
		((.entries | type) == "number") and
		((.sram_entries | type) == "number") and
		((.dram_entries | type) == "number") and
		((.unbind_age | type) == "number")
	' "$1" >/dev/null 2>&1
}

ifc_hits_total() {
	jq -r '[.counters[].hits] | add // 0' "$1"
}

snapshot_cpu() {
	local out="$1"
	grep -E '^cpu([0-3])?[[:space:]]' /proc/stat >"$out" 2>/dev/null || true
	[ -s "$out" ]
}

cpu_compare() {
	local start="$1" end="$2" out="$3"
	awk '
		NR == FNR {
			k = $1
			for (i = 2; i <= 11; i++) s[k, i] = $i
			next
		}
		{
			k = $1
			total = 0
			for (i = 2; i <= 9; i++) { d[k, i] = $i - s[k, i]; total += d[k, i] }
			tot[k] = total
			idle[k] = d[k, 5] + d[k, 6]
			soft[k] = d[k, 8]
		}
		END {
			pct = (tot["cpu"] > 0) ? 100.0 * soft["cpu"] / tot["cpu"] : -1
			printf "TOTAL_TICKS=%d\n", tot["cpu"]
			printf "SOFTIRQ_TICKS=%d\n", soft["cpu"]
			printf "SOFTIRQ_PCT=%.3f\n", pct
			ctot = 0
			cidle = 0
			for (c = 0; c <= 3; c++) {
				k = "cpu" c
				cp = (tot[k] > 0) ? 100.0 * idle[k] / tot[k] : -1
				printf "CPU%d_IDLE_PCT=%.3f\n", c, cp
				if (tot[k] > 0) { ctot += tot[k]; cidle += idle[k] }
			}
			printf "CORE4_IDLE_PCT=%.3f\n", (ctot > 0) ? 100.0 * cidle / ctot : -1
		}
	' "$start" "$end" >"$out"
}

metric_from_file() {
	local file="$1" key="$2"
	awk -v k="$key" -F= '$1 == k { print $2 }' "$file" | tail -n 1
}

detect_chip() {
	local text="" f
	if [ -n "$CHIP" ]; then
		return 0
	fi
	for f in /proc/device-tree/compatible /sys/firmware/devicetree/base/compatible \
		/proc/device-tree/model /sys/firmware/devicetree/base/model; do
		if [ -r "$f" ]; then
			text="$text$(tr '\0' '\n' < "$f" 2>/dev/null || true)"$'\n'
		fi
	done
	if printf '%s' "$text" | grep -Eqi 'an7581|en7581|7581'; then
		CHIP=AN7581
	elif printf '%s' "$text" | grep -Eqi 'an7583|en7583|7583'; then
		CHIP=AN7583
	elif printf '%s' "$text" | grep -Eqi 'an7552|en7552|7552'; then
		CHIP=AN7552
	elif [ -r "$WORK_DIR/ctl_caps.json" ]; then
		# The JSON contract only guarantees a numeric chip_family.  The
		# device-tree text above is authoritative; a family number is used
		# only when it is one of the well-known SoC numbers.
		case "$(jq -r '.chip_family // empty' "$WORK_DIR/ctl_caps.json")" in
		7581) CHIP=AN7581 ;;
		7583) CHIP=AN7583 ;;
		7552) CHIP=AN7552 ;;
		esac
	fi
	[ -n "$CHIP" ]
}

expected_harts() {
	case "$CHIP" in
	AN7581) printf '8' ;;
	AN7583) printf '6' ;;
	AN7552) printf '2' ;;
	*) printf '0' ;;
	esac
}

wait_for_start_at() {
	[ -n "$START_AT" ] || return 0
	local now delay
	now="$(date +%s)"
	delay=$((START_AT - now))
	if [ "$delay" -gt 0 ]; then
		printf 'M4: waiting %s second(s) for START_AT=%s\n' "$delay" "$START_AT"
		sleep "$delay"
	fi
	return 0
}

# Wait until O5, valid T-CONT(s) and (when requested) the original mode are
# visible again.  Bounded by --restore-timeout-sec.
wait_for_recovery() {
	local want_mode="${1:-}"
	local deadline=$((SECONDS + RESTORE_TIMEOUT_SEC))
	local last="no state sample"
	local ls mode valid_count
	while :; do
		if fetch_ctl recovery_state xpon state; then
			ls="$(jq -r '.line_state // -1' "$WORK_DIR/ctl_recovery_state.json")"
			mode="$(jq -r '.mode // -1' "$WORK_DIR/ctl_recovery_state.json")"
			if [ "$ls" = "2" ] && { [ -z "$want_mode" ] || [ "$mode" = "$want_mode" ]; }; then
				if fetch_ctl recovery_tconts xpon tconts; then
					if schema_tconts "$WORK_DIR/ctl_recovery_tconts.json"; then
						valid_count="$(jq -r '[.tconts[] | select(.valid == true)] | length' "$WORK_DIR/ctl_recovery_tconts.json")"
						if [ "$valid_count" -ge 1 ]; then
							RECOVERY_MSG="line_state=2 mode=$mode valid_tconts=$valid_count"
							return 0
						fi
						last="O5/mode ok but valid T-CONT count is 0"
					else
						last="xpon tconts JSON schema invalid during recovery"
					fi
				else
					last="xpon tconts query failed: $CTL_FAIL_MSG"
				fi
			else
				last="line_state=$ls mode=$mode (want line_state=2${want_mode:+ mode=$want_mode})"
			fi
		else
			last="xpon state query failed: $CTL_FAIL_MSG"
		fi
		if [ "$SECONDS" -ge "$deadline" ]; then
			RECOVERY_MSG="$last after ${RESTORE_TIMEOUT_SEC}s"
			return 1
		fi
		sleep 1
	done
}

# Count ESTABLISHED TCP sockets whose remote port is PORT.  This is a local
# kernel observation independent of flowgen's own JSON summary.
sample_established_to_port() {
	local port="$1" hex suffix file c total=0
	hex="$(printf '%04X' "$port")"
	suffix=":$hex"
	for file in /proc/net/tcp /proc/net/tcp6; do
		[ -r "$file" ] || continue
		c="$(awk -v suffix="$suffix" '
			NR > 1 {
				if ($4 == "01" && toupper(substr($3, length($3) - length(suffix) + 1)) == suffix) n++
			}
			END { print n + 0 }
		' "$file")"
		total=$((total + c))
	done
	printf '%s' "$total"
}

# Return the number of messages present now that were not already present in
# the baseline dmesg snapshot.  Timestamp prefixes are stripped so repeated
# messages at different times still count as one new per added occurrence.
dmesg_new_count() {
	local base_matches="$1" now_matches="$2"
	awk -v basef="$base_matches" '
		function norm(s) {
			sub(/^\[[[:space:]]*[0-9.]+\][[:space:]]*/, "", s)
			return s
		}
		BEGIN {
			while ((getline line < basef) > 0) b[norm(line)]++
		}
		{
			s = norm($0)
			f[s]++
		}
		END {
			n = 0
			for (s in f) {
				d = f[s] - b[s]
				if (d > 0) n += d
			}
			print n + 0
		}
	' "$now_matches"
}

scan_dmesg_new() {
	local gate="$1" name="$2" regex="$3"
	local base_m="$WORK_DIR/dmesg.base.matches"
	local now_m="$WORK_DIR/dmesg.now.matches"
	local base_n now_n new_n sample
	grep -Ei -- "$regex" "$WORK_DIR/dmesg.base" >"$base_m" 2>/dev/null || true
	grep -Ei -- "$regex" "$WORK_DIR/dmesg.now" >"$now_m" 2>/dev/null || true
	base_n="$(wc -l < "$base_m" | tr -d '[:space:]')"
	now_n="$(wc -l < "$now_m" | tr -d '[:space:]')"
	new_n="$(dmesg_new_count "$base_m" "$now_m")"
	if [ "$new_n" -eq 0 ]; then
		record_check "$gate" "$name" PASS "new_matches=0 (baseline_matches=$base_n final_matches=$now_n)"
	else
		sample="$(tail -n 1 "$now_m" | head -c 180)"
		record_check "$gate" "$name" FAIL "new_matches=$new_n (baseline_matches=$base_n final_matches=$now_n); last match: $sample"
	fi
}

# ---------------------------------------------------------------------------
# Device mode: M2 and M3 checks.
# ---------------------------------------------------------------------------

iperf_mbps() {
	jq -r '((.end.sum_received.bits_per_second // .end.sum.bits_per_second // .end.sum_sent.bits_per_second // 0) / 1000000)' "$1"
}

run_iperf_bidir() {
	local tag="$1"
	local fwd="$WORK_DIR/${tag}_fwd.json"
	local rev="$WORK_DIR/${tag}_rev.json"
	local ferr="$WORK_DIR/${tag}_fwd.err"
	local rerr="$WORK_DIR/${tag}_rev.err"
	local rc fwd_mbps rev_mbps
	IPERF_FWD_MBPS=""
	IPERF_REV_MBPS=""
	IPERF_FAIL_MSG=""

	if timeout "$((IPERF_SEC + 30))" iperf3 -c "$PEER" -p "$IPERF_PORT" \
		-t "$IPERF_SEC" -P "$IPERF_STREAMS" --json >"$fwd" 2>"$ferr"; then
		rc=0
	else
		rc=$?
	fi
	if [ "$rc" -ne 0 ]; then
		IPERF_FAIL_MSG="forward iperf3 exited $rc: $(head -c 300 "$ferr" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	if ! jq -e 'type == "object" and ((.error // "") == "") and ((((.end.sum_sent.bytes // 0) > 0) or ((.end.sum_received.bytes // 0) > 0)))' "$fwd" >/dev/null 2>&1; then
		IPERF_FAIL_MSG="forward iperf3 JSON invalid or zero bytes: $(head -c 200 "$fwd" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi

	if timeout "$((IPERF_SEC + 30))" iperf3 -c "$PEER" -p "$IPERF_PORT" \
		-t "$IPERF_SEC" -P "$IPERF_STREAMS" -R --json >"$rev" 2>"$rerr"; then
		rc=0
	else
		rc=$?
	fi
	if [ "$rc" -ne 0 ]; then
		IPERF_FAIL_MSG="reverse iperf3 exited $rc: $(head -c 300 "$rerr" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	if ! jq -e 'type == "object" and ((.error // "") == "") and ((((.end.sum_sent.bytes // 0) > 0) or ((.end.sum_received.bytes // 0) > 0)))' "$rev" >/dev/null 2>&1; then
		IPERF_FAIL_MSG="reverse iperf3 JSON invalid or zero bytes: $(head -c 200 "$rev" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi

	fwd_mbps="$(iperf_mbps "$fwd")"
	rev_mbps="$(iperf_mbps "$rev")"
	if ! awk -v a="$fwd_mbps" -v b="$rev_mbps" 'BEGIN { exit !(a > 0 && b > 0) }'; then
		IPERF_FAIL_MSG="iperf3 reported non-positive throughput (forward=$fwd_mbps Mbps reverse=$rev_mbps Mbps)"
		return 1
	fi
	IPERF_FWD_MBPS="$(awk -v x="$fwd_mbps" 'BEGIN { printf "%.2f", x }')"
	IPERF_REV_MBPS="$(awk -v x="$rev_mbps" 'BEGIN { printf "%.2f", x }')"
	return 0
}

m2_npu_checks() {
	local expect online faults magic
	expect="$(expected_harts)"
	if ! fetch_ctl npu_status npu status; then
		record_check M2 "NPU status query" FAIL "$CTL_FAIL_MSG"
		record_check M2 "NPU ready_magic" SKIP "npu status query failed"
		record_check M2 "NPU online harts" SKIP "npu status query failed"
		record_check M2 "NPU hart faults" SKIP "npu status query failed"
		return
	fi
	if ! schema_npu "$WORK_DIR/ctl_npu_status.json"; then
		record_check M2 "NPU status JSON schema" FAIL "npu status does not match docs/COMMON_CONTRACT.md"
		record_check M2 "NPU ready_magic" SKIP "NPU status JSON schema invalid"
		record_check M2 "NPU online harts" SKIP "NPU status JSON schema invalid"
		record_check M2 "NPU hart faults" SKIP "NPU status JSON schema invalid"
		return
	fi
	record_check M2 "NPU status JSON schema" PASS "ready_magic + per-hart records present"
	magic="$(jq -r '.ready_magic' "$WORK_DIR/ctl_npu_status.json")"
	if [ "$magic" = "1329733717" ]; then
		record_check M2 "NPU ready_magic" PASS "0x4F4E5055 ($magic)"
	else
		record_check M2 "NPU ready_magic" FAIL "got $magic, expected 1329733717 (0x4F4E5055)"
	fi
	online="$(jq -r '[.harts[] | select(.online == true)] | length' "$WORK_DIR/ctl_npu_status.json")"
	if [ "$online" -ge "$expect" ]; then
		record_check M2 "NPU online harts" PASS "$online online >= $expect expected for $CHIP"
	else
		record_check M2 "NPU online harts" FAIL "$online online < $expect expected for $CHIP"
	fi
	faults="$(jq -r '[.harts[].faults] | add // 0' "$WORK_DIR/ctl_npu_status.json")"
	if [ "$faults" -eq 0 ]; then
		record_check M2 "NPU hart faults" PASS "total faults=0"
	else
		record_check M2 "NPU hart faults" FAIL "total faults=$faults"
	fi
}

m2_ifc_fe_checks() {
	local hits bytes f0 f1
	if ! fetch_ctl ifc_m2 ifc counters; then
		record_check M2 "IFC counters query" FAIL "$CTL_FAIL_MSG"
	else
		if schema_ifc "$WORK_DIR/ctl_ifc_m2.json"; then
			hits="$(ifc_hits_total "$WORK_DIR/ctl_ifc_m2.json")"
			bytes="$(jq -r '[.counters[].bytes] | add // 0' "$WORK_DIR/ctl_ifc_m2.json")"
			record_check M2 "IFC VIP/counter state" PASS "64 slots (0..63, VIP cage slots 0..7) present; total hits=$hits bytes=$bytes"
		else
			record_check M2 "IFC VIP/counter state" FAIL "ifc counters JSON is not the 64-slot schema"
		fi
	fi

	if ! fetch_ctl fe_m2 fe status; then
		record_check M2 "FE/QDMA free descriptor query" FAIL "$CTL_FAIL_MSG"
		return
	fi
	if ! schema_fe "$WORK_DIR/ctl_fe_m2.json"; then
		record_check M2 "FE/QDMA free descriptors" FAIL "fe status JSON schema invalid"
		return
	fi
	f0="$(jq -r '.qdma0_free_dscp' "$WORK_DIR/ctl_fe_m2.json")"
	f1="$(jq -r '.qdma1_free_dscp' "$WORK_DIR/ctl_fe_m2.json")"
	if awk -v a="$f0" -v b="$f1" 'BEGIN { exit !(a > 0 && b > 0) }'; then
		record_check M2 "FE/QDMA free descriptors" PASS "qdma0_free_dscp=$f0 qdma1_free_dscp=$f1"
	else
		record_check M2 "FE/QDMA free descriptors" FAIL "qdma0_free_dscp=$f0 qdma1_free_dscp=$f1 (both must be > 0)"
	fi
}

m2_traffic_check() {
	local before_ok=0 after_ok=0 iperf_ok=0 rc
	local before="$WORK_DIR/m2_cpu.before"
	local after="$WORK_DIR/m2_cpu.after"
	local report="$WORK_DIR/m2_cpu.report"
	local soft ticks total core_idle
	if [ -z "$PEER" ]; then
		record_check M2 "iperf3 TCP bidirectional" SKIP "peer not provided (--peer); no traffic generated"
		record_check M2 "CPU softirq < 3% during traffic" SKIP "peer not provided; no traffic window"
		return
	fi

	if snapshot_cpu "$before"; then
		before_ok=1
	else
		record_check M2 "CPU softirq sampling" FAIL "could not read /proc/stat cpu lines before traffic"
	fi

	if run_iperf_bidir m2; then
		iperf_ok=1
		if [ "$MIN_MBPS" -gt 0 ]; then
			if awk -v a="$IPERF_FWD_MBPS" -v b="$IPERF_REV_MBPS" -v m="$MIN_MBPS" 'BEGIN { exit !(a >= m && b >= m) }'; then
				record_check M2 "iperf3 TCP bidirectional" PASS "forward=${IPERF_FWD_MBPS}Mbps reverse=${IPERF_REV_MBPS}Mbps (floor ${MIN_MBPS}Mbps, -P $IPERF_STREAMS, ${IPERF_SEC}s each)"
			else
				record_check M2 "iperf3 TCP bidirectional" FAIL "forward=${IPERF_FWD_MBPS}Mbps reverse=${IPERF_REV_MBPS}Mbps below floor ${MIN_MBPS}Mbps"
			fi
		else
			record_check M2 "iperf3 TCP bidirectional" PASS "forward=${IPERF_FWD_MBPS}Mbps reverse=${IPERF_REV_MBPS}Mbps (-P $IPERF_STREAMS, ${IPERF_SEC}s each); no line-rate floor asserted (--min-mbps=0)"
		fi
	else
		record_check M2 "iperf3 TCP bidirectional" FAIL "$IPERF_FAIL_MSG"
	fi

	if snapshot_cpu "$after"; then
		after_ok=1
	else
		record_check M2 "CPU softirq sampling" FAIL "could not read /proc/stat cpu lines after traffic"
	fi
	if [ "$iperf_ok" != 1 ]; then
		record_check M2 "CPU softirq < 3% during traffic" SKIP "iperf3 did not complete"
		return
	fi
	if [ "$before_ok" != 1 ] || [ "$after_ok" != 1 ]; then
		record_check M2 "CPU softirq < 3% during traffic" SKIP "CPU sample window unavailable"
		return
	fi
	cpu_compare "$before" "$after" "$report"
	soft="$(metric_from_file "$report" SOFTIRQ_PCT)"
	ticks="$(metric_from_file "$report" SOFTIRQ_TICKS)"
	total="$(metric_from_file "$report" TOTAL_TICKS)"
	core_idle="$(metric_from_file "$report" CORE4_IDLE_PCT)"
	if awk -v p="$soft" 'BEGIN { exit !(p >= 0) }' && awk -v p="$soft" 'BEGIN { exit !(p < 3.0) }'; then
		record_check M2 "CPU softirq < 3% during traffic" PASS "softirq=${soft}% (ticks=$ticks/$total, target <3%); core4_idle=${core_idle}%"
	else
		record_check M2 "CPU softirq < 3% during traffic" FAIL "softirq=${soft}% (ticks=$ticks/$total, target <3%); core4_idle=${core_idle}%"
	fi
}

run_m2_checks() {
	m2_npu_checks
	m2_ifc_fe_checks
	m2_traffic_check
}

m3_initial_checks() {
	local line netdev valid_total ppe_entries
	if ! fetch_ctl xpon_state xpon state; then
		record_check M3 "xPON state query" FAIL "$CTL_FAIL_MSG"
		record_check M3 "xPON line state O5" SKIP "xPON state query failed"
		record_check M3 "PON netdev present" SKIP "xPON state query failed"
	else
		if ! schema_xpon_state "$WORK_DIR/ctl_xpon_state.json"; then
			record_check M3 "xPON state JSON schema" FAIL "xpon state does not match docs/COMMON_CONTRACT.md"
			record_check M3 "xPON line state O5" SKIP "xpon state JSON schema invalid"
			record_check M3 "PON netdev present" SKIP "xpon state JSON schema invalid"
		else
			record_check M3 "xPON state JSON schema" PASS "mode/line_state/ploam_state/netdev present"
			line="$(jq -r '.line_state' "$WORK_DIR/ctl_xpon_state.json")"
			if [ "$line" = "2" ]; then
				record_check M3 "xPON line state O5" PASS "line_state=2"
			else
				record_check M3 "xPON line state O5" FAIL "line_state=$line (want 2/O5)"
			fi
			netdev="$(jq -r '.netdev' "$WORK_DIR/ctl_xpon_state.json")"
			if [ -n "$netdev" ] && ip link show dev "$netdev" >/dev/null 2>&1; then
				record_check M3 "PON netdev present" PASS "netdev=$netdev"
			else
				record_check M3 "PON netdev present" FAIL "netdev '$netdev' not found via ip link"
			fi
		fi
	fi

	if ! fetch_ctl xpon_tconts xpon tconts; then
		record_check M3 "T-CONT records" FAIL "$CTL_FAIL_MSG"
	elif ! schema_tconts "$WORK_DIR/ctl_xpon_tconts.json"; then
		record_check M3 "T-CONT records" FAIL "xpon tconts JSON schema invalid"
	else
		valid_total="$(jq -r '[.tconts[] | select(.valid == true)] | length' "$WORK_DIR/ctl_xpon_tconts.json")"
		if [ "$valid_total" -ge 1 ]; then
			record_check M3 "T-CONT records" PASS "$valid_total valid T-CONT record(s)"
		else
			record_check M3 "T-CONT records" FAIL "no valid T-CONT records"
		fi
	fi

	if ! fetch_ctl ppe_m3_initial ppe overview; then
		record_check M3 "PPE overview" FAIL "$CTL_FAIL_MSG"
	elif ! schema_ppe "$WORK_DIR/ctl_ppe_m3_initial.json"; then
		record_check M3 "PPE overview" FAIL "ppe overview JSON schema invalid"
	else
		ppe_entries="$(jq -r '.entries' "$WORK_DIR/ctl_ppe_m3_initial.json")"
		record_check M3 "PPE overview" PASS "entries=$ppe_entries ppe1=$(jq -r '.ppe1_present' "$WORK_DIR/ctl_ppe_m3_initial.json") ppe2=$(jq -r '.ppe2_present' "$WORK_DIR/ctl_ppe_m3_initial.json")"
	fi
}

m3_traffic_check() {
	local before_ok=0 iperf_ok=0 after_ok=0
	local before_cpu="$WORK_DIR/m3_cpu.before"
	local after_cpu="$WORK_DIR/m3_cpu.after"
	local cpu_report="$WORK_DIR/m3_cpu.report"
	local ppe_before="$WORK_DIR/ctl_ppe_m3_before.json"
	local ifc_before="$WORK_DIR/ctl_ifc_m3_before.json"
	local ppe_after="$WORK_DIR/ctl_ppe_m3_after.json"
	local ifc_after="$WORK_DIR/ctl_ifc_m3_after.json"
	local ppe_b ppe_a hits_b hits_a core idle0 idle1 idle2 idle3

	if [ -z "$PEER" ]; then
		record_check M3 "LAN<->PON iperf3 traffic" SKIP "peer not provided (--peer); no traffic generated"
		record_check M3 "PPE entries/hits advance under traffic" SKIP "peer not provided; no traffic generated"
		record_check M3 "4-core idle >= 96% under traffic" SKIP "peer not provided; no traffic generated"
		return
	fi

	if ! fetch_ctl ppe_m3_before ppe overview; then
		record_check M3 "PPE baseline before traffic" FAIL "$CTL_FAIL_MSG"
	elif ! schema_ppe "$ppe_before"; then
		record_check M3 "PPE baseline before traffic" FAIL "ppe overview JSON schema invalid"
	elif ! fetch_ctl ifc_m3_before ifc counters; then
		record_check M3 "IFC baseline before traffic" FAIL "$CTL_FAIL_MSG"
	elif ! schema_ifc "$ifc_before"; then
		record_check M3 "IFC baseline before traffic" FAIL "ifc counters JSON schema invalid"
	elif ! snapshot_cpu "$before_cpu"; then
		record_check M3 "CPU sample before traffic" FAIL "could not read /proc/stat cpu lines"
	else
		before_ok=1
	fi

	if run_iperf_bidir m3; then
		iperf_ok=1
		record_check M3 "LAN<->PON iperf3 traffic" PASS "bidirectional TCP forward=${IPERF_FWD_MBPS}Mbps reverse=${IPERF_REV_MBPS}Mbps (-P $IPERF_STREAMS, ${IPERF_SEC}s each)"
	else
		record_check M3 "LAN<->PON iperf3 traffic" FAIL "$IPERF_FAIL_MSG"
	fi

	if ! snapshot_cpu "$after_cpu"; then
		record_check M3 "CPU sample after traffic" FAIL "could not read /proc/stat cpu lines"
	else
		after_ok=1
	fi

	if [ "$iperf_ok" != 1 ]; then
		record_check M3 "PPE entries/hits advance under traffic" SKIP "iperf3 did not complete"
		record_check M3 "4-core idle >= 96% under traffic" SKIP "iperf3 did not complete"
		return
	fi

	if [ "$before_ok" = 1 ]; then
		if fetch_ctl ppe_m3_after ppe overview && schema_ppe "$ppe_after" && \
		   fetch_ctl ifc_m3_after ifc counters && schema_ifc "$ifc_after"; then
			ppe_b="$(jq -r '.entries' "$ppe_before")"
			ppe_a="$(jq -r '.entries' "$ppe_after")"
			hits_b="$(ifc_hits_total "$ifc_before")"
			hits_a="$(ifc_hits_total "$ifc_after")"
			if awk -v b="$ppe_b" -v a="$ppe_a" -v hb="$hits_b" -v ha="$hits_a" \
				'BEGIN { exit !((a > b) || (ha > hb)) }'; then
				record_check M3 "PPE entries/hits advance under traffic" PASS "ppe_entries ${ppe_b}->${ppe_a}; ifc_hits ${hits_b}->${hits_a}"
			else
				record_check M3 "PPE entries/hits advance under traffic" FAIL "ppe_entries ${ppe_b}->${ppe_a}; ifc_hits ${hits_b}->${hits_a} (no advance)"
			fi
		else
			record_check M3 "PPE entries/hits advance under traffic" FAIL "could not read post-traffic PPE/IFC JSON: $CTL_FAIL_MSG"
		fi
	else
		record_check M3 "PPE entries/hits advance under traffic" SKIP "pre-traffic baselines unavailable"
	fi

	if [ "$before_ok" = 1 ] && [ "$after_ok" = 1 ]; then
		cpu_compare "$before_cpu" "$after_cpu" "$cpu_report"
		core="$(metric_from_file "$cpu_report" CORE4_IDLE_PCT)"
		idle0="$(metric_from_file "$cpu_report" CPU0_IDLE_PCT)"
		idle1="$(metric_from_file "$cpu_report" CPU1_IDLE_PCT)"
		idle2="$(metric_from_file "$cpu_report" CPU2_IDLE_PCT)"
		idle3="$(metric_from_file "$cpu_report" CPU3_IDLE_PCT)"
		if awk -v p="$core" 'BEGIN { exit !(p >= 96.0) }'; then
			record_check M3 "4-core idle >= 96% under traffic" PASS "cpu0..3 idle=${idle0}/${idle1}/${idle2}/${idle3}% aggregate=${core}%"
		else
			record_check M3 "4-core idle >= 96% under traffic" FAIL "cpu0..3 idle=${idle0}/${idle1}/${idle2}/${idle3}% aggregate=${core}% (target >=96%)"
		fi
	else
		record_check M3 "4-core idle >= 96% under traffic" SKIP "CPU sample window unavailable"
	fi
}

run_m3_checks() {
	m3_initial_checks
	m3_traffic_check
}

# ---------------------------------------------------------------------------
# Device mode: M4 sustained-load, churn and microburst checks.
# ---------------------------------------------------------------------------

pt_alive() {
	[ -n "${PT_PID:-}" ] && kill -0 "$PT_PID" 2>/dev/null
}

launch_pt_flood() {
	PT_ATTEMPTED=1
	M4_TRAFFIC_ATTEMPTED=1
	PT_OVERLAP=1
	PT_EST_SAMPLE=0
	PT_ERRORS="0"
	PT_OK=0
	PT_ELAPSED_SEC="0"
	PT_START_UPTIME="$(monotonic_now)"
	if [ "$HAVE_FLOWGEN" = 1 ]; then
		PT_TOOL=flowgen
		"$FLOWGEN_BIN" --host "$PEER" --port "$PT_PORT" --tcp --flows "$FLOWS" \
			--seconds "$DURATION_SEC" --json \
			>"$WORK_DIR/pt.out" 2>"$WORK_DIR/pt.err" &
	else
		PT_TOOL=iperf3
		iperf3 -c "$PEER" -p "$PT_PORT" -t "$DURATION_SEC" \
			-P "$IPERF_PT_STREAMS" --json \
			>"$WORK_DIR/pt.out" 2>"$WORK_DIR/pt.err" &
	fi
	PT_PID=$!
	BG_PIDS="$BG_PIDS $PT_PID"
}

wait_pt_flood() {
	local rc=0
	if [ -n "$PT_PID" ]; then
		if wait "$PT_PID"; then
			rc=0
		else
			rc=$?
		fi
		PT_PID=""
		BG_PIDS=""
	fi
	PT_RC="$rc"
	PT_END_UPTIME="$(monotonic_now)"
	if [ -n "$PT_START_UPTIME" ] && [ -n "$PT_END_UPTIME" ]; then
		PT_ELAPSED_SEC="$(elapsed_between "$PT_START_UPTIME" "$PT_END_UPTIME")"
	fi
}

stop_pt_flood() {
	local rc=0
	if [ -n "$PT_PID" ]; then
		kill -TERM "$PT_PID" 2>/dev/null || true
		if wait "$PT_PID"; then
			rc=0
		else
			rc=$?
		fi
		PT_PID=""
		BG_PIDS=""
	fi
	PT_RC="$rc"
	PT_END_UPTIME="$(monotonic_now)"
	if [ -n "$PT_START_UPTIME" ] && [ -n "$PT_END_UPTIME" ]; then
		PT_ELAPSED_SEC="$(elapsed_between "$PT_START_UPTIME" "$PT_END_UPTIME")"
	fi
}

parse_pt_result() {
	local rc="${PT_RC:-1}"
	local out="$WORK_DIR/pt.out" err="$WORK_DIR/pt.err"
	PT_OK=0
	PT_ERR_MSG=""
	PT_ERRORS="0"
	PT_BYTES="0"
	PT_SENDS="0"
	if [ -z "$PT_RC" ]; then
		PT_ERR_MSG="PT flood status unknown"
		return 1
	fi
	if [ "$rc" -ne 0 ]; then
		PT_ERR_MSG="PT flood client exited $rc: $(head -c 350 "$err" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	if ! awk -v e="$PT_ELAPSED_SEC" -v d="$DURATION_SEC" 'BEGIN { exit !(e >= d - 1.0) }'; then
		PT_ERR_MSG="PT flood client ran ${PT_ELAPSED_SEC}s but requested ${DURATION_SEC}s (early exit)"
		return 1
	fi
	if [ "$PT_TOOL" = flowgen ]; then
		if ! jq -e --argjson flows "$FLOWS" --argjson sec "$DURATION_SEC" '
			type == "object" and
			(.role // "") == "client" and
			(.protocol // "") == "tcp" and
			.flows == $flows and
			.seconds == $sec and
			(.bytes // 0) > 0 and
			(.send_calls // 0) > 0
		' "$out" >/dev/null 2>&1; then
			PT_ERR_MSG="PT flowgen JSON invalid or zero traffic: $(head -c 250 "$out" 2>/dev/null | tr '\n' ' ')"
			return 1
		fi
		PT_BYTES="$(jq -r '.bytes // 0' "$out")"
		PT_SENDS="$(jq -r '.send_calls // 0' "$out")"
		PT_ERRORS="$(jq -r '.errors // 0' "$out")"
		PT_OK=1
		return 0
	fi
	if ! jq -e '
		type == "object" and
		((.error // "") == "") and
		((((.end.sum_sent.bytes // 0) > 0) or ((.end.sum_received.bytes // 0) > 0)))
	' "$out" >/dev/null 2>&1; then
		PT_ERR_MSG="PT iperf3 fallback JSON invalid or zero bytes: $(head -c 250 "$out" 2>/dev/null | tr '\n' ' ')"
		return 1
	fi
	PT_BYTES="$(jq -r '(.end.sum_sent.bytes // .end.sum_received.bytes // 0)' "$out")"
	PT_SENDS="$(jq -r '(.end.sum_sent.packets // 0)' "$out")"
	PT_OK=1
	return 0
}

run_optical_churn() {
	local total="$OPTICAL_CYCLES" i=1
	OPTICAL_DONE=0
	OPTICAL_OK=0
	OPTICAL_ERR_MSG=""
	if [ -n "$FIBER_FAULT_CMD" ]; then
		OPTICAL_PHYSICAL=1
	else
		OPTICAL_PHYSICAL=0
	fi
	if [ "$total" -lt 1 ]; then
		OPTICAL_ERR_MSG="optical cycle count is zero"
		return 1
	fi

	while [ "$i" -le "$total" ]; do
		if ! pt_alive; then
			PT_OVERLAP=0
			OPTICAL_ERR_MSG="PT flood ended before optical cycle $i/$total"
			return 1
		fi
		printf 'M4: optical cycle %d/%d (%s)\n' "$i" "$total" \
			"$([ "$OPTICAL_PHYSICAL" = 1 ] && printf 'physical hook' || printf 'tx-disable simulation')"
		if [ "$OPTICAL_PHYSICAL" = 1 ]; then
			PHYSICAL_UNPLUGGED=1
			if ! timeout "$CMD_TIMEOUT_SEC" sh -c "$FIBER_FAULT_CMD \"\$1\"" \
				airoha-selftest-fiber unplug >"$WORK_DIR/fiber_hook.log" 2>&1; then
				OPTICAL_ERR_MSG="fiber hook unplug failed in cycle $i: $(head -c 200 "$WORK_DIR/fiber_hook.log" 2>/dev/null | tr '\n' ' ')"
				return 1
			fi
			sleep "$FAULT_HOLD_SEC"
			if ! timeout "$CMD_TIMEOUT_SEC" sh -c "$FIBER_FAULT_CMD \"\$1\"" \
				airoha-selftest-fiber plug >"$WORK_DIR/fiber_hook.log" 2>&1; then
				OPTICAL_ERR_MSG="fiber hook plug failed in cycle $i: $(head -c 200 "$WORK_DIR/fiber_hook.log" 2>/dev/null | tr '\n' ' ')"
				return 1
			fi
			PHYSICAL_UNPLUGGED=0
		else
			RESTORE_NEEDED=1
			if ! ctl_control_ok "optical_txoff_$i" xpon set-tx-disable 1; then
				OPTICAL_ERR_MSG="cycle $i tx-disable 1 failed: $CTL_FAIL_MSG"
				return 1
			fi
			sleep "$FAULT_HOLD_SEC"
			if ! ctl_control_ok "optical_txon_$i" xpon set-tx-disable 0; then
				OPTICAL_ERR_MSG="cycle $i tx-disable 0 failed: $CTL_FAIL_MSG"
				return 1
			fi
		fi
		if ! wait_for_recovery; then
			OPTICAL_ERR_MSG="cycle $i recovery failed: $RECOVERY_MSG"
			return 1
		fi
		OPTICAL_DONE=$((OPTICAL_DONE + 1))
		printf 'M4: optical cycle %d/%d recovered (%s)\n' "$i" "$total" "$RECOVERY_MSG"
		i=$((i + 1))
	done

	OPTICAL_OK=1
	RESTORE_NEEDED=0
	return 0
}

run_reconfig_churn() {
	local base alt i=1 failed=0
	RECONFIG_DONE=0
	RECONFIG_OK=0
	RECONFIG_ERR_MSG=""
	ORIG_MODE=""
	if ! fetch_ctl xpon_initial xpon state; then
		RECONFIG_ERR_MSG="initial xpon state query failed: $CTL_FAIL_MSG"
		return 1
	fi
	if ! schema_xpon_state "$WORK_DIR/ctl_xpon_initial.json"; then
		RECONFIG_ERR_MSG="initial xpon state JSON schema invalid"
		return 1
	fi
	base="$(jq -r '.mode // empty' "$WORK_DIR/ctl_xpon_initial.json")"
	case "$base" in
	0|1|2|3|4|5|6) ;;
	*)
		RECONFIG_ERR_MSG="original xPON mode '$base' is outside 0..6"
		return 1
		;;
	esac
	ORIG_MODE="$base"
	alt=$(((base + 1) % 7))
	RESTORE_NEEDED=1

	while [ "$i" -le "$CYCLES" ]; do
		if ! pt_alive; then
			PT_OVERLAP=0
			RECONFIG_ERR_MSG="PT flood ended before reconfiguration cycle $i/$CYCLES"
			failed=1
			break
		fi
		if ! ctl_control_ok "rc_mode_alt_$i" xpon set-mode "$alt"; then
			RECONFIG_ERR_MSG="cycle $i set-mode $alt failed: $CTL_FAIL_MSG"
			failed=1
			break
		fi
		if ! ctl_control_ok "rc_txoff_$i" xpon set-tx-disable 1; then
			RECONFIG_ERR_MSG="cycle $i tx-disable 1 failed: $CTL_FAIL_MSG"
			failed=1
			break
		fi
		sleep "$RECONFIG_HOLD_SEC"
		if ! ctl_control_ok "rc_txon_$i" xpon set-tx-disable 0; then
			RECONFIG_ERR_MSG="cycle $i tx-disable 0 failed: $CTL_FAIL_MSG"
			failed=1
			break
		fi
		if ! ctl_control_ok "rc_mode_base_$i" xpon set-mode "$base"; then
			RECONFIG_ERR_MSG="cycle $i set-mode $base failed: $CTL_FAIL_MSG"
			failed=1
			break
		fi
		if ! wait_for_recovery "$base"; then
			RECONFIG_ERR_MSG="cycle $i recovery failed: $RECOVERY_MSG"
			failed=1
			break
		fi
		RECONFIG_DONE=$((RECONFIG_DONE + 1))
		printf 'M4: reconfig cycle %d/%d ok (mode %s -> %s -> %s, O5 + T-CONT)\n' \
			"$i" "$CYCLES" "$base" "$alt" "$base"
		i=$((i + 1))
	done

	if [ "$failed" = 0 ] && [ "$RECONFIG_DONE" -eq "$CYCLES" ]; then
		RECONFIG_OK=1
		RESTORE_NEEDED=0
		return 0
	fi

	# Best-effort immediate recovery before the microburst phase.
	ctl_control_ok rc_restore_tx xpon set-tx-disable 0 >/dev/null 2>&1 || true
	ctl_control_ok rc_restore_mode xpon set-mode "$base" >/dev/null 2>&1 || true
	if wait_for_recovery "$base"; then
		RESTORE_NEEDED=0
		RECONFIG_ERR_MSG="$RECONFIG_ERR_MSG; restored original mode/O5 after failure"
	else
		RECONFIG_ERR_MSG="$RECONFIG_ERR_MSG; restore after failure failed: $RECOVERY_MSG"
	fi
	return 1
}

run_microburst() {
	local out="$WORK_DIR/burst.out" err="$WORK_DIR/burst.err"
	local rc bytes sends errs mbps
	BURST_ATTEMPTED=0
	BURST_OK=0
	BURST_TOOL=""
	BURST_ERRORS="0"

	if ! fetch_ctl pre_burst_state xpon state; then
		record_check M4 "microburst precondition" FAIL "xpon state query failed: $CTL_FAIL_MSG"
		record_check M4 "microburst flow-count part" SKIP "microburst did not run"
		return
	fi
	if ! schema_xpon_state "$WORK_DIR/ctl_pre_burst_state.json"; then
		record_check M4 "microburst precondition" FAIL "xpon state JSON schema invalid"
		record_check M4 "microburst flow-count part" SKIP "microburst did not run"
		return
	fi
	if [ "$(jq -r '.line_state' "$WORK_DIR/ctl_pre_burst_state.json")" != "2" ]; then
		record_check M4 "microburst precondition" FAIL "PON line_state=$(jq -r '.line_state' "$WORK_DIR/ctl_pre_burst_state.json"), want O5 before microburst"
		record_check M4 "microburst flow-count part" SKIP "microburst did not run"
		return
	fi

	BURST_ATTEMPTED=1
	M4_TRAFFIC_ATTEMPTED=1
	BURST_ELAPSED_SEC="0"
	BURST_START_UPTIME="$(monotonic_now)"
	if [ "$HAVE_FLOWGEN" = 1 ]; then
		BURST_TOOL=flowgen
		if "$FLOWGEN_BIN" --host "$PEER" --port "$BURST_PORT" --udp \
			--flows "$FLOWS" --seconds "$BURST_SEC" --json \
			>"$out" 2>"$err"; then
			rc=0
		else
			rc=$?
		fi
	else
		BURST_TOOL=iperf3
		if iperf3 -c "$PEER" -p "$BURST_PORT" -u -b 0 -t "$BURST_SEC" \
			-P "$IPERF_BURST_STREAMS" --json \
			>"$out" 2>"$err"; then
			rc=0
		else
			rc=$?
		fi
	fi
	BURST_END_UPTIME="$(monotonic_now)"
	if [ -n "$BURST_START_UPTIME" ] && [ -n "$BURST_END_UPTIME" ]; then
		BURST_ELAPSED_SEC="$(elapsed_between "$BURST_START_UPTIME" "$BURST_END_UPTIME")"
	fi

	if [ "$rc" -ne 0 ]; then
		record_check M4 "10G->1G/2.5G microburst UDP run" FAIL "tool=$BURST_TOOL exited $rc: $(head -c 320 "$err" 2>/dev/null | tr '\n' ' ')"
		if [ "$BURST_TOOL" = iperf3 ]; then
			record_check M4 "microburst flow-count part" SKIP "airoha-flowgen not installed or --no-flowgen; iperf3 -u fallback has no per-flow count"
		else
			record_check M4 "microburst flow-count part" SKIP "microburst run failed"
		fi
		return
	fi
	if ! awk -v e="$BURST_ELAPSED_SEC" -v d="$BURST_SEC" 'BEGIN { exit !(e >= d - 1.0) }'; then
		record_check M4 "10G->1G/2.5G microburst UDP run" FAIL "tool=$BURST_TOOL ran ${BURST_ELAPSED_SEC}s but requested ${BURST_SEC}s (early exit)"
		record_check M4 "microburst flow-count part" SKIP "microburst ended early"
		return
	fi

	if [ "$BURST_TOOL" = flowgen ]; then
		if ! jq -e --argjson flows "$FLOWS" --argjson sec "$BURST_SEC" '
			type == "object" and
			(.role // "") == "client" and
			(.protocol // "") == "udp" and
			.flows == $flows and
			.seconds == $sec and
			(.bytes // 0) > 0 and
			(.send_calls // 0) > 0
		' "$out" >/dev/null 2>&1; then
			record_check M4 "10G->1G/2.5G microburst UDP run" FAIL "flowgen UDP JSON invalid or zero traffic: $(head -c 220 "$out" 2>/dev/null | tr '\n' ' ')"
			record_check M4 "microburst flow-count part" SKIP "microburst run failed"
			return
		fi
		bytes="$(jq -r '.bytes // 0' "$out")"
		sends="$(jq -r '.send_calls // 0' "$out")"
		errs="$(jq -r '.errors // 0' "$out")"
		BURST_ERRORS="$errs"
		BURST_OK=1
		record_check M4 "10G->1G/2.5G microburst UDP run" PASS "tool=flowgen udp flows=$FLOWS requested_seconds=$BURST_SEC actual_elapsed=${BURST_ELAPSED_SEC}s bytes=$bytes send_calls=$sends socket_errors=$errs port=$BURST_PORT"
		record_check M4 "microburst flow-count part" PASS "airoha-flowgen UDP configured --flows $FLOWS (not independently sampled)"
	else
		if ! jq -e '
			type == "object" and
			((.error // "") == "") and
			((((.end.sum.bytes // 0) > 0) or ((.end.sum_sent.bytes // 0) > 0) or ((.end.sum_received.bytes // 0) > 0)))
		' "$out" >/dev/null 2>&1; then
			record_check M4 "10G->1G/2.5G microburst UDP run" FAIL "iperf3 UDP JSON invalid or zero bytes: $(head -c 220 "$out" 2>/dev/null | tr '\n' ' ')"
			record_check M4 "microburst flow-count part" SKIP "microburst run failed; airoha-flowgen is not installed"
			return
		fi
		bytes="$(jq -r '(.end.sum.bytes // .end.sum_sent.bytes // .end.sum_received.bytes // 0)' "$out")"
		mbps="$(jq -r '((.end.sum.bits_per_second // .end.sum_sent.bits_per_second // .end.sum_received.bits_per_second // 0) / 1000000)' "$out")"
		BURST_OK=1
		record_check M4 "10G->1G/2.5G microburst UDP run" PASS "tool=iperf3 fallback -u -b 0 -P $IPERF_BURST_STREAMS requested_seconds=$BURST_SEC actual_elapsed=${BURST_ELAPSED_SEC}s bytes=$bytes throughput=${mbps}Mbps port=$BURST_PORT"
		record_check M4 "microburst flow-count part" SKIP "airoha-flowgen not installed or --no-flowgen; iperf3 -u fallback has no per-flow count"
	fi
}

final_qdma_recovery() {
	local b0 b1 a0 a1
	if [ "$M4_TRAFFIC_ATTEMPTED" != 1 ]; then
		record_check M4 "QDMA free descriptor recovery" SKIP "no M4 traffic was executed"
		return
	fi
	if [ "$M4_BASELINE_OK" != 1 ]; then
		record_check M4 "QDMA free descriptor recovery" SKIP "pre-M4 descriptor baseline unavailable"
		return
	fi
	sleep "$SETTLE_SEC"
	if ! fetch_ctl fe_m4_after fe status; then
		record_check M4 "QDMA free descriptor recovery" FAIL "$CTL_FAIL_MSG"
		return
	fi
	if ! schema_fe "$WORK_DIR/ctl_fe_m4_after.json"; then
		record_check M4 "QDMA free descriptor recovery" FAIL "post-M4 fe status JSON schema invalid"
		return
	fi
	b0="$(jq -r '.qdma0_free_dscp' "$WORK_DIR/ctl_fe_m4_before.json")"
	b1="$(jq -r '.qdma1_free_dscp' "$WORK_DIR/ctl_fe_m4_before.json")"
	a0="$(jq -r '.qdma0_free_dscp' "$WORK_DIR/ctl_fe_m4_after.json")"
	a1="$(jq -r '.qdma1_free_dscp' "$WORK_DIR/ctl_fe_m4_after.json")"
	if awk -v b0="$b0" -v b1="$b1" -v a0="$a0" -v a1="$a1" 'BEGIN { exit !(a0 >= b0 && a1 >= b1) }'; then
		record_check M4 "QDMA free descriptor recovery" PASS "qdma0 ${b0}->${a0}, qdma1 ${b1}->${a1} after ${SETTLE_SEC}s settle (no loss)"
	else
		record_check M4 "QDMA free descriptor recovery" FAIL "qdma0 ${b0}->${a0}, qdma1 ${b1}->${a1} after ${SETTLE_SEC}s settle (descriptor count did not recover to baseline)"
	fi
}

run_m4_checks() {
	local ifc_before_ok=0 pt_aborted=0 pt_started=1
	local warm attempts i c hits_b hits_a
	PT_ATTEMPTED=0
	PT_OK=0
	PT_OVERLAP=1
	PT_ERRORS="0"
	PT_EST_SAMPLE=0
	OPTICAL_DONE=0
	OPTICAL_OK=0
	OPTICAL_PHYSICAL=$([ -n "$FIBER_FAULT_CMD" ] && printf 1 || printf 0)
	OPTICAL_ERR_MSG=""
	RECONFIG_DONE=0
	RECONFIG_OK=0
	RECONFIG_ERR_MSG=""
	BURST_ATTEMPTED=0
	BURST_OK=0
	BURST_TOOL=""
	BURST_ERRORS="0"
	M4_BASELINE_OK=0
	M4_TRAFFIC_ATTEMPTED=0
	PT_START_UPTIME=""
	PT_END_UPTIME=""
	PT_ELAPSED_SEC="0"
	BURST_START_UPTIME=""
	BURST_END_UPTIME=""
	BURST_ELAPSED_SEC="0"

	if [ -z "$PEER" ]; then
		record_check M4 "PT flood" SKIP "peer not provided (--peer); no M4 load tests executed"
		record_check M4 "optical/T-CONT churn" SKIP "peer not provided; churn requires active load"
		record_check M4 "rate-mode/T-CONT reconfig" SKIP "peer not provided; reconfig requires active load"
		record_check M4 "10G->1G/2.5G microburst UDP run" SKIP "peer not provided"
		record_check M4 "microburst flow-count part" SKIP "peer not provided"
		record_check M4 "QDMA free descriptor recovery" SKIP "no M4 traffic executed"
		return
	fi

	if fetch_ctl fe_m4_before fe status; then
		if schema_fe "$WORK_DIR/ctl_fe_m4_before.json"; then
			M4_BASELINE_OK=1
			record_check M4 "QDMA free descriptor baseline" PASS "qdma0=$(jq -r '.qdma0_free_dscp' "$WORK_DIR/ctl_fe_m4_before.json") qdma1=$(jq -r '.qdma1_free_dscp' "$WORK_DIR/ctl_fe_m4_before.json")"
		else
			record_check M4 "QDMA free descriptor baseline" FAIL "fe status JSON schema invalid"
		fi
	else
		record_check M4 "QDMA free descriptor baseline" FAIL "$CTL_FAIL_MSG"
	fi

	if fetch_ctl ifc_m4_before ifc counters; then
		if schema_ifc "$WORK_DIR/ctl_ifc_m4_before.json"; then
			ifc_before_ok=1
		else
			record_check M4 "IFC baseline before PT flood" FAIL "ifc counters JSON schema invalid"
		fi
	else
		record_check M4 "IFC baseline before PT flood" FAIL "$CTL_FAIL_MSG"
	fi

	wait_for_start_at
	launch_pt_flood
	warm=$((DURATION_SEC / 4))
	[ "$warm" -le 2 ] || warm=2
	if [ "$warm" -gt 0 ]; then
		sleep "$warm"
	fi
	if ! pt_alive; then
		pt_started=0
	fi

	if [ "$pt_started" = 1 ] && [ "$PT_TOOL" = flowgen ]; then
		attempts=3
		if [ "$DURATION_SEC" -lt 15 ]; then
			attempts=1
		fi
		i=1
		while [ "$i" -le "$attempts" ]; do
			sleep 1
			if ! pt_alive; then
				pt_started=0
				break
			fi
			c="$(sample_established_to_port "$PT_PORT")"
			if [ "$c" -gt "$PT_EST_SAMPLE" ]; then
				PT_EST_SAMPLE="$c"
			fi
			i=$((i + 1))
		done
	fi

	if [ "$pt_started" = 1 ] && [ "$PT_TOOL" = flowgen ] && [ "$PT_EST_SAMPLE" -eq 0 ]; then
		PT_FAIL_EARLY="no ESTABLISHED TCP sockets sampled on port $PT_PORT after warmup; aborting PT flood"
		pt_aborted=1
		stop_pt_flood
		pt_started=0
	fi

	if [ "$pt_started" = 1 ]; then
		printf 'M4: PT flood active (%s), starting churn (optical=%d, reconfig=%d)\n' \
			"$PT_TOOL" "$OPTICAL_CYCLES" "$CYCLES"
		if run_optical_churn; then
			record_check M4 "optical/T-CONT churn" PASS "completed=$OPTICAL_DONE/$OPTICAL_CYCLES mode=$([ "$OPTICAL_PHYSICAL" = 1 ] && printf physical || printf tx-disable-simulation) ${FAULT_HOLD_SEC}s hold, O5+T-CONT each cycle"
		else
			record_check M4 "optical/T-CONT churn" FAIL "completed=$OPTICAL_DONE/$OPTICAL_CYCLES mode=$([ "$OPTICAL_PHYSICAL" = 1 ] && printf physical || printf tx-disable-simulation): $OPTICAL_ERR_MSG"
		fi
		if [ "$OPTICAL_OK" = 1 ]; then
			if run_reconfig_churn; then
				record_check M4 "rate-mode/T-CONT reconfig" PASS "completed=$RECONFIG_DONE/$CYCLES; original mode $ORIG_MODE verified with O5+T-CONT"
			else
				record_check M4 "rate-mode/T-CONT reconfig" FAIL "completed=$RECONFIG_DONE/$CYCLES: $RECONFIG_ERR_MSG"
			fi
		else
			record_check M4 "rate-mode/T-CONT reconfig" SKIP "optical/T-CONT churn did not complete; refusing further mode churn"
		fi
	else
		if [ "$pt_aborted" = 1 ]; then
			record_check M4 "optical/T-CONT churn" SKIP "PT flood aborted before churn: $PT_FAIL_EARLY"
			record_check M4 "rate-mode/T-CONT reconfig" SKIP "PT flood aborted before churn"
		else
			record_check M4 "optical/T-CONT churn" SKIP "PT flood not active after warmup"
			record_check M4 "rate-mode/T-CONT reconfig" SKIP "PT flood not active after warmup"
		fi
	fi

	if [ -n "$PT_PID" ]; then
		if pt_alive; then
			printf 'M4: churn complete; waiting for the PT flood client to reach its requested runtime
'
		fi
		wait_pt_flood
	fi

	if [ "$pt_aborted" = 1 ]; then
		PT_OK=0
		PT_ERR_MSG="$PT_FAIL_EARLY"
		record_check M4 "PT flood client run" FAIL "$PT_ERR_MSG"
		record_check M4 "PT flow socket errors" SKIP "PT flood aborted"
	elif parse_pt_result; then
		if [ "$PT_TOOL" = flowgen ]; then
			record_check M4 "PT flood client run" PASS "tool=flowgen tcp flows=$FLOWS requested_seconds=$DURATION_SEC actual_elapsed=${PT_ELAPSED_SEC}s bytes=$PT_BYTES send_calls=$PT_SENDS socket_errors=$PT_ERRORS sampled_established=$PT_EST_SAMPLE (point-in-time /proc/net/tcp sample; full gate assessed separately)"
			if [ "$PT_ERRORS" -eq 0 ]; then
				record_check M4 "PT flow socket errors" PASS "flowgen errors=0"
			else
				record_check M4 "PT flow socket errors" FAIL "flowgen reported socket errors=$PT_ERRORS"
			fi
		else
			record_check M4 "PT flood client run" PASS "tool=iperf3 fallback tcp streams=$IPERF_PT_STREAMS requested_seconds=$DURATION_SEC actual_elapsed=${PT_ELAPSED_SEC}s bytes=$PT_BYTES packets=$PT_SENDS; iperf3 fallback does not exercise 32000 flows"
			record_check M4 "PT flow socket errors" SKIP "airoha-flowgen not used (iperf3 fallback); per-flow error detail unavailable"
		fi
	else
		record_check M4 "PT flood client run" FAIL "$PT_ERR_MSG"
		record_check M4 "PT flow socket errors" SKIP "PT flood client run failed"
	fi

	if [ "$PT_ATTEMPTED" = 1 ] && [ "$pt_started" = 1 ]; then
		if [ "$PT_OVERLAP" = 1 ]; then
			record_check M4 "PT flood active through churn" PASS "PT process stayed alive for every launched optical/reconfiguration cycle"
		else
			record_check M4 "PT flood active through churn" FAIL "PT flood stopped before all churn cycles could be launched"
		fi
	fi

	if [ "$ifc_before_ok" = 1 ] && [ "$PT_OK" = 1 ]; then
		if fetch_ctl ifc_m4_after ifc counters && schema_ifc "$WORK_DIR/ctl_ifc_m4_after.json"; then
			hits_b="$(ifc_hits_total "$WORK_DIR/ctl_ifc_m4_before.json")"
			hits_a="$(ifc_hits_total "$WORK_DIR/ctl_ifc_m4_after.json")"
			if awk -v b="$hits_b" -v a="$hits_a" 'BEGIN { exit !(a > b) }'; then
				record_check M4 "IFC counters advance during PT flood" PASS "ifc_hits ${hits_b}->${hits_a}"
			else
				record_check M4 "IFC counters advance during PT flood" FAIL "ifc_hits ${hits_b}->${hits_a} (no growth)"
			fi
		else
			record_check M4 "IFC counters advance during PT flood" FAIL "post-PT ifc counters unavailable: $CTL_FAIL_MSG"
		fi
	else
		record_check M4 "IFC counters advance during PT flood" SKIP "PT flood did not complete or pre-PT baseline unavailable"
	fi

	run_microburst
	final_qdma_recovery
}

record_m4_full_coverage() {
	if [ "$MODE" != device ]; then
		return
	fi
	if [ -z "$PEER" ]; then
		record_check M4-FULL "PT flood 72h duration" SKIP "not run: --peer not provided"
		record_check M4-FULL "PT 32000+ flows via flowgen" SKIP "not run: --peer not provided"
		record_check M4-FULL "optical physical 50-cycle churn" SKIP "not run: --peer not provided"
		record_check M4-FULL "T-CONT/rate reconfig 100 cycles" SKIP "not run: --peer not provided"
		record_check M4-FULL "10G->1G/2.5G microburst 24h" SKIP "not run: --peer not provided"
		record_check M4-FULL "microburst per-flow count" SKIP "not run: --peer not provided"
		return
	fi

	if [ "$DURATION_SEC" -lt 259200 ]; then
		record_check M4-FULL "PT flood 72h duration" SKIP "shortened: requested ${DURATION_SEC}s < 259200s; this run is NOT a 72h pass"
	elif [ "$PT_OK" = 1 ]; then
		record_check M4-FULL "PT flood 72h duration" PASS "requested ${DURATION_SEC}s; measured client runtime=${PT_ELAPSED_SEC}s"
	else
		record_check M4-FULL "PT flood 72h duration" FAIL "full-duration run did not pass"
	fi

	if [ "$FLOWS" -lt 32000 ]; then
		record_check M4-FULL "PT 32000+ flows via flowgen" SKIP "shortened: --flows=$FLOWS < 32000"
	elif [ "$PT_TOOL" != flowgen ] || [ "$HAVE_FLOWGEN" != 1 ]; then
		record_check M4-FULL "PT 32000+ flows via flowgen" SKIP "not tested: airoha-flowgen unavailable/unused; iperf3 fallback is not a per-flow test"
	elif [ "$PT_OK" != 1 ]; then
		record_check M4-FULL "PT 32000+ flows via flowgen" FAIL "PT flood client did not complete"
	elif [ "$PT_ERRORS" -ne 0 ]; then
		record_check M4-FULL "PT 32000+ flows via flowgen" FAIL "flowgen reported $PT_ERRORS socket errors"
	elif [ "$PT_EST_SAMPLE" -ge "$FLOWS" ]; then
		record_check M4-FULL "PT 32000+ flows via flowgen" PASS "flowgen configured flows=$FLOWS; sampled established TCP sockets=$PT_EST_SAMPLE"
	else
		record_check M4-FULL "PT 32000+ flows via flowgen" SKIP "flowgen configured flows=$FLOWS but sampled established TCP sockets=$PT_EST_SAMPLE < $FLOWS; full concurrency not proven"
	fi

	if [ "$OPTICAL_PHYSICAL" != 1 ]; then
		record_check M4-FULL "optical physical 50-cycle churn" SKIP "TX-disable simulation used (no AIROHA_FIBER_FAULT_CMD); not physical plug/unplug"
	elif [ "$OPTICAL_CYCLES" -lt 50 ]; then
		record_check M4-FULL "optical physical 50-cycle churn" SKIP "shortened: --optical-cycles=$OPTICAL_CYCLES < 50"
	elif [ "$OPTICAL_OK" = 1 ] && [ "$OPTICAL_DONE" -ge 50 ]; then
		record_check M4-FULL "optical physical 50-cycle churn" PASS "completed=$OPTICAL_DONE/$OPTICAL_CYCLES physical hook cycles"
	else
		record_check M4-FULL "optical physical 50-cycle churn" FAIL "completed=$OPTICAL_DONE/$OPTICAL_CYCLES: $OPTICAL_ERR_MSG"
	fi

	if [ "$CYCLES" -lt 100 ]; then
		record_check M4-FULL "T-CONT/rate reconfig 100 cycles" SKIP "shortened: --cycles=$CYCLES < 100"
	elif [ "$RECONFIG_OK" = 1 ] && [ "$RECONFIG_DONE" -ge 100 ]; then
		record_check M4-FULL "T-CONT/rate reconfig 100 cycles" PASS "completed=$RECONFIG_DONE/$CYCLES cycles"
	else
		record_check M4-FULL "T-CONT/rate reconfig 100 cycles" FAIL "completed=$RECONFIG_DONE/$CYCLES: $RECONFIG_ERR_MSG"
	fi

	if [ "$BURST_SEC" -lt 86400 ]; then
		record_check M4-FULL "10G->1G/2.5G microburst 24h" SKIP "shortened: --burst-sec=${BURST_SEC}s < 86400s"
	elif [ "$BURST_OK" = 1 ]; then
		record_check M4-FULL "10G->1G/2.5G microburst 24h" PASS "requested ${BURST_SEC}s; measured runtime=${BURST_ELAPSED_SEC}s with tool=$BURST_TOOL"
	else
		record_check M4-FULL "10G->1G/2.5G microburst 24h" FAIL "24h microburst run did not pass"
	fi

	if [ "$HAVE_FLOWGEN" != 1 ]; then
		record_check M4-FULL "microburst per-flow count" SKIP "airoha-flowgen not installed or --no-flowgen; iperf3 -u fallback does not test per-flow count"
	elif [ "$BURST_TOOL" = flowgen ] && [ "$BURST_OK" = 1 ]; then
		record_check M4-FULL "microburst per-flow count" PASS "flowgen UDP configured flows=$FLOWS; socket_errors=$BURST_ERRORS"
	elif [ "$BURST_ATTEMPTED" = 1 ]; then
		record_check M4-FULL "microburst per-flow count" FAIL "airoha-flowgen microburst did not complete successfully"
	else
		record_check M4-FULL "microburst per-flow count" SKIP "microburst did not run"
	fi
}

# ---------------------------------------------------------------------------
# Device mode orchestration.
# ---------------------------------------------------------------------------

run_device_mode() {
	local prereq_fail=0 cmd
	local dm_m2 dm_m4
	local caps_summary

	printf 'Airoha torture self-test: DEVICE MODE (root target run)\n'
	printf 'Peer: %s  JSON report: %s\n\n' "${PEER:-<none>}" "${JSON_REPORT:-<none>}"

	if command -v id >/dev/null 2>&1 && [ "$(id -u)" -eq 0 ]; then
		record_check PREREQ "root privileges" PASS "uid=0"
	else
		record_check PREREQ "root privileges" FAIL "device mode must run as root (uid=$(id -u 2>/dev/null || printf unknown))"
		prereq_fail=1
	fi

	if [ -x "$CTL" ]; then
		record_check PREREQ "airoha-soc-ctl" PASS "$CTL"
	else
		record_check PREREQ "airoha-soc-ctl" FAIL "$CTL missing or not executable"
		prereq_fail=1
	fi

	for cmd in id jq iperf3 ip dmesg timeout awk grep tr head tail sed date sleep wc mktemp dirname sh; do
		if command -v "$cmd" >/dev/null 2>&1; then
			record_check PREREQ "command $cmd" PASS "$(command -v "$cmd")"
		else
			record_check PREREQ "command $cmd" FAIL "$cmd not found in PATH"
			prereq_fail=1
		fi
	done

	if [ -r /proc/stat ] && [ -r /proc/uptime ]; then
		record_check PREREQ "procfs counters" PASS "/proc/stat and /proc/uptime readable"
	else
		record_check PREREQ "procfs counters" FAIL "/proc/stat or /proc/uptime missing; cannot sample CPU/test duration"
		prereq_fail=1
	fi

	if [ "$NO_FLOWGEN" = 0 ] && [ -x "$FLOWGEN_BIN" ]; then
		HAVE_FLOWGEN=1
		record_check PREREQ "optional airoha-flowgen" PASS "$FLOWGEN_BIN available"
		# flowgen opens one socket per flow.  Raise this shell's soft/hard
		# limit so the child inherits enough descriptors, or fail closed
		# instead of silently running a smaller flow test.
		local need_fds=$((FLOWS + 256)) cur_fds
		cur_fds="$(ulimit -n 2>/dev/null || printf unknown)"
		if [ "$cur_fds" = unlimited ] || { [[ "$cur_fds" =~ ^[0-9]+$ ]] && [ "$cur_fds" -ge "$need_fds" ]; }; then
			record_check PREREQ "nofile limit" PASS "ulimit -n=$cur_fds (need >= $need_fds for flows=$FLOWS)"
		elif ulimit -n "$need_fds" 2>/dev/null; then
			record_check PREREQ "nofile limit" PASS "raised ulimit -n to $(ulimit -n) (need >= $need_fds for flows=$FLOWS)"
		else
			record_check PREREQ "nofile limit" FAIL "cannot raise ulimit -n to $need_fds for flows=$FLOWS (current $cur_fds); lower --flows or raise the hard limit"
			prereq_fail=1
		fi
	else
		HAVE_FLOWGEN=0
		if [ "$NO_FLOWGEN" = 1 ]; then
			record_check PREREQ "optional airoha-flowgen" SKIP "--no-flowgen requested; iperf3 fallbacks used and flow-count checks will SKIP"
		else
			record_check PREREQ "optional airoha-flowgen" SKIP "component airoha-flowgen binary not installed at $FLOWGEN_BIN; iperf3 fallbacks used and flow-count checks will SKIP"
		fi
	fi

	if [ -n "$JSON_REPORT" ]; then
		local rdir preflight
		rdir="$(dirname "$JSON_REPORT")"
		if mkdir -p "$rdir" 2>/dev/null && preflight="$(mktemp "${JSON_REPORT}.preflight.XXXXXX" 2>/dev/null)"; then
			rm -f "$preflight"
			record_check PREREQ "JSON report path" PASS "$JSON_REPORT is writable"
		else
			record_check PREREQ "JSON report path" FAIL "cannot create report near $JSON_REPORT"
			prereq_fail=1
		fi
	fi

	if [ "$prereq_fail" -ne 0 ]; then
		printf '\nDevice prerequisites failed; no hardware test was started.\n'
		return 0
	fi

	if ! dmesg >"$WORK_DIR/dmesg.base" 2>"$WORK_DIR/dmesg.base.err"; then
		record_check PREREQ "dmesg baseline access" FAIL "dmesg failed: $(head -c 300 "$WORK_DIR/dmesg.base.err" 2>/dev/null | tr '\n' ' ')"
		printf '\nDevice prerequisites failed; no hardware test was started.\n'
		return 0
	fi
	record_check PREREQ "dmesg baseline access" PASS "captured $(wc -l < "$WORK_DIR/dmesg.base" | tr -d '[:space:]') line(s)"
	if ! fetch_ctl caps caps; then
		record_check M2 "caps query" FAIL "$CTL_FAIL_MSG"
		return 0
	fi
	if ! schema_caps "$WORK_DIR/ctl_caps.json"; then
		record_check M2 "caps JSON schema" FAIL "caps does not match docs/COMMON_CONTRACT.md"
		return 0
	fi
	caps_summary="chip_family=$(jq -r '.chip_family' "$WORK_DIR/ctl_caps.json") chip_revision=$(jq -r '.chip_revision' "$WORK_DIR/ctl_caps.json") hart_count=$(jq -r '.hart_count' "$WORK_DIR/ctl_caps.json") has_ppe2=$(jq -r '.has_ppe2' "$WORK_DIR/ctl_caps.json") has_fttr_olt=$(jq -r '.has_fttr_olt' "$WORK_DIR/ctl_caps.json") driver_abi=$(jq -r '.driver_abi' "$WORK_DIR/ctl_caps.json")"
	record_check M2 "caps JSON schema" PASS "$caps_summary"

	if ! detect_chip; then
		record_check PREREQ "target chip identification" FAIL "cannot identify AN7581/AN7583/AN7552 from device-tree; pass --chip explicitly and record caps: $caps_summary"
		return 0
	fi
	record_check PREREQ "target chip" PASS "$CHIP (expected NPU harts=$(expected_harts))"

	run_m2_checks
	run_m3_checks
	run_m4_checks

	if dmesg >"$WORK_DIR/dmesg.now" 2>"$WORK_DIR/dmesg.now.err"; then
		dm_m2='ponmac-error|kernel panic|airoha.*(error|fail|timeout|hang)|npu.*(error|fail|timeout|fault|hang)|OpenNPU.*(error|fail|timeout|fault|hang)'
		dm_m4='ponmac-error|kernel panic|npu.*timeout|mailbox.*timeout|mbq.*timeout|OpenNPU.*(timeout|hang|fault)'
		scan_dmesg_new M2 "no new driver errors in dmesg" "$dm_m2"
		scan_dmesg_new M4 "no new ponmac-error/panic/NPU timeout in dmesg" "$dm_m4"
	else
		record_check M2 "driver errors in dmesg" FAIL "final dmesg read failed: $(head -c 250 "$WORK_DIR/dmesg.now.err" 2>/dev/null | tr '\n' ' ')"
		record_check M4 "ponmac-error/panic/NPU timeout scan" FAIL "final dmesg read failed"
	fi

	record_m4_full_coverage
}

# ---------------------------------------------------------------------------
# JSON report and final summary.
# ---------------------------------------------------------------------------

write_json_report() {
	[ -n "$JSON_REPORT" ] || return 0
	[ -n "$WORK_DIR" ] || return 1
	local dir tmp started finished first m1 m2 m3 m4 m4full mode_host smoke_bool hw_performed full_claimed
	dir="$(dirname "$JSON_REPORT")"
	mkdir -p "$dir" 2>/dev/null || {
		printf 'airoha-torture-selftest: cannot create report directory %s\n' "$dir" >&2
		return 1
	}
	tmp="${JSON_REPORT}.tmp.$$"
	started="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
	# STARTED_ISO is stamped by init_runtime; fall back to now if absent.
	started="${STARTED_ISO:-$started}"
	finished="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
	m1=0; m2=0; m3=0; m4=0; m4full=0
	if gate_complete M1; then m1=1; fi
	if gate_complete M2; then m2=1; fi
	if gate_complete M3; then m3=1; fi
	if gate_complete M4; then m4=1; fi
	if gate_complete M4-FULL; then m4full=1; fi
	mode_host=0
	[ "$MODE" = host ] && mode_host=1
	smoke_bool=0
	[ "$SMOKE" = 1 ] && smoke_bool=1
	hw_performed=0
	full_claimed=0
	if [ "$mode_host" = 0 ] && awk -F '\t' '$1 ~ /^M[234]/ && $3 == "PASS" { found = 1 } END { exit !found }' "$CHECK_LOG"; then
		hw_performed=1
	fi
	if [ "$mode_host" = 0 ] && [ "$m4" = 1 ] && [ "$m4full" = 1 ]; then
		full_claimed=1
	fi

	{
		printf '{\n'
		printf '  "schema": "airoha-torture-selftest/v1",\n'
		printf '  "mode": "%s",\n' "$MODE"
		printf '  "hostname": "%s",\n' "$(json_escape "${HOST_NAME:-}")"
		printf '  "kernel": "%s",\n' "$(json_escape "${CHIP_KERNEL:-}")"
		printf '  "started_at": "%s",\n' "$(json_escape "$started")"
		printf '  "finished_at": "%s",\n' "$(json_escape "$finished")"
		printf '  "parameters": {\n'
		if [ "$MODE" = host ]; then
			printf '    "repo": "%s",\n' "$(json_escape "$REPO_ROOT")"
			printf '    "cleanroom": "%s",\n' "$(json_escape "$CLEANROOM")"
			printf '    "firmware_dir": "%s",\n' "$(json_escape "$FIRMWARE_DIR")"
			printf '    "control_dir": "%s",\n' "$(json_escape "$CONTROL_DIR")"
			printf '    "oamd_dir": "%s",\n' "$(json_escape "$OAMD_DIR")"
			printf '    "soc_ctl_dir": "%s",\n' "$(json_escape "$SOC_CTL_DIR")"
			printf '    "host_patches_dir": "%s",\n' "$(json_escape "$HOST_PATCHES_DIR")"
			printf '    "host_patch_target": "%s",\n' "$(json_escape "$HOST_PATCH_TARGET")"
			printf '    "flowgen_src": "%s"\n' "$(json_escape "$FLOWGEN_SRC")"
		else
			printf '    "peer": "%s",\n' "$(json_escape "$PEER")"
			printf '    "chip": "%s",\n' "$(json_escape "$CHIP")"
			printf '    "smoke": %s,\n' "$(b2 "$smoke_bool")"
			printf '    "duration_sec": %s,\n' "$DURATION_SEC"
			printf '    "cycles": %s,\n' "$CYCLES"
			printf '    "optical_cycles": %s,\n' "$OPTICAL_CYCLES"
			printf '    "burst_sec": %s,\n' "$BURST_SEC"
			printf '    "flows": %s,\n' "$FLOWS"
			printf '    "iperf_sec": %s,\n' "$IPERF_SEC"
			printf '    "iperf_streams": %s,\n' "$IPERF_STREAMS"
			printf '    "iperf_pt_streams": %s,\n' "$IPERF_PT_STREAMS"
			printf '    "iperf_burst_streams": %s,\n' "$IPERF_BURST_STREAMS"
			printf '    "iperf_port": %s,\n' "$IPERF_PORT"
			printf '    "pt_port": %s,\n' "$PT_PORT"
			printf '    "burst_port": %s,\n' "$BURST_PORT"
			printf '    "start_at": %s,\n' "$([ -n "$START_AT" ] && printf '%s' "$START_AT" || printf 'null')"
			printf '    "fiber_fault_mode": "%s",\n' "$([ -n "$FIBER_FAULT_CMD" ] && printf physical-hook || printf tx-disable-simulation)"
			printf '    "flowgen_bin": "%s",\n' "$(json_escape "$FLOWGEN_BIN")"
			printf '    "no_flowgen": %s,\n' "$(b2 "$NO_FLOWGEN")"
			printf '    "min_mbps": %s,\n' "$MIN_MBPS"
			printf '    "fault_hold_sec": %s,\n' "$FAULT_HOLD_SEC"
			printf '    "reconfig_hold_sec": %s,\n' "$RECONFIG_HOLD_SEC"
			printf '    "restore_timeout_sec": %s,\n' "$RESTORE_TIMEOUT_SEC"
			printf '    "settle_sec": %s,\n' "$SETTLE_SEC"
			printf '    "cmd_timeout_sec": %s,\n' "$CMD_TIMEOUT_SEC"
			printf '    "peer_services": {"iperf3_tcp": "iperf3 server on %s", "pt_tcp": "flowgen or iperf3 server on %s", "burst_udp": "flowgen or iperf3 server on %s"}\n' "$IPERF_PORT" "$PT_PORT" "$BURST_PORT"
		fi
		printf '  },\n'
		printf '  "result": {\n'
		printf '    "pass": %d,\n' "$PASS_COUNT"
		printf '    "fail": %d,\n' "$FAIL_COUNT"
		printf '    "skip": %d,\n' "$SKIP_COUNT"
		printf '    "all_checks_passed": %s,\n' "$(b2 "$([ "$FAIL_COUNT" -eq 0 ] && printf 1 || printf 0)")"
		printf '    "host_mode": %s,\n' "$(b2 "$mode_host")"
		printf '    "hardware_validation_performed": %s,\n' "$(b2 "$hw_performed")"
		printf '    "full_spec_claimed": %s,\n' "$(b2 "$full_claimed")"
		printf '    "m1_host_gate_complete": %s,\n' "$(b2 "$m1")"
		printf '    "m2_device_gate_complete": %s,\n' "$(b2 "$m2")"
		printf '    "m3_device_gate_complete": %s,\n' "$(b2 "$m3")"
		printf '    "m4_device_checks_complete": %s,\n' "$(b2 "$m4")"
		printf '    "m4_full_spec_gate_complete": %s\n' "$(b2 "$([ "$mode_host" = 0 ] && [ "$m4full" = 1 ] && [ "$m4" = 1 ] && printf 1 || printf 0)")"
		printf '  },\n'
		printf '  "checks": [\n'
		first=1
		while IFS=$'\t' read -r gate name status detail; do
			[ -n "$gate" ] || continue
			if [ "$first" -eq 0 ]; then
				printf ',\n'
			fi
			first=0
			printf '    {"gate": "%s", "name": "%s", "status": "%s", "detail": "%s"}' \
				"$(json_escape "$gate")" "$(json_escape "$name")" \
				"$(json_escape "$status")" "$(json_escape "$detail")"
		done < "$CHECK_LOG"
		printf '\n  ]\n'
		printf '}\n'
	} >"$tmp"
	if mv "$tmp" "$JSON_REPORT"; then
		return 0
	fi
	rm -f "$tmp"
	return 1
}

finalize() {
	local rc=0
	if [ -n "$JSON_REPORT" ]; then
		if ! write_json_report; then
			printf 'airoha-torture-selftest: failed to write JSON report %s\n' "$JSON_REPORT" >&2
			FAIL_COUNT=$((FAIL_COUNT + 1))
		fi
	fi
	if [ "$FAIL_COUNT" -ne 0 ]; then
		rc=1
	fi

	printf '\nSummary: PASS=%d FAIL=%d SKIP=%d\n' "$PASS_COUNT" "$FAIL_COUNT" "$SKIP_COUNT"
	if [ "$MODE" = host ]; then
		if gate_complete M1; then
			printf 'M1 host build/static gate: COMPLETE\n'
		else
			printf 'M1 host build/static gate: INCOMPLETE (FAIL or SKIP present; see checks above)\n'
		fi
		printf 'M2-M4 hardware validation: NOT PERFORMED (host mode proves build/static gates only)\n'
	else
		if gate_complete M2; then printf 'M2 device gate: COMPLETE\n'; else printf 'M2 device gate: INCOMPLETE\n'; fi
		if gate_complete M3; then printf 'M3 device gate: COMPLETE\n'; else printf 'M3 device gate: INCOMPLETE\n'; fi
		if gate_complete M4; then printf 'M4 executed checks: COMPLETE\n'; else printf 'M4 executed checks: INCOMPLETE\n'; fi
		if [ "$SMOKE" = 1 ]; then
			printf 'M4 full-spec gate: NOT CLAIMED — --smoke run (shortened defaults; see parameters)\n'
		fi
		if gate_complete M4 && gate_complete M4-FULL; then
			printf 'M4 full-spec gate (72h/32000-flow/50-physical/100-reconfig/24h): COMPLETE\n'
		else
			printf 'M4 full-spec gate (72h/32000-flow/50-physical/100-reconfig/24h): NOT CLAIMED/INCOMPLETE (actual duration=%ss cycles=%s optical=%s burst=%ss flows=%s)\n' \
				"$DURATION_SEC" "$CYCLES" "$OPTICAL_CYCLES" "$BURST_SEC" "$FLOWS"
		fi
	fi
	[ -n "$JSON_REPORT" ] && printf 'JSON report: %s\n' "$JSON_REPORT"
	exit "$rc"
}

main() {
	init_runtime
	if [ "$MODE" = host ]; then
		run_host_mode
	else
		run_device_mode
	fi
	finalize
}

main "$@"
