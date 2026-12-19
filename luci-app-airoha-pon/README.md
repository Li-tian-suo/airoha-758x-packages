<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-pon

Native LuCI (JavaScript view + rpcd/ucode backend) cockpit for the Airoha xPON
line on AN7581 / AN7583 / AN7552 OpenWrt targets.

## Features

- xPON line protocol switch (`xpon set-mode 0..6`: off, GPON, XG-PON, XGS-PON,
  EPON 1G, 10G-EPON asymmetric, 10G-EPON symmetric).
- PON authentication editor (LOID, password, 16 hex digit serial number,
  registration ID, vendor). The configured password is never returned to the
  browser; an empty password field keeps the current password.
- Optical module (A2h DDMI) dashboard polled every 5 seconds: TX power, RX
  power, temperature, voltage, bias current and TX disable state, with a TX
  disable/enable control.
- PPE offload overview (PPE entries, SRAM/DRAM entries and usage, unbind age,
  PPE2 presence).
- T-CONT table (T-CONT id, GEM/LLID, outer VID, validity, TX/RX packets and
  bytes) and a session-local log of observed line state transitions.
- Explicit `unavailable` rendering when `airoha-soc-ctl` is missing or a
  sub-command fails.

## Backend contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-pon` exposes the ubus
object `luci.airoha-pon` with the methods `overview`, `optical`, `setMode`,
`setAuth` and `setTxDisable`. It invokes `airoha-soc-ctl --json ...` exactly as
described in `docs/COMMON_CONTRACT.md` (read commands: `caps`, `xpon state`,
`xpon auth`, `xpon tconts`, `xpon bosa`, `ppe overview`) and normalises the
JSON response.

Accepted response keys are aligned with the Generic Netlink attribute names in
`airoha-soc-specs/include/airoha_netlink_uapi.h`:

- `xpon state`: `mode` (0..6 or name), `line_state` (0|1|2 or string),
  `ploam_state`, `netdev`.
- `xpon auth`: `loid`, `password` (redacted), `serial_number` (string or 8-byte
  array), `reg_id`, `vendor`, `auth_valid`.
- `xpon tconts`: array (or object containing `tconts`) of records with
  `tcont`, `gem_or_llid`, `outer_vid`, `valid`, `tx_packets`, `tx_bytes`,
  `rx_packets`, `rx_bytes`.
- `xpon bosa`: `vendor`/`bosa_vendor`, `temperature_mc`/`temperature_c`,
  `voltage_mv`/`voltage_v`, `bias_ua`/`bias_ma`, `tx_power_uw`/`tx_power_dbm`,
  `rx_power_uw`/`rx_power_dbm`, `tx_disable`. Bare `tx_power`/`rx_power` values
  below 100 are treated as dBm, values of 100 and above as µW.
- `ppe overview`: the exact contract shape
  `{"ppe1_present":true,"ppe2_present":true,"entries":0,"sram_entries":8192,
  "dram_entries":57344,"unbind_age":3}`; `ppe2_entries`, `sram_usage`,
  `dram_usage` and `total_entries` are optional extras.
- `caps`: `chip_family`, `chip_revision`, `hart_count`, `has_ppe2`,
  `has_fttr_olt`, `driver_abi`.

Errors (non-zero exit status, invalid JSON or an `{"ok":false}` answer to a
control command) are surfaced in the view; no synthetic values are rendered.

## Validation

Only static validation was performed while writing this package: JSON parse,
`node --check` for the view, `ucc -o` for the ucode backend, `msgfmt -c` and
`po2lmo` for the catalog. The view was not exercised in a browser against real
hardware or a real `airoha-soc-ctl` binary.
