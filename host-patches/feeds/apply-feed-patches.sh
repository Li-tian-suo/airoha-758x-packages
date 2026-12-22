#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Idempotently apply, check, or reverse Airoha feed patches against
# external ImmortalWrt feeds (feeds/luci, feeds/vantage).
#
# Usage:
#   ./apply-feed-patches.sh [--apply|--check|--reverse] --buildroot /path/to/immortalwrt

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
MODE="apply"
BUILDROOT=""

usage() {
	cat <<'EOF'
Usage: apply-feed-patches.sh [--apply|--check|--reverse] [--buildroot DIR]

Applies archived patches under host-patches/feeds/<feed>/*.patch to
<buildroot>/feeds/<feed>. Defaults to --apply and auto-detects
~/airoha-758x-immortalwrt when --buildroot is omitted.
EOF
}

die() {
	printf 'apply-feed-patches: %s\n' "$*" >&2
	exit 1
}

patch_state() {
	local patch_file="$1" target="$2"
	local out rc

	out="$(patch -d "$target" -p1 -R --batch --dry-run -i "$patch_file" 2>&1)" || rc=$?
	rc=${rc:-0}
	if [[ $rc -eq 0 && "$out" != *"Unreversed patch detected"* ]]; then
		printf 'applied\n'
		return 0
	fi

	unset rc
	out="$(patch -d "$target" -p1 --batch --forward --dry-run -i "$patch_file" 2>&1)" || rc=$?
	rc=${rc:-0}
	if [[ $rc -eq 0 && "$out" != *"Reversed (or previously applied) patch detected"* ]]; then
		printf 'missing\n'
		return 0
	fi

	printf 'conflict\n'
	return 0
}

while [[ $# -gt 0 ]]; do
	case "$1" in
	--apply)   MODE="apply"; shift ;;
	--check)   MODE="check"; shift ;;
	--reverse) MODE="reverse"; shift ;;
	--buildroot)
		[[ $# -ge 2 ]] || die "--buildroot requires a directory"
		BUILDROOT="$2"; shift 2 ;;
	--buildroot=*)
		BUILDROOT="${1#--buildroot=}"; shift ;;
	-h|--help) usage; exit 0 ;;
	*) die "unknown argument: $1" ;;
	esac
done

if [[ -z "$BUILDROOT" ]]; then
	for cand in "$HOME/airoha-758x-immortalwrt" "$(pwd)"; do
		if [[ -d "$cand/feeds" ]]; then
			BUILDROOT="$cand"
			break
		fi
	done
fi

[[ -n "$BUILDROOT" && -d "$BUILDROOT/feeds" ]] || \
	die "cannot find buildroot feeds directory; pass --buildroot DIR"

printf 'Buildroot: %s\n' "$BUILDROOT"
printf 'Mode:      %s\n' "$MODE"

conflict=0
declare -a JOBS=()

for feed_dir in "$SCRIPT_DIR"/*; do
	[[ -d "$feed_dir" ]] || continue
	feed="$(basename "$feed_dir")"
	target="$BUILDROOT/feeds/$feed"
	if [[ ! -d "$target" ]]; then
		printf '[%s] SKIP (feed directory not present: %s)\n' "$feed" "$target"
		continue
	fi
	for p in "$feed_dir"/[0-9][0-9][0-9][0-9]-*.patch; do
		[[ -e "$p" ]] || continue
		state="$(patch_state "$p" "$target")"
		name="$(basename "$p")"
		case "$state" in
		applied) tag=$([[ "$MODE" == "reverse" ]] && echo "REVERSE" || echo "SKIP (already applied)") ;;
		missing) tag=$([[ "$MODE" == "reverse" ]] && echo "SKIP (not applied)" || echo "APPLY") ;;
		*) tag="CONFLICT"; conflict=1 ;;
		esac
		printf '[%s/%s] %s\n' "$feed" "$name" "$tag"
		JOBS+=("${feed}|${target}|${p}|${state}")
	done
done

if [[ "$MODE" == "check" ]]; then
	if [[ $conflict -ne 0 ]]; then
		die "check failed; no files were modified"
	fi
	printf 'apply-feed-patches: check passed; no files were modified\n'
	exit 0
fi

[[ $conflict -eq 0 ]] || die "one or more feed patches conflict; no files were modified"

for job in "${JOBS[@]}"; do
	IFS='|' read -r feed target p state <<< "$job"
	if [[ "$MODE" == "apply" && "$state" == "missing" ]]; then
		patch -d "$target" -p1 --batch --forward --no-backup-if-mismatch -i "$p"
	elif [[ "$MODE" == "reverse" && "$state" == "applied" ]]; then
		patch -d "$target" -p1 -R --batch --no-backup-if-mismatch -i "$p"
	fi
done

printf 'apply-feed-patches: %s complete\n' "$MODE"
