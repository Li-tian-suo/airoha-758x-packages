#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Apply the Airoha Open SoC thin host patch series to an OpenWrt Airoha
# 6.18.52 kernel tree.  The series is written against the target tree after
# the OpenWrt target/linux/airoha patches-6.18 series has been applied.
#
# Usage:
#   ./apply-host-patches.sh [--target DIR] [--apply|--check|--reverse]
#
# --target DIR   kernel tree to operate on (default: auto-detect, or KERNEL_DIR)
# --apply        apply missing patches, skip already-applied ones (default)
# --check        dry-run only; print APPLY/SKIP per patch, never modify the tree
# --reverse      reverse all applied patches (in reverse order)

set -euo pipefail
export LC_ALL=C

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
PATCH_DIR="$SCRIPT_DIR"

usage() {
	sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
}

die() {
	printf 'apply-host-patches: %s\n' "$*" >&2
	exit 1
}

find_kernel_tree() {
	local d base

	if [[ -n "${KERNEL_DIR:-}" ]]; then
		[[ -d "$KERNEL_DIR" ]] || die "KERNEL_DIR is not a directory: $KERNEL_DIR"
		printf '%s\n' "$KERNEL_DIR"
		return 0
	fi

	for d in \
		"$(dirname "$REPO_ROOT")/.sources/linux-6.18.52-opwrt-airoha" \
		"$REPO_ROOT/.sources/linux-6.18.52-opwrt-airoha" \
		"$(dirname "$REPO_ROOT")/.sources/mainline/linux-6.18.52" \
		"$REPO_ROOT/.sources/mainline/linux-6.18.52"; do
		if [[ -d "$d/drivers/net/ethernet/airoha" && \
		      -d "$d/drivers/net/pcs/airoha" && \
		      -f "$d/net/netfilter/nft_flow_offload.c" ]]; then
			printf '%s\n' "$d"
			return 0
		fi
	done

	for base in \
		"$HOME/openwrt-airoha" \
		"$(dirname "$REPO_ROOT")/openwrt-airoha" \
		"/home/crysister/openwrt-airoha"; do
		[[ -d "$base" ]] || continue
		for d in "$base"/build_dir/target-*/linux-airoha_*/linux-*; do
			if [[ -d "$d/drivers/net/ethernet/airoha" && \
			      -d "$d/drivers/net/pcs/airoha" && \
			      -f "$d/net/netfilter/nft_flow_offload.c" ]]; then
				printf '%s\n' "$d"
				return 0
			fi
		done
	done

	return 1
}

patch_state() {
	local patch_file="$1" target="$2"
	local out rc

	# GNU patch returns 0 even when -R detects an unreversed patch and
	# ignores -R, so inspect the message instead of trusting the exit code.
	out="$(patch -d "$target" -p1 -R --batch --dry-run \
		-i "$patch_file" 2>&1)" || rc=$?
	rc=${rc:-0}
	if [[ $rc -eq 0 && "$out" != *"Unreversed patch detected"* ]]; then
		printf 'applied\n'
		return 0
	fi

	unset rc
	out="$(patch -d "$target" -p1 --batch --forward --dry-run \
		-i "$patch_file" 2>&1)" || rc=$?
	rc=${rc:-0}
	if [[ $rc -eq 0 && "$out" != *"Reversed (or previously applied) patch detected"* ]]; then
		printf 'missing\n'
		return 0
	fi

	printf 'conflict\n'
	return 0
}

list_patches() {
	local p
	for p in "$PATCH_DIR"/[0-9][0-9][0-9][0-9]-*.patch; do
		[[ -e "$p" ]] || die "no numbered patches found in $PATCH_DIR"
		printf '%s\n' "$p"
	done
}

MODE="apply"
TARGET=""

while [[ $# -gt 0 ]]; do
	case "$1" in
	--apply)
		MODE="apply"
		shift
		;;
	--check)
		MODE="check"
		shift
		;;
	--reverse)
		MODE="reverse"
		shift
		;;
	--target)
		[[ $# -ge 2 ]] || die "--target requires a directory"
		TARGET="$2"
		shift 2
		;;
	--target=*)
		TARGET="${1#--target=}"
		shift
		;;
	-h|--help)
		usage
		exit 0
		;;
	*)
		die "unknown argument: $1"
		;;
	esac
done

if [[ -z "$TARGET" ]]; then
	TARGET="$(find_kernel_tree || true)"
	[[ -n "$TARGET" ]] || die "cannot find a kernel tree; pass --target DIR or set KERNEL_DIR"
fi

[[ -d "$TARGET" ]] || die "target is not a directory: $TARGET"
[[ -f "$TARGET/drivers/net/ethernet/airoha/airoha_eth.c" ]] || \
	die "target is not an Airoha 6.18 kernel tree: $TARGET"

mapfile -t PATCHES < <(list_patches)
[[ ${#PATCHES[@]} -gt 0 ]] || die "no patches to process"

printf 'Target: %s\n' "$TARGET"
printf 'Mode:   %s\n' "$MODE"

# Preflight.  The four patches touch disjoint files, so a standalone dry-run
# of each patch against the current tree is sufficient to fail closed before
# any modification is made.
declare -A STATE
conflict=0
for p in "${PATCHES[@]}"; do
	state="$(patch_state "$p" "$TARGET")"
	STATE["$p"]="$state"
	name="$(basename "$p")"
	case "$state" in
	applied) tag="SKIP (already applied)" ;;
	missing) tag="APPLY" ;;
	*) tag="CONFLICT"; conflict=1 ;;
	esac
	if [[ "$MODE" == "reverse" ]]; then
		case "$state" in
		applied) tag="REVERSE" ;;
		missing) tag="SKIP (not applied)" ;;
		*) tag="CONFLICT"; conflict=1 ;;
		esac
	fi
	printf '[%s] %s\n' "$name" "$tag"
done

if [[ "$MODE" == "check" ]]; then
	if [[ $conflict -ne 0 ]]; then
		printf 'apply-host-patches: check failed; no files were modified\n' >&2
		exit 1
	fi
	printf 'apply-host-patches: check passed; no files were modified\n'
	exit 0
fi

if [[ $conflict -ne 0 ]]; then
	die "one or more patches conflict with $TARGET; no files were modified"
fi

if [[ "$MODE" == "apply" ]]; then
	applied=()
	for p in "${PATCHES[@]}"; do
		if [[ "${STATE[$p]}" == "applied" ]]; then
			continue
		fi
		if patch -d "$TARGET" -p1 --batch --forward --no-backup-if-mismatch \
		     -i "$p"; then
			applied+=("$p")
		else
			printf 'apply-host-patches: FAILED applying %s; rolling back this run\n' \
				"$(basename "$p")" >&2
			for ((i=${#applied[@]}-1; i>=0; i--)); do
				patch -d "$TARGET" -p1 -R --batch \
					--no-backup-if-mismatch -i "${applied[$i]}" >/dev/null || \
					printf 'apply-host-patches: rollback failed for %s\n' \
						"$(basename "${applied[$i]}")" >&2
			done
			exit 1
		fi
	done
	exit 0
fi

# reverse mode
reversed=()
for ((i=${#PATCHES[@]}-1; i>=0; i--)); do
	p="${PATCHES[$i]}"
	if [[ "${STATE[$p]}" == "missing" ]]; then
		continue
	fi
	if patch -d "$TARGET" -p1 -R --batch --no-backup-if-mismatch \
	     -i "$p"; then
		reversed+=("$p")
	else
		printf 'apply-host-patches: FAILED reversing %s; restoring this run\n' \
			"$(basename "$p")" >&2
		for ((j=${#reversed[@]}-1; j>=0; j--)); do
			patch -d "$TARGET" -p1 --batch --forward \
				--no-backup-if-mismatch -i "${reversed[$j]}" >/dev/null || \
				printf 'apply-host-patches: restore failed for %s\n' \
					"$(basename "${reversed[$j]}")" >&2
		done
		exit 1
	fi
done
exit 0
