<!-- SPDX-License-Identifier: GPL-2.0-only -->
# airoha-fxs — Clean-Room Zero-Blob FXS/POTS Voice & 56k Stack

Complete pure `GPL-2.0-only`, zero-binary-blob FXS/POTS telephony stack for
**Airoha EN7581 / AN7581** gateways (validated against **Brightspeed / Gemtek XG2010G**
populated with a single `Si32192-A-FM1` SLIC over EN7581 PCM1 + ISI-SPI).

## Packages

| Package | Path | Binary / Module | UCI Config | Purpose |
|---|---|---|---|---|
| `kmod-airoha-en7581-fxs` | `airoha-fxs/airoha-en7581-fxs/` | `airoha-en7581-fxs.ko` | — | Zero-blob EN7581 PCM1 Gen2 DMA + ISI-SPI + Si32192 ROM DSP driver (`/dev/fxs0`, `/sys/class/fxs/fxs0/`, Bell 202 Type-I CID via `ring_cid`, optional ALSA & `fxs0` LED trigger) |
| `airoha-fxs-tools` | `airoha-fxs/airoha-en7581-fxs/` | `/usr/sbin/airoha-fxs-ctl` | — | Userspace diagnostics CLI (status, hook monitor, ring/tone/AC profile, PCM digital loopback test, register snapshot) |
| `airoha-fxs-h248` | `airoha-fxs/airoha-fxs-h248/` | `/usr/bin/fxs-h248d` | `/etc/config/airoha_h248` | Pure-C11 H.248.1 / MEGACO (RFC 3525) Media Gateway daemon with G.711 PCMA/PCMU RTP, Goertzel DTMF, backup MGC failover, and strict source validation |
| `airoha-fxs-sip` | `airoha-fxs/airoha-fxs-sip/` | `/usr/bin/fxs-sipd` | `/etc/config/airoha_sip` | Pure-C11 single-line SIP/UDP User Agent with Digest MD5, 100rel/PRACK, RFC 4733 DTMF, Bell 202 Type-I Caller ID (`ring_cid`), and G.711 RTP |
| `airoha-fxs-v90d` | `airoha-fxs/airoha-fxs-v90d/` | `/usr/bin/fxs-v90d` | `/etc/config/airoha_fxs_v90d` | Optional retro 56k V.92/V.90/V.34 dial-up PPP answering server powered by `libv90modem` with built-in Web Audio/WAV live monitor (`:8056`) |

## Shared `/dev/fxs0` Exclusivity & Runtime Contract

All three daemons (`fxs-h248d`, `fxs-sipd`, `fxs-v90d`) are disabled in UCI by
default and enforce mutual exclusion on `/dev/fxs0` using:

- Runtime directory: `/var/run/airoha-fxs` (`0700`)
- Exclusive lockfile: `/var/run/airoha-fxs/fxs0.lock` (`flock(LOCK_EX | LOCK_NB)`)
- Sysfs control handover: daemons write `0` to `/sys/class/fxs/fxs0/auto_mode`
  while active and restore `auto_mode=1` + `state=standby` on clean exit.
- Hardware contract headers live in `airoha-soc-specs/include/`
  (`airoha_en7581_pcm_hw.h`, `si3219x_hw.h`) and are statically verified by
  `tests/verify_abi.c` under `scripts/check_cleanroom.sh`.
