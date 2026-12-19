<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-fttr

Native LuCI cockpit (JavaScript view + rpcd/ucode backend + boot-time
detection helper) for the AN7583 native FTTR OLT MAC at `0x1fbe4000`
(`AIROHA_FTTR_OLT_MAC_BASE` in `airoha_soc_map.h`).

## Runtime menu auto-enable

The FTTR menu entry `admin/network/airoha-fttr` is bound to the UCI dependency

    airoha_fttr.capability.has_fttr_olt = '1'

`/usr/libexec/airoha-fttr-detect` runs `airoha-soc-ctl --json caps`, checks the
`HAS_FTTR_OLT` capability boolean (the CLI reports it only for the AN7583
native OLT MAC; a string chip family must also match 7583), writes the result
to `/etc/config/airoha_fttr` (`has_fttr_olt`, `has_fttr_capability`,
`detection_ok`, `reason`, `chip_family`, `detected_at`) and invalidates
`/tmp/luci-indexcache*` so the next menu evaluation follows the new state.
When the capability is absent the menu node is not satisfied and stays
hidden; it does not render an unavailable page in the menu. A missing or
failing `airoha-soc-ctl` also yields `has_fttr_olt=0`.

`/etc/init.d/airoha-fttr-detect` is a procd service (START=95) that runs the
detector at boot. `/etc/uci-defaults/90_luci-app-airoha-fttr` enables the
service and runs it once right after package installation.

## View features

- Runtime capability cards from `caps`: HAS_FTTR_OLT, chip family, revision,
  NPU hart count, PPE2, driver ABI.
- Menu detection state from UCI: has_fttr_olt, capability reported, reason and
  detection timestamp.
- `Re-run detection` action that runs the helper synchronously through the
  rpcd backend and refreshes both the UCI state and the capability cards.
- Hardware address map (OLT MAC/PHY base addresses, SPI IRQs) taken from
  `airoha_soc_map.h`.
- Explicit `unavailable` rendering when the CLI is missing or a sub-command
  fails.

## Backend contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-fttr` exposes the
ubus object `luci.airoha-fttr` with `overview` and `redetect`. `overview` uses
`caps` from `docs/COMMON_CONTRACT.md`; `redetect` executes
`/usr/libexec/airoha-fttr-detect`.

## Validation

Static validation only: JSON parse, `node --check` for the view, `ucc -o` with
`dynlink=uci` for the ucode backend and detector, `sh -n` for the init and
uci-defaults scripts, `msgfmt -c` and `po2lmo` for the catalog. The boot
detection and LuCI menu hiding were not executed on a real OpenWrt target.
