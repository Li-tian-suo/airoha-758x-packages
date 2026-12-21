<!-- SPDX-License-Identifier: GPL-2.0-only -->
# airoha-packages — Open SoC Enablement Stack

Clean-room out-of-tree feed for **Airoha AN7581 / AN7583 / AN7552** on Linux
6.18+ OpenWrt and ImmortalWrt. The authoritative architecture and hardware
contract is `AIROHA_OPEN_SOC_ENABLEMENT_SPEC.md` in the workspace root.

The feed owns the NPU firmware and micro-applications, the dataplane kernel
modules, xPON control, hardware crypto, Rust OMCI, C OAM/diagnostics and the
bilingual LuCI cockpit. The mainline tree only receives a thin patch series
that fixes known NPU/PPE/PCS defects and exports a read-only SoC bus handle.

## Clean-room boundary

- No vendor implementation code is copied. The vendor SDK is used only to
  confirm register offsets, bit positions, and hardware sequences; every
  source file is written from a blank file with an SPDX identifier.
- Register access goes through `airoha-soc-specs/include/*.h`. Offsets found
  during the work are recorded with their SDK evidence in
  [HARDWARE_NOTES.md](docs/HARDWARE_NOTES.md) and added there.
- Private vendor hook symbols, user-space raw MMIO access, and forced
  system-reset writes are forbidden and scanned by
  [check_cleanroom.sh](scripts/check_cleanroom.sh).
- No empty micro-apps or fake-success stubs: an unsupported hardware path must
  return an explicit error.

## Layout

| Path | Contents |
| --- | --- |
| `airoha-soc-specs/` | C11 hardware truth headers, Generic Netlink UAPI, bus/PPE/PHY contracts |
| `host-patches/` | Linux 6.18 thin patch series and `apply-host-patches.sh` |
| `airoha-npu-firmware/` | RV32IMAC multi-hart microkernel and DBA / tunnel / M2U / SQM (DualPI2 L4S) / TR-471 / WFO plugins |
| `airoha-npu-wfo/` | Kite/Eagle RRO/WED descriptor plugin and mt76-facing kernel glue |
| `airoha-dataplane-core/` | `kmod-airoha-npu`, `kmod-airoha-ifc-qos`, `kmod-airoha-ppe-ext` |
| `airoha-crypto-eip93/` | `kmod-airoha-eip93` Linux Crypto API driver |
| `airoha-fxs/` | Zero-blob `kmod-airoha-en7581-fxs` (Si32192 ROM DSP), `airoha-fxs-tools`, `airoha-fxs-h248` (`fxs-h248d`), `airoha-fxs-sip` (`fxs-sipd`), and `airoha-fxs-v90d` (`fxs-v90d`) |
| `airoha-xpon-drv/` | `kmod-airoha-bosa`, `kmod-airoha-pon-phy`, `kmod-airoha-xpon` |
| `airoha-pon-control/` | Rust `airoha-omcid`, C11 `airoha-oamd` and `airoha-soc-ctl` |
| `luci-app-airoha-*` | PON, NPU, QoS, IPTV, multi-WAN, PON bridge and FTTR cockpits |
| `tools/` | Portable traffic generator used by the torture self-test |
| `tests/`, `scripts/` | ABI tests, clean-room gate and validation harnesses |

## Build and verify

```sh
bash scripts/check_cleanroom.sh
make -C airoha-npu-firmware SOC=AN7581 WIFI=NOWIFI
make -C airoha-npu-firmware SOC=AN7583 WIFI=MT7992
make -C airoha-npu-firmware SOC=AN7552 WIFI=NOWIFI
```

The firmware build requires `riscv64-unknown-elf-gcc`; each `npu_rv32.bin`
must remain below 48 KiB. The Rust target `aarch64-unknown-linux-musl` is used
for the user-space build checks.

Host patch dry run:

```sh
bash host-patches/apply-host-patches.sh --check \
	--target /path/to/linux-6.18-openwrt-airoha
```

The script is idempotent: it prints `apply` or `skip` per patch, never modifies
files during `--check`, and supports `--reverse`. See
[host-patches/README.md](host-patches/README.md) for the baseline used.

Userspace:

```sh
cd airoha-pon-control/airoha-omcid && cargo test
gcc -std=c11 -Wall -Wextra -Werror tools/airoha-flowgen.c -o airoha-flowgen
```

Kernel modules carry their Kbuild files and OpenWrt package Makefiles. A
matching 6.18 Airoha build tree is required for a real module build; host
header syntax checks are only a first pass.

## OpenWrt feed

```sh
echo 'src-link airoha /absolute/path/to/airoha-packages' >> feeds.conf
./scripts/feeds update airoha
./scripts/feeds install -a -p airoha
```

Every package is guarded by `@TARGET_airoha`. The LuCI packages use native
JavaScript views and rpcd ucode; they need no Node.js build and do not patch
`feeds/luci`.

## Hardware validation status

Compile-time and host-side tests prove structure, ABI, and algorithm behavior.
They do not prove silicon behavior. The repository was developed without an
AN7581/AN7583/AN7552 board, so the M2–M4 tests remain hardware bring-up
gates. The unresolved source ambiguities and the exact evidence are recorded
in [HARDWARE_NOTES.md](docs/HARDWARE_NOTES.md). Results from a build session
are recorded in [docs/VALIDATION_REPORT.md](docs/VALIDATION_REPORT.md).

## Licences

Kernel modules: `GPL-2.0-only`. Hardware headers and RV32 firmware:
`GPL-2.0-only OR MIT`. User space, scripts and LuCI: `GPL-2.0-only`. Individual
files carry the SPDX identifier that applies to them.