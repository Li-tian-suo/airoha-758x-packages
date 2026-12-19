#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Four Wave-1 gates for the Airoha Open SoC Enablement Stack:
#   1. clean-room symbol ban
#   2. SPDX coverage
#   3. C11 ABI static assertions
#   4. SoC invariant / forbidden step-reset guard
#
# Usage: scripts/check_cleanroom.sh [repo-root]
set -euo pipefail

REPO_ROOT="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
cd "$REPO_ROOT"

fail=0
note() { printf '%s\n' "$*"; }
fail_msg() { printf '  [FAIL] %s\n' "$*" >&2; fail=1; }

# Files that are source according to the clean-room contract.  Build output,
# vendored reference material and binary data never enter the gate.
mapfile -t SOURCE_FILES < <(
	find . -type f \
		-not -path './.git/*' \
		-not -path './reference_readonly/*' \
		-not -path './reference/*' \
		-not -path './.sources/*' \
		-not -path '*/build/*' \
		-not -path '*/target/*' \
		-not -path '*/output/*' \
		-not -path '*/__pycache__/*' \
		-not -path './scripts/check_cleanroom.sh' \
		-not -name '*.o' -not -name '*.a' -not -name '*.so' \
		-not -name '*.bin' -not -name '*.elf' -not -name '*.map' \
		-not -name '*.ko' -not -name '*.mod' -not -name '*.mod.c' \
		-not -name '*.cmd' -not -name '*.d' -not -name 'modules.order' \
		-not -name 'Module.symvers' -not -path '*/.tmp_versions/*' \
		-not -path './airoha-npu-firmware/tests/test_algo' \
		-not -path './airoha-pon-control/airoha-oamd/airoha-oamd' \
		-not -path './airoha-pon-control/airoha-soc-ctl/airoha-soc-ctl' \
		-not -name '*.json' -not -name '*.lmo' -not -name '*.pot' \
		-not -name '*.gif' -not -name '*.png' -not -name '*.jpg' \
		-not -name '*.lock' -not -name '.gitignore' \
		-print | LC_ALL=C sort
)

if [ "${#SOURCE_FILES[@]}" -eq 0 ]; then
	note "  [FAIL] no source files found in $REPO_ROOT" >&2
	exit 1
fi

note "== Gate 1/4: clean-room symbol ban =="
BANNED_REGEX='__ECNT_HOOK|ecnt_register_hook|ecnt_unregister_hook|struct[[:space:]]+ecnt_data|EcoNet|ra_sw_nat_hook(_rx|_tx|_xfer)?|skb->foe_|/dev/mem|0x80000001'
if matches=$(grep -RInE -- "$BANNED_REGEX" "${SOURCE_FILES[@]}" 2>/dev/null); then
	note "$matches" >&2
	fail_msg "forbidden vendor symbol, /dev/mem access or step-reset value found"
else
	note "[GATE PASSED] clean-room symbols"
fi

note "== Gate 2/4: SPDX coverage =="
spdx_fail=0
for f in "${SOURCE_FILES[@]}"; do
	# The license identifier must be in the opening comment block.  Eight
	# lines accommodates shebangs, XML-like Markdown comments and include
	# guards without hiding a license in the body of a file.
	if ! head -n 8 "$f" | grep -q 'SPDX-License-Identifier:'; then
		fail_msg "missing SPDX-License-Identifier: $f"
		spdx_fail=1
	fi
done
if [ "$spdx_fail" -eq 0 ]; then
	note "[GATE PASSED] SPDX coverage (${#SOURCE_FILES[@]} files)"
fi

note "== Gate 3/4: C11 ABI static assertions =="
CC="${CC:-gcc}"
if "${CC}" -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
	-Iairoha-soc-specs/include \
	tests/verify_abi.c -o /tmp/airoha-verify-abi.$$; then
	/tmp/airoha-verify-abi.$$
	rm -f /tmp/airoha-verify-abi.$$
	note "[GATE PASSED] C11 ABI"
else
	fail_msg "verify_abi.c failed to compile or run"
fi

note "== Gate 4/4: SoC invariants and step-reset guard =="
inv_fail=0
check_header() {
	local pattern="$1" what="$2"
	if ! grep -RqE -- "$pattern" airoha-soc-specs/include; then
		fail_msg "missing hardware contract: $what"
		inv_fail=1
	fi
}
check_header 'info_blk2.*0x2c|offsetof\(struct airoha_foe_l2_bridge, info_blk2\).*0x2c' 'L2_BRIDGE iblk2 at 0x2C'
check_header 'offsetof\(struct airoha_foe_ipv4_hnapt, info_blk2\).*0x10' 'IPv4 HNAPT iblk2 at 0x10'
check_header 'AIROHA_QDMA0_LAN_BASE[[:space:]]+0x1fb54000' 'QDMA0 LAN base'
check_header 'AIROHA_QDMA1_WAN_BASE[[:space:]]+0x1fb56000' 'QDMA1 WAN base'
check_header 'AIROHA_AN7581_PON_ANA_BASE[[:space:]]+0x1fa8a000' 'AN7581 PON ANA page'
check_header 'AIROHA_AN7583_PON_ANA_BASE[[:space:]]+0x1fa8f000' 'AN7583 PON ANA page'
check_header 'AIROHA_PPE_TB_ENTRY_SIZE_80B[[:space:]]+0U' 'PPE 80B entry encoding'
check_header 'airoha_wan_sel_allows_' 'WAN selector guard'
check_header 'airoha_pon_phy_dig_offset_valid' 'PON PHY hole guard'
if grep -RInE --include='*.c' --include='*.h' --include='*.S' --include='*.rs' --include='*.patch' \
	'(0x1fb00040|AIROHA_SCU_SYS_RST_REG|0x80000001)' \
	. --exclude-dir=.git --exclude-dir=build --exclude-dir=target \
	--exclude='check_cleanroom.sh' --exclude='airoha_soc_map.h' >/dev/null 2>&1; then
	fail_msg "forbidden system reset reference or step whitelist value in source/patch"
	inv_fail=1
fi
if [ "$inv_fail" -eq 0 ]; then
	note "[GATE PASSED] SoC invariants and step-reset guard"
fi

if [ "$fail" -ne 0 ]; then
	printf '\n[CLEANROOM GATE FAILED]\n' >&2
	exit 1
fi
printf '\n[CLEANROOM GATE PASSED] all four Wave-1 gates\n'