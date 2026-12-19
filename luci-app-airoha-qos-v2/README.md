<!-- SPDX-License-Identifier: GPL-2.0-only -->
# luci-app-airoha-qos-v2

Native LuCI cockpit (JavaScript view + rpcd/ucode backend) for the Airoha IFC
classifier, first-packet DPI and QDMA QoS v2 engine.

## Features

- IFC 64-slot hardware audit visualisation: 8x8 grid of all 64 IFC counter
  slots from `airoha-soc-ctl --json ifc counters`, intensity coloured by the
  real hit count (data-driven classes, never positional colouring), with a
  summary of active slots, total hits, packets and bytes. Slots 0 to 7 are
  marked as the hardware control-plane cage.
- First-packet DPI application rate limiting: add/update and delete rules
  through `qos set-dpi --app NAME --rate KBPS --dscp N` and
  `qos del-dpi --app NAME`.
  The CLI contract defines no DPI rule readback command, so the rule table
  shows the rules applied from this panel, persisted in
  `/etc/airoha-qos-v2/dpi.json`; it is not a full mirror of rules configured
  by other tools.
- QDMA 32x8 weights and shaping hot adjustment: 32 channel rows by 8 queue
  columns heat map from `qdma queues`, plus live weight (`qos set-wrr
  --channel CH --queue Q --weight W`) and shaper (`qos set-shaper --channel CH
  --queue Q --rate BPS`) controls.
- Explicit `unavailable` rendering when `airoha-soc-ctl` is missing, fails or
  returns invalid JSON.

## Backend contract

The rpcd ucode plugin `/usr/share/rpcd/ucode/luci.airoha-qos-v2` exposes the
ubus object `luci.airoha-qos-v2` with the methods `overview`, `setDpi`,
`delDpi`, `setWrr` and `setShaper`. It invokes `airoha-soc-ctl --json ...` as
documented in `docs/COMMON_CONTRACT.md`.

Expected CLI shapes:

- `ifc counters`: `{"counters":[{"slot":0,"packets":0,"bytes":0,"hits":0}]}`
  (a bare array is accepted too).
- `qdma queues`: a bare array of channel/queue records or an object with a
  `queues` array. Both flat records (`channel`, `queue`, `weight`,
  `shaper_bps`, `packets`, `bytes`) and channel records containing a nested
  `queues` array are accepted. For a flat 256-entry array without explicit
  channel/queue fields the index is mapped as `channel = index / 8`,
  `queue = index % 8`.

## Validation

Static validation only: JSON parse, `node --check` for the view, `ucc -o` for
the ucode backend, `msgfmt -c` and `po2lmo` for the catalog. The DPI
persistence path was exercised against a test double CLI on the host; the view
was not exercised in a browser against real hardware.
