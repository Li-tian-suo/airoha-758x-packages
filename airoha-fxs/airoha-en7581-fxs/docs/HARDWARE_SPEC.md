<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Airoha EN7581 / AN7581 (Gemtek XG2010G) Blob-Free FXS Driver — Clean-Room Hardware & Software Specification

## 1. Purpose & Clean-Room Requirements

This document specifies the complete hardware register interface, bus protocol, electrical/DSP calibration parameters, and Linux kernel/userspace software contract for a **100% clean-room, pure GPL-2.0-only, zero-binary-blob** FXS/POTS telephone driver targeting the **Airoha EN7581 / AN7581** SoC on the **Brightspeed / Gemtek XG2010G** optical gateway.

### Mandatory Licensing & Hygiene Invariants
1. **Zero binary blobs / zero firmware files**: No `.fw`, `.bin`, `.img`, or proprietary DSP patch images. The Si32192-A-FM1 SLIC runs directly on its built-in silicon ROM DSP (`JMPEN = 0`) using the documented ROM soft-start erratum workaround.
2. **Zero proprietary SDK code**: Every source and header file must be authored from scratch with an explicit SPDX header (`SPDX-License-Identifier: GPL-2.0-only` for `.c`/scripts/Makefiles; `SPDX-License-Identifier: GPL-2.0-only OR MIT` for pure hardware register headers).
3. **Zero forbidden symbols or hacks**: Never reference private vendor kernel hooks, never use raw userspace MMIO memory-device access, never write forbidden whole-SoC step-reset magic values, and never use unbounded busy-wait loops in MMIO polling (all verified automatically by `scripts/check_cleanroom.sh`).
4. **Board Hardware Topology**: The XG2010G has **one** physical Skyworks/Silicon Labs `Si32192-A-FM1` SLIC connected to the EN7581 PCM1 / ISI-SPI interface; the two RJ11 jacks on the enclosure are wired in parallel to that single analog line. Therefore, the driver exposes **one** logical FXS endpoint (`/dev/fxs0`, ALSA `hw:0,0` when `CONFIG_SND_PCM` is enabled, `/sys/class/fxs/fxs0/`).

---

## 2. EN7581 / AN7581 Hardware Register Map

### 2.1 System Control Units (SCU & CHIP_SCU)

| Block | Physical Base | Register Offset | Name | Description / Required Value |
|---|---|---|---|---|
| `SCU` (`airoha,en7581-scu`) | `0x1fb00000` | `0x0094` | `SCU_VOIP_BUS_MODE` | Bits `[3:0]` select serial SLIC bus wrapper mode. Clear `[3:0]` and write `0xf` for ISI mode (`0x5` is ZSI/CSI mode). |
| `SCU` | `0x1fb00000` | `0x0834` | `SCU_RST_CTRL1` | Active-high software reset control bits: `BIT(0)` = PCM1 ISI reset; `BIT(4)` = ISI-SPI wrapper reset; `BIT(11)` = PCM1 engine soft reset; `BIT(17)` = PCM2 ISI reset. |
| `CHIP_SCU` (`airoha,en7581-chip-scu`) | `0x1fa20000` | `0x01d0` | `CHIP_SCU_VOIP_PINMUX` | Companion PCM/ISI pinmux register. Set `0x00000c01` (`BIT(0) \| BIT(10) \| BIT(11)`). |
| `CHIP_SCU` | `0x1fa20000` | `0x0218` | `CHIP_SCU_VOIP_CLKSRC` | PCM/SPI clock-source and pad routing register. Update mask `0x003f3300`, target value `0x00031000` (preserves `pcm_spi` + `pcm_spi_cs1` mux bits `0x00030000` and enables PCM1 ISI route `BIT(12)`). |

> **Critical Hardware Constraint**: Do NOT clear bits `0x00030000` in `CHIP_SCU + 0x0218` or bit `0` in `CHIP_SCU + 0x01d0`; clearing them disconnects the PCM-SPI / CS1 pads and causes SLIC reads to return `0x00`. Always update `0x0218` with mask `0x003f3300` -> value `0x00031000`, and `0x01d0` with mask `0x00000c01` -> value `0x00000c01`.

### 2.2 ISI-SPI Wrapper Controller (`0x1fbd1000`, size `0x1000`)

The EN7581 exposes an integrated byte-oriented ISI serial wrapper at `0x1fbd1000` sharing the PCM1 clock domain:

| Offset | Name | Width | Semantics |
|---|---|---|---|
| `0x04` | `ISI_TX_DATA` | 32-bit (low 8 bits used) | Write one command or data byte (`val & 0xff`) to initiate an 8-bit serial TX transfer. |
| `0x08` | `ISI_CTRL_STAT` | 32-bit | `BIT(0)` (`0x01`, W): Kick one 8-bit serial RX read.<br>`BIT(1)` (`0x02`, R/W1C): TX transfer complete status; write `reg \| BIT(1)` to clear.<br>`BIT(2)` (`0x04`, R/W1C): RX transfer complete status; write `reg \| BIT(2)` to clear. |
| `0x0c` | `ISI_RX_DATA` | 32-bit (low 8 bits used) | Read received byte (`val & 0xff`) after `BIT(2)` in `ISI_CTRL_STAT` asserts. |
| `0x10` | `ISI_WRAPPER_CFG` | 32-bit | Wrapper enable / timing configuration. OR with `0x19` (`BIT(0) \| BIT(3) \| BIT(4)`) during init. |
| `0x14` | `ISI_CHAN_SEL` | 32-bit | Physical ISI channel selector (`0` for primary device). Do NOT write per-transfer unless explicitly enabled via diagnostic module parameter (`legacy_chan_sel = false` by default). |

#### ISI Bring-Up Sequence
1. Apply `CHIP_SCU` pinmux/clock routing (`0x0218` mask `0x003f3300` -> `0x00031000`; `0x01d0` mask `0x00000c01` -> `0x00000c01`) and request optional DT `pinctrl` default state (`pcm_spi`, `pcm_spi_cs1`).
2. Configure `SCU + 0x0094`: `(read & ~0x0fu) | 0x0fu` (ISI mode; `0x05u` is ZSI/CSI).
3. Pulse resets in `SCU + 0x0834` (each pulse: set bit, `usleep_range(5000, 6000)`, clear bit, `usleep_range(5000, 6000)`):
   - First `BIT(4)` (SPI wrapper reset)
   - Second `BIT(0)` (PCM1 ISI reset)
4. Enable ISI wrapper: `ISI_WRAPPER_CFG (0x10) |= 0x19u`.
5. **Bring up PCM1 interface clocks (`PCLK` = 2.048 MHz, `FSYNC` = 8 kHz) BEFORE probing the Si32192 over ISI**, because the Si32192 ISI slave only responds once PCM1 clocks are running.

#### ISI Byte Transfer Protocol (with Bounded Timeouts)
- **Write byte `b`**:
  1. `writel(b, base + 0x04)`.
  2. Poll `readl(base + 0x08)` every ~2 us (e.g., `readl_poll_timeout_atomic` or bounded loop up to 2 ms) until `BIT(1)` is set. Return `-ETIMEDOUT` on expiry.
  3. Clear completion flag: `writel(val | BIT(1), base + 0x08)`.
- **Read byte -> `*out`**:
  1. Kick RX: `writel(readl(base + 0x08) | BIT(0), base + 0x08)`.
  2. Poll `readl(base + 0x08)` every ~2 us up to 2 ms until `BIT(2)` is set. Return `-ETIMEDOUT` on expiry.
  3. `*out = (u8)(readl(base + 0x0c) & 0xffu)`.
  4. Clear completion flag: `writel(val | BIT(2), base + 0x08)`.
- All ISI transactions must be serialized under a mutex (`slic_lock`).

### 2.3 EN7581 PCM1 / TDM DMA Engine (`0x1fbd0000`, size `0x1000`, IRQ `GIC_SPI 27`)

#### Register Map

| Offset | Name | Writable Mask | Reset Value | Description |
|---|---|---|---|---|
| `0x00` | `PCM_IFACE_CTRL` | `0x1f7f1f1f` | `0x0500040a` | PCM interface control. Key bits:<br>- `BITS[30:28]`: probe/mode field<br>- `BIT(26)`: `CFG_VALID` (clear -> wait ~500 us -> set to commit config & start PCLK/FSYNC)<br>- `BIT(25)`: internal PCM digital loopback<br>- `BIT(24)`: legacy soft reset bit (on EN7581 use `SCU + 0x834 BIT(11)` instead)<br>- `BITS[22:18]`: slot/frame config<br>- `BIT(17)`: **MUST BE `0` on EN7581** (setting bit 17 causes PCM RX to capture all-zero silence!)<br>- `BIT(16)`: `1`<br>- `BIT(12)`: 1-PCLK bit delay (`1` = enabled)<br>- `BITS[9:8]`: frame sync mode (`0x3`)<br>- `BIT(4)`: `0` = master mode<br>- `BITS[3:1]`: PCLK rate (`0x3` -> 2.048 MHz)<br>- `BIT(0)`: clock edge (`0`)<br>Validated XG2010G operating value: **`0xf5051306`** (effective writable bits `0x15051306`). |
| `0x04..0x10` | `PCM_TX_SLOT0..3` | `0x13ff13ff` | `0x00080000`..`0x00380030` | TX timeslot configuration for channels 0..7 (2 channels per register). |
| `0x14..0x20` | `PCM_RX_SLOT0..3` | `0x13ff13ff` | `0x00080000`..`0x00380030` | RX timeslot configuration for channels 0..7 (2 channels per register). |
| `0x24` | `PCM_ISR` | `0x000007ff` | `0x00000000` | Interrupt status (11 bits valid: `GENMASK(10, 0)`).<br>- `BIT(2)`: TX desc done<br>- `BIT(3)`: RX desc done<br>- `BIT(4)`: TX end of ring<br>- `BIT(5)`: RX end of ring<br>- `BIT(6)`: TX underrun<br>- `BIT(7)`: RX overrun<br>- `BIT(8)`: AHB bus error<br>- `BITS[10:6]`: error mask (`0x7c0`)<br>Read returns active status; write back `status` to acknowledge if non-zero (safe across R/C and W1C). |
| `0x28` | `PCM_IMR` | `0x000007ff` | `0x00000000` | Interrupt enable mask (11 bits valid; enable `GENMASK(10, 2)` = `0x07fc` or RX/TX done + errors). |
| `0x2c` | `PCM_TX_POLL` | `0xffffffff` | `0x00000000` | Write `1` to kick TX DMA descriptor polling. |
| `0x30` | `PCM_RX_POLL` | `0xffffffff` | `0x00000000` | Write `1` to kick RX DMA descriptor polling. |
| `0x34` | `PCM_TX_DESC_BASE` | `0xffffffff` | `0x00000000` | 32-bit DMA physical base address of TX descriptor ring. |
| `0x38` | `PCM_RX_DESC_BASE` | `0xffffffff` | `0x00000000` | 32-bit DMA physical base address of RX descriptor ring. |
| `0x3c` | `PCM_RING_CFG` | `0x000000ff` | `0x000000c0` | Ring size and descriptor stride (`(desc_words << 4) \| ring_count`). **MUST be programmed to `0x3f`** (`3` words = 12-byte stride, `15` descriptors). Reset value `0xc0` leaves RX OWN permanently stuck. |
| `0x40` | `PCM_DMA_CTRL` | `0x0000000f` (plus `[31:24]` CH mask) | `0x0f000000` | `BIT(0)`: TX DMA enable.<br>`BIT(1)`: RX DMA enable.<br>`BITS[31:24]`: DMA channel mask (`0x01` for single channel 0). |
| `0x48..0x74` | `PCM_TX_SLOT4..15` | `0x13ff13ff` | `0x00480040`.. | Extended TX timeslots (ch 8..31). |
| `0x78..0xa4` | `PCM_RX_SLOT4..15` | `0x13ff13ff` | `0x00480040`.. | Extended RX timeslots (ch 8..31). |
| `0xac` | `PCM_CHAN_ENABLE` | `0x0000000f` | `0x0000000f` | Gen2 per-channel enable bitmask (`0x01` for channel 0). |

#### Timeslot Encoding (`PCM_TX_SLOTn` / `PCM_RX_SLOTn`)
Each 32-bit register configures two adjacent channels (`2n` in low halfword, `2n+1` in high halfword):
- Even channel (`2n`): `BITS[9:0]` = bit offset in 8 kHz frame; `BIT(12)` = `1` for 16-bit linear, `0` for 8-bit.
- Odd channel (`2n+1`): `BITS[25:16]` = bit offset in 8 kHz frame; `BIT(28)` = `1` for 16-bit linear, `0` for 8-bit.
- Default XG2010G 16-bit linear table (CH0 starting at bit 0, 16-bit wide):
  - `SLOT0` = `0x10101000` (CH0 @ bit 0, CH1 @ bit 16)
  - `SLOT1` = `0x10301020` (CH2 @ bit 32, CH3 @ bit 48)
  - `SLOT2` = `0x10501040` (CH4 @ bit 64, CH5 @ bit 80)
  - `SLOT3` = `0x10701060` (CH6 @ bit 96, CH7 @ bit 112)

#### Gen2 DMA Descriptor Format (EN7581, 12 bytes, 15 descriptors per ring)
```c
struct en7581_pcm_desc {
    __le32 status;    /* BIT(31) = OWN (1=DMA owns, 0=CPU owns), BITS[9:0] = sample count (80 = 10ms) */
    __le32 ch_valid;  /* Channel valid bitmask (0x00000001 for channel 0) */
    __le32 buf_addr;  /* Full 32-bit DMA physical address of frame buffer */
};
```
- **Static ABI checks**: `sizeof(struct en7581_pcm_desc) == 12`, `RING_COUNT == 15`, `RING_CFG == 0x3f`, `FRAME_SAMPLES == 80` (10 ms @ 8 kHz = 160 bytes of 16-bit linear `S16_LE` samples per channel).
- **2 GiB DRAM Safety (CRITICAL)**: EN7581 DRAM resides at `0x80000000..0xbfffffff` (1 GiB) or `0x80000000..0xffffffff` (2 GiB). Set `dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32))` and pass the **full 32-bit `dma_addr_t`** (`(u32)dma_addr`) into `PCM_TX_DESC_BASE`, `PCM_RX_DESC_BASE`, and `desc->buf_addr`. **NEVER** mask with `0x3fffffff` (which corrupts bit 30 on 2 GiB boards!). Validate `(dma_addr & ~0xffffffffULL) == 0`.
- **Buffer Stride**: Allocate coherent TX/RX frame slabs with per-descriptor stride `8 * 160 = 1280` bytes (aligned to cache line / 64 bytes) so channel `c` of descriptor `d` is safely at `d * 1280 + c * 160` (for single-channel `ch_valid = 0x01`, channel 0 occupies bytes `0..159` of each descriptor buffer).
- **Sample Format**: Native little-endian 16-bit signed linear PCM (`S16_LE`, 8000 Hz, mono). Provide an optional `swap_samples` boolean module parameter (default `false`) in case a board variant requires adjacent 16-bit sample-pair swapping.
- **PCM Soft Reset & Interface Preservation**:
  - Soft reset via `SCU + 0x0834` `BIT(11)`: clear `BIT(11)`, `udelay(500)`, set `BIT(11)`, `udelay(500)`, clear `BIT(11)`, `udelay(500)`.
  - Configure `PCM_TX_SLOT0..3`, `PCM_RX_SLOT0..3`, write `PCM_IFACE_CTRL` with `CFG_VALID` (`BIT(26)`) cleared (`iface_ctrl & ~BIT(26)`), `udelay(500)`, then write `iface_ctrl | BIT(26)` to commit and start PCLK/FSYNC.
  - **CRITICAL**: Once PCLK/FSYNC is running (`iface_started = true`), keep the PCM interface clock running so ISI-SPI control to the Si32192 stays alive continuously! Starting/stopping DMA rings must only toggle `PCM_DMA_CTRL` (`TX_EN | RX_EN`), `PCM_IMR`, and ring pointers — NEVER pulse `SCU + 0x834 BIT(11)` or clear `CFG_VALID` while the SLIC is live.

---

## 3. Si32192-A-FM1 SLIC Hardware & Zero-Blob ROM DSP Specification

### 3.1 Wire Protocol over EN7581 ISI-SPI
- **Write direct register**: send 3 bytes via ISI TX:
  - Byte 0: control byte `0x20 | ((ch & 1) << 4)` (`0x20` for ch 0; `0xa0` for broadcast)
  - Byte 1: `reg` (`0x00..0x7f`)
  - Byte 2: `val` (`0x00..0xff`)
- **Read direct register**: send 2 bytes via ISI TX, read 1 byte via ISI RX:
  - TX Byte 0: `0x60 | ((ch & 1) << 4)` (`0x60` for ch 0)
  - TX Byte 1: `reg`
  - RX Byte 0: returned register value
- **29-bit Indirect RAM Access (11-bit address `0x000..0x7ff`)**:
  - Poll `RAMSTAT` (reg `0x04`) `BIT(0)` until clear (10 us intervals, up to 20 ms timeout).
  - **Write RAM(`addr`, `val`)**:
    1. Wait `RAMSTAT` idle.
    2. `REG 0x05` (`RAM_ADDR_HI`) = `(addr >> 3) & 0xe0`
    3. `REG 0x06` (`RAM_DATA_B0`) = `(val << 3) & 0xf8`
    4. `REG 0x07` (`RAM_DATA_B1`) = `(val >> 5) & 0xff`
    5. `REG 0x08` (`RAM_DATA_B2`) = `(val >> 13) & 0xff`
    6. `REG 0x09` (`RAM_DATA_B3`) = `(val >> 21) & 0xff`
    7. `REG 0x0a` (`RAM_ADDR_LO`) = `addr & 0xff` (triggers write)
    8. Wait `RAMSTAT` idle.
  - **Read RAM(`addr`)**:
    1. Wait `RAMSTAT` idle.
    2. `REG 0x05` = `(addr >> 3) & 0xe0`
    3. `REG 0x0a` = `addr & 0xff` (triggers read)
    4. Wait `RAMSTAT` idle.
    5. Read `b0..b3` from `REG 0x06..0x09`.
    6. Result (29-bit unsigned): `((u32)b0 >> 3) | ((u32)b1 << 5) | ((u32)b2 << 13) | ((u32)b3 << 21)`.
    7. Sign-extend 29-bit to `s32`: `((s32)(raw << 3)) >> 3`.

### 3.2 Direct Register Map (Si32192)

| Reg | Name | Function |
|---|---|---|
| `0x00` | `ID` | Chip ID: `part = (id >> 3) & 0x07` (`4`=Si32194, `5`=Si32192, `6`=Si32195, `7`=Si32193); `rev = id & 0x07` (`2`=Rev A; XG2010G reads `0xaa` or `0x2a` with `part=5, rev=2`). |
| `0x01` | `RESET` | Software reset |
| `0x03` | `MSTRSTAT` | Master status. Write `0xff` to clear, read back: `0x1f` (bits `[4:0]` set) or `0xff` indicates PCLK/FSYNC/PLL lock; specifically check `(val & 0x1f) == 0x1f`! (Note: XG2010G ISI has been observed reading `0x1f` or `0xff` depending on upper status bits, so checking `(val & 0x1f) == 0x1f` handles both cleanly.) |
| `0x04` | `RAMSTAT` | `BIT(0)` = RAM busy |
| `0x05..0x0a` | `RAM_ADDR_HI`, `RAM_DATA_B0..B3`, `RAM_ADDR_LO` | Indirect RAM window |
| `0x0b` | `PCMMODE` | `BITS[1:0]` = format (`0x3` = 16-bit linear), `BIT(4)` = `PCM_EN`, `BIT(5)` = tri-state (`0x23` before start, `0x33` enabled) |
| `0x0c..0x0d` | `PCMTXLO`, `PCMTXHI` | TX (SLIC->SoC capture) start PCLK bit offset `[9:0]`; `PCMTXHI BIT(4)` = `tx_edge` (keep `0` = rising PCLK edge). |
| `0x0e..0x0f` | `PCMRXLO`, `PCMRXHI` | RX (SoC->SLIC playback) start PCLK bit offset `[9:0]` (preserve upper bits `[7:2]` of `PCMRXHI`). |
| `0x11..0x15` | `IRQ0..IRQ4` | Interrupt status latches (read clears) |
| `0x16..0x19` | `IRQEN1..IRQEN4` | Interrupt enables (`IRQEN2 BIT(1)` = loop closure / hook change; Si32192 has NO hardware DTMF decoder so do NOT enable `IRQEN2 BIT(4)`). |
| `0x1a..0x1d` | `CALR0..CALR3` | Calibration control; `CALR3 BIT(7)` = start / busy (polls to 0 on completion). |
| `0x1e` | `LINEFEED` | Low nibble `[3:0]`: `0`=OPEN, `1`=FWD_ACTIVE, `2`=FWD_OHT (standby / on-hook tx), `3`=TIP_OPEN, `4`=RINGING, `5`=REV_ACTIVE, `6`=REV_OHT, `7`=RING_OPEN. High nibble `[7:4]` = actual hardware state (`0x40` = mid zero-crossing ring exit). |
| `0x22` | `LCRRTP` | Loop closure / ring trip real-time status: `BIT(1)` (`0x02`) = off-hook (loop closure detected), `BIT(0)` (`0x01`) = ring trip detected. |
| `0x26..0x2a` | `RINGCON`, `RINGTALO/HI`, `RINGTILO/HI` | Ringing cadence control (`RINGCON = 0x80` disables hardware cadence so kernel software controls cadence cleanly; `TALO=0x80, TAHI=0x3e, TILO=0x00, TIHI=0x7d`). |
| `0x2b` | `LOOPBACK` | `BIT(0)` = PCM digital loopback (TX->RX inside SLIC DSP for bit-exact self-test!). |
| `0x2c` | `DIGCON` | `BITS[3:2]` = wideband control (clear for 8 kHz narrowband), `BIT(4)` = HPF bypass (`0` = 200 Hz HPF enabled, `1` = bypassed). |
| `0x2d` | `ZSYNTH_SCALE` | AC impedance synthesis scale byte (`0x59` for 600R flat, `0x8e` for CN PSTN). |
| `0x2e` | `DIAG1` | Set to `0x04` after Calibration Pass 2. |
| `0x2f` | `ENHANCE` | Power-save / enhancement register (`0x00` during cal, `0x10` normal; mask `& 0x07` during converter power-up and LBCal). |
| `0x42` | `USERSTAT` | Set to `0x00` in ring setup. |
| `0x44` | `CLKCON` | Read-modify-write `(val & 0xf9) | 0x60` during general param init. |
| `0x50` | `AUTO` | Auto state transitions (`0x2f` during init, `0x3f` normal; clear `BIT(2)` around non-ringing `LINEFEED` transitions). |
| `0x51` | `JMPEN` | PRAM patch jump enable: **MUST be `0x00`** for zero-blob ROM DSP mode. |
| `0x62` | `EXT98` | Write `0x80` during general param init. |
| `0x7e` | `USERMODE` | User Mode unlock register (`BIT(0) == 1` when unlocked). If `!(val & BIT(0))`, write sequence `{0x02, 0x08, 0x0e, 0x00}` to unlock extended RAM (`>= 0x400`, required for DC-DC registers `0x585..0x663`). |

### 3.3 Key Indirect RAM Addresses

| RAM Addr | Name | Purpose |
|---|---|---|
| `0x0003` | `MADC_VBAT` | Measured VBAT (~1,074,000 counts/V; 5.0 V = `0x0051eb82` counts; `vbat_mv = div_s64((s64)sext29(raw) * 1000, 1074000)`) |
| `0x01c1` | `SCRATCH_TEST` | Scratch RAM word for bus read/write verification (`0x12345678`) |
| `0x0220` | `RXACGAIN` | Receive (SoC->handset playback) AC audio gain |
| `0x0221`, `0x038a` | `TXACGAIN`, `TXACGAIN_SAVE` | Transmit (handset->SoC capture) AC audio gain |
| `0x02ff` | `VBATH_EXPECT` | Target DC-DC battery voltage (`0x03d70a20` ≈ 60.0 V) |
| `0x0300` | `VBATR_EXPECT` | Ringing battery voltage (`0x06666635` ≈ 100.0 V ceiling; `0x054eaec9` ≈ 82.9 V for China 25 Hz 55 Vrms ring) |
| `0x035c` | `IRNG_LIM` | Ringing current limit (`0x006c94d7`) |
| `0x05db` | `HVIC_FAULT` | HVIC thermal/overcurrent fault word |
| `0x0602` | `DCDC_CTRL` | DC-DC state machine (`0x00700000` init, `0x00600000` soft-start, `0x00400000` closed-loop run, `0x00300000` short-circuit shutdown, `0x00900000` graceful shutdown) |
| `0x0604` | `DCDC_SOFTSTART_CFG` | **ROM DSP Erratum Workaround**: must be programmed to **`0x00700000`** immediately after Calibration Pass 1 and before DC-DC soft-start when `JMPEN = 0`! |
| `0x060f` | `DCDC_STATUS` | DC-DC fault/status word (clear to `0` before enabling closed-loop regulation) |
| `0x0611` | `DCDC_POL` | DC-DC polarity (`0x00000000` for ch 0) |
| `0x0613` | `DCDC_CFG613` | `0x00100000` during LCCB bring-up |
| `0x0627` | `DCDC_CFG627` | Read-modify-write `val & 0x07ffffff` during general param init |
| `0x0663` | `DCDC_CFG663` | `0x00000000` during LCCB bring-up |

### 3.4 Verified XG2010G Parameter Tables (Cross-Checked Against Stock XG2010G `LCCB` Hardware)

1. **General & LCCB DC-DC Table (`batType = 0x0c`, VBAT ≈ 60.0 V idle)**:
   ```
   { 0x02f4, 0x0048d15b }, { 0x02f7, 0x07feb800 }, { 0x02fc, 0x00083120 },
   { 0x02ff, 0x03d70a20 }, { 0x0300, 0x06666635 }, { 0x0393, 0x0fff0000 },
   { 0x0394, 0x01999a00 }, { 0x0397, 0x00f00000 }, { 0x0398, 0x00f00000 },
   { 0x03ca, 0x00800000 }, { 0x03cd, 0x00ffffff }, { 0x03ce, 0x00a18937 },
   { 0x03cf, 0x00e49ba5 }, { 0x03ec, 0x01018900 }, { 0x03ed, 0x0080c480 },
   { 0x03ee, 0x00000000 }, { 0x03ef, 0x01a00000 }, { 0x0604, 0x00400000 },
   { 0x0605, 0x00400000 }, { 0x0606, 0x00200000 }, { 0x0607, 0x00400000 },
   { 0x0612, 0x00000000 }, { 0x0618, 0x00200000 }, { 0x0632, 0x00180000 },
   { 0x0633, 0x00100000 }, { 0x0634, 0x012fc000 },
   /* Fixed baseline DSP constants */
   { 0x0215, 0x071eb851 }, { 0x0623, 0x00200000 }, { 0x0201, 0x004eddb9 },
   { 0x0202, 0x000806d6 }, { 0x0204, 0x0010038d }, { 0x0616, 0x00000000 },
   { 0x02c5, 0x00106240 }, { 0x0205, 0x0010059f }, { 0x02c4, 0x000f0000 },
   { 0x02ee, 0x00206280 },
   /* Computed DC-DC switching & supervision limits */
   { 0x060b, 0x00a00000 }, { 0x060a, 0x00500000 }, { 0x0609, 0x00900000 },
   { 0x03c7, 0x03a2e8ba }, { 0x0370, 0x0099999a }, { 0x061d, 0x00c00000 }
   ```
2. **Narrowband 8 kHz Decimator / Interpolator Filter Coefficients**:
   ```
   { 0x0206, 0x03538e80 }, { 0x0207, 0x03538e80 }, { 0x0208, 0x01aa9100 },
   { 0x0209, 0x0216d100 }, { 0x020a, 0x02505400 }, { 0x020b, 0x0216d100 },
   { 0x020c, 0x02cb8100 }, { 0x020d, 0x1d7fa500 }, { 0x020e, 0x02cd9b00 },
   { 0x020f, 0x01276d00 }, { 0x0210, 0x02cd9b00 }, { 0x0211, 0x02335300 },
   { 0x0212, 0x19d5f700 },
   { 0x0226, 0x06a71d00 }, { 0x0227, 0x06a71d00 }, { 0x0228, 0x01aa9100 },
   { 0x0229, 0x0216d100 }, { 0x022a, 0x02505400 }, { 0x022b, 0x0216d100 },
   { 0x022c, 0x02cb8100 }, { 0x022d, 0x1d7fa500 }, { 0x022e, 0x02cd9b00 },
   { 0x022f, 0x01276d00 }, { 0x0230, 0x02cd9b00 }, { 0x0231, 0x02335300 },
   { 0x0232, 0x19d5f700 }
   ```
3. **DC Feed (48.0 V open-circuit, 20.0 mA loop limit)**:
   ```
   { 0x027a, 0x1c8a024c }, { 0x027b, 0x1f909679 }, { 0x027c, 0x0040a0e0 },
   { 0x027e, 0x1d5b21a9 }, { 0x027f, 0x1dd87a3e }, { 0x0280, 0x05a38633 },
   { 0x0281, 0x050d2839 }, { 0x0282, 0x03fe7f0f }, { 0x0283, 0x00b4f3c3 },
   { 0x0284, 0x005d0fa6 }, { 0x0285, 0x002d8d96 }, { 0x0355, 0x005b0afb },
   { 0x0354, 0x006d4060 }, { 0x02bd, 0x00008000 }, { 0x035a, 0x0048d595 },
   { 0x035b, 0x003fbae2 }, { 0x02be, 0x00008000 }, { 0x0356, 0x000f0000 },
   { 0x0357, 0x00080000 }, { 0x0358, 0x00140000 }, { 0x0359, 0x00140000 },
   { 0x02ec, 0x01ba5e35 }, { 0x02f0, 0x0051eb85 }, { 0x02ef, 0x00418937 }
   ```
4. **Ringing Presets**:
   - **China 25 Hz sinusoidal (~55 Vrms / 77.9 Vpk, VBATR = 82.9 V, default)**:
     ```
     { 0x02f3, 0x00040000 }, { 0x034c, 0x07e6c000 }, { 0x034d, 0x0025a3b2 },
     { 0x034e, 0x00000000 }, { 0x034b, 0x00000000 }, { 0x027d, 0x15e5200e },
     { 0x035c, 0x006c94d7 }, { 0x0350, 0x005bb14e }, { 0x034f, 0x0fffffff },
     { 0x0352, 0x00008000 }, { 0x0351, 0x00008000 }, { 0x02f1, 0x0051eb82 },
     { 0x0380, 0x00000000 }, { 0x0300, 0x054eaec9 }, { 0x0398, 0x01893740 },
     { 0x02ed, 0x02a75764 }, { 0x01e2, 0x02a75764 }, { 0x01e3, 0x003126e8 },
     { 0x0618, 0x00200000 }
     ```
   - **US 20 Hz sinusoidal (~50 Vrms, VBATR = 77.5 V, optional)**:
     Same except `0x02f3 = 0x00050000`, `0x034c = 0x07efe000`, `0x034d = 0x001c0afc`, `0x0350 = 0x0068a9b9`, `0x0352 = 0x00006000`, `0x0351 = 0x00006000`, `0x0300 = 0x04f7da57`, `0x02ed = 0x027bed2b`, `0x01e2 = 0x027bed2b`.
5. **AC Impedance Profiles (with ZCAL)**:
   - **600-ohm flat resistive (`ZSYNTH_SCALE = 0x59`)**:
     ```
     { 0x021c, 0x07167066 }, { 0x021d, 0x000cb63d }, { 0x021e, 0x00007656 },
     { 0x021f, 0x1ffdacd7 }, { 0x0220, 0x088e0c58 }, { 0x0221, 0x0121f3f5 },
     { 0x038a, 0x0121f3f5 }, { 0x0222, 0x07ef4fa0 }, { 0x0223, 0x0013f560 },
     { 0x0224, 0x1ffde108 }, { 0x0225, 0x1ffcb440 }, { 0x0233, 0x0027cb00 },
     { 0x0234, 0x1f8a8880 }, { 0x0235, 0x02801180 }, { 0x0236, 0x1f625c80 },
     { 0x0237, 0x0314fb00 }, { 0x0238, 0x1e6b8e80 }, { 0x0239, 0x00c5ff00 },
     { 0x023a, 0x1fc96f00 }, { 0x023b, 0x1ffd1200 }, { 0x023c, 0x00023c00 },
     { 0x023d, 0x0ed29d00 }, { 0x023e, 0x192a9400 }, { 0x028d, 0x00810e00 },
     { 0x028e, 0x1efebe80 }, { 0x028f, 0x00803500 }, { 0x0290, 0x0ff66d00 },
     { 0x0291, 0x18099080 }, { 0x0292, 0x07abe580 }, { 0x0293, 0x18541b00 },
     { 0x0294, 0x0757cb00 }
     ```
   - **China PSTN `200 + 680 || 100nF` (`ZSYNTH_SCALE = 0x8e`)**:
     ```
     { 0x021c, 0x066d1b29 }, { 0x021d, 0x1fcc8de8 }, { 0x021e, 0x0001eabf },
     { 0x021f, 0x1ffd39fc }, { 0x0220, 0x07fffd28 }, { 0x0221, 0x00ef3a54 },
     { 0x038a, 0x00ef3a54 }, { 0x0222, 0x09c28518 }, { 0x0223, 0x1d1fdae0 },
     { 0x0224, 0x0071a1d8 }, { 0x0225, 0x1fdf77e0 }, { 0x0233, 0x1ff15a00 },
     { 0x0234, 0x005c0600 }, { 0x0235, 0x00828200 }, { 0x0236, 0x01b11d00 },
     { 0x0237, 0x027bb800 }, { 0x0238, 0x1ee9f200 }, { 0x0239, 0x028bab80 },
     { 0x023a, 0x1e57be80 }, { 0x023b, 0x01007580 }, { 0x023c, 0x1ef8b780 },
     { 0x023d, 0x0556ee80 }, { 0x023e, 0x028dfb80 }, { 0x028d, 0x014f2c00 },
     { 0x028e, 0x1c7a1180 }, { 0x028f, 0x02369a00 }, { 0x0290, 0x0a138100 },
     { 0x0291, 0x1dea2280 }, { 0x0292, 0x07bb2500 }, { 0x0293, 0x1844db80 },
     { 0x0294, 0x07764980 }
     ```
   - **XG2010G Hardware Audio Level Calibration**:
     Support optional runtime/module-param gain overrides (`rx_acgain` applied to RAM `0x0220` when non-zero; `tx_acgain` applied to RAM `0x0221` & `0x038a` when non-zero; plus `tx_gain_db` / `rx_gain_db` fixed-point integer dB scaling over the active AC profile's nominal `TXACGAIN`/`RXACGAIN`). On XG2010G, hardware-calibrated defaults when using standard handsets are `rx_acgain` overrideable (e.g. `0x05a6703e` for balanced earpiece volume) and capture gain trim (`tx_gain_db` default `0` dB on 600R flat for 56k/wideband unity, or `-13` dB selectable via sysfs/param to prevent handset acoustic echo feedback).
6. **XG2010G PCM Bit-Offset Alignment (Silicon-Verified)**:
   - On EN7581 PCM1 (`PCM_IFACE_CTRL = 0xf5051306`, `BIT(12) = 1` = 1-PCLK bit delay, CH0 at bit 0):
     - **`PCMTX` (capture, SLIC -> SoC)** = **`1`** (`PCMTXLO = 0x01`, `PCMTXHI = 0x00`, `tx_edge = 0`)
     - **`PCMRX` (playback, SoC -> SLIC)** = **`1`** (`PCMRXLO = 0x01`, `PCMRXHI` low bits = `0x00`) — silicon loopback verified 100% bit-exact across all 16 bits including LSB (`tx=0, rx=1` caused a 1-bit left shift / 2× overflow; `tx=0, rx=0` clipped the LSB).
   - Both offsets must be configurable via DT properties (`silabs,pcm-tx-slot-bit`, `silabs,pcm-rx-slot-bit`) and writable/readable module parameters (`tx_slot_bit`, `rx_slot_bit`).

### 3.5 Complete Zero-Blob Si32192 Bring-Up & Shutdown Sequence
1. **Probe (up to 15 retries × 20 ms)**:
   - Read `REG 0x00` (`ID`), verify `id != 0x00 && id != 0xff` and `part` in `{4, 5, 6, 7}` (`5` = Si32192).
   - Bus write/readback test on `REG 0x0d` (`PCMTXHI`): write `0x13`, `msleep(5)`, read back `== 0x13`.
   - Master clock/PLL lock check: write `0xff` to `REG 0x03` (`MSTRSTAT`), read back and verify `(mstr & 0x1f) == 0x1f`.
   - Indirect RAM scratch test: write `0x12345678` to RAM `0x01c1`, read back and verify `== 0x12345678`.
2. **Unlock User Mode & Select ROM DSP**:
   - Unlock `REG 0x7e` (`{0x02, 0x08, 0x0e, 0x00}` if bit 0 clear).
   - Write `REG 0x51` (`JMPEN`) = `0x00`.
3. **General & DC-DC Init**:
   - `ENHANCE (0x2f) = 0x00`, `AUTO (0x50) = 0x2f`.
   - Write the General & LCCB DC-DC RAM table.
   - `CLKCON (0x44) = (read & 0xf9) | 0x60`; `EXT98 (0x62) = 0x80`.
   - `RAM 0x0627 = read_ram(0x0627) & 0x07ffffff`; `RAM 0x035c = 0x006c94d7`.
4. **Calibration Pass 1 (MADC pre-DC-DC)**:
   - `CALR0=0x00, CALR1=0x00, CALR2=0x01, CALR3=0x80`; poll `CALR3 BIT(7)` every 10 ms up to 100 iterations (1 s).
5. **DC-DC Converter Power-Up (with Zero-Blob ROM Erratum Fix)**:
   - Transition `LINEFEED`: `FWD_OHT (0x02)` -> `OPEN (0x00)`.
   - Save `ENHANCE`, write `ENHANCE & 0x07`.
   - **ROM Erratum Fix**: Write **`RAM 0x0604 = 0x00700000`** (prevents ROM soft-start controller collapse when `JMPEN = 0`).
   - Write `RAM 0x0602 = 0x00700000`, `0x0663 = 0`, `0x0611 = 0`, `0x0613 = 0x00100000`; `msleep(20)`.
   - Soft-start: `RAM 0x0602 = 0x00600000`, `0x0585 = 0x00200000`, `0x0596 = 0x00200000`; `msleep(50)`.
   - Short-circuit safety check: read `VBATH_EXPECT (0x02ff)` and `MADC_VBAT (0x0003)` (sign-extended 29-bit). If `vbat < vbat_exp / 2`, write `RAM 0x0602 = 0x00300000`, log error with `DCDC_STATUS (0x060f)`, and abort with `-EIO`.
   - Closed-loop regulation: `RAM 0x060f = 0`, `RAM 0x0602 = 0x00400000`, restore `ENHANCE`, `msleep(50)`.
   - Ramp poll (201 × 10 ms): wait until `vbat >= vbat_exp - 0x0051eb82` (within 5 V of target ~60 V). On timeout, write `RAM 0x0602 = 0x00900000` and return `-ETIMEDOUT`.
6. **Calibration Pass 2 (analog offset/gain post-DC-DC)**:
   - `CALR0=0x00, CALR1=0xc0, CALR2=0x18, CALR3=0x80`; poll every 10 ms up to 300 iterations (3 s). Power down DC-DC on failure!
7. **Post-Cal Enable & Longitudinal Balance Calibration (Pass 3)**:
   - `ENHANCE (0x2f) = 0x10`, `AUTO (0x50) = 0x3f`, `DIAG1 (0x2e) = 0x04`.
   - LBCal: save `LINEFEED` & `ENHANCE`, write `ENHANCE & 0x07`, set `LINEFEED = FWD_ACTIVE (0x01)`, write `CALR0 = 0x0f`, `CALR3 = 0x80`, poll every 10 ms up to 2410 iterations (~24 s), restore `LINEFEED` & `ENHANCE` (warn and continue if timed out).
8. **PCM, Ringing, DC Feed, AC Impedance & Supervision Setup**:
   - Configure `PCMTXLO/HI` (`tx_slot_bit = 0`), `PCMRXLO/HI` (`rx_slot_bit = 1`), write narrowband 8 kHz filter RAM table, clear `DIGCON[3:2]` and `ENHANCE[0]`, write `PCMMODE = 0x23`, clear `PCMTXHI` bit 4 (`& 0x03`), then enable PCM: `PCMMODE = 0x33`.
   - Write Ringing RAM table + `RINGTALO=0x80, RINGTAHI=0x3e, RINGTILO=0x00, TIHI=0x7d, RINGCON=0x80, USERSTAT=0x00`.
   - Write DC Feed RAM table (with `LINEFEED = OPEN` during update, then restore).
   - Write AC Impedance RAM table + `ZSYNTH_SCALE` (with `LINEFEED = OPEN`), run ZCAL (`CALR0=0x00, CALR1=0x40, CALR2=0x00, CALR3=0x80`, 1 ms × 500), apply optional RX/TX gain overrides, restore `LINEFEED`.
   - Post-init supervision threshold: `RAM 0x02ee = 0x00624f00`.
   - Configure IRQ masks: `IRQEN1 = 0x50`, `IRQEN2 = 0x03` (hook + ring-trip; NO hardware DTMF bit 4!), `IRQEN3 = 0x03`, `IRQEN4 = 0x00`, then clear latches by reading `IRQ1..IRQ4`.
   - Put line into initial `FWD_OHT (0x02)` (standby).
9. **Safe Power-Down (on module remove / shutdown / error)**:
   - Disable PCM (`PCMMODE &= ~BIT(4)`), stop DMA, transition `LINEFEED`: `FWD_OHT (0x02)` -> `msleep(10)` -> `OPEN (0x00)` -> `msleep(50)`.
   - Check `DCDC_CTRL (0x0602)`: if `!(ctrl & 0x00100000)`, write `0x00900000`, `msleep(50)`, and poll `MADC_VBAT` (201 × 10 ms) until `vbat <= 5 V` (`0x0051eb82`).

---

## 4. Linux Kernel Driver & Userspace Software Architecture

### 4.1 Project Layout (`/home/crysister/.gemini/antigravity/scratch/airoha-en7581-fxs`)
```
airoha-en7581-fxs/
├── LICENSE                         # GPL-2.0-only text
├── README.md                       # Bilingual build, DTS, test, and usage guide
├── Makefile                        # OpenWrt package Makefile (kmod-airoha-en7581-fxs + airoha-fxs-tools)
├── docs/
│   └── HARDWARE_SPEC.md            # This clean-room hardware specification
├── dts/
│   └── an7581-gemtek-xg2010g-fxs.dtsi  # Device tree overlay/fragment for XG2010G
├── include/
│   ├── airoha_en7581_pcm_hw.h      # Pure hardware regs & Gen2 descriptor ABI (GPL-2.0-only OR MIT)
│   ├── si3219x_hw.h                # Pure Si32192 register/RAM map & constants (GPL-2.0-only OR MIT)
│   └── uapi/linux/airoha_fxs.h     # Stable /dev/fxs0 UAPI (compatible with FXS_IOC_* contract)
├── kmod/
│   ├── Kbuild                      # Builds airoha-en7581-fxs.ko
│   ├── Makefile                    # Standalone out-of-tree Kbuild wrapper
│   ├── airoha_en7581_fxs.h         # Internal driver state & helper prototypes
│   ├── airoha_en7581_isi.c         # EN7581 SCU/CHIP_SCU/ISI-SPI byte transport
│   ├── airoha_en7581_pcm.c         # EN7581 PCM1 Gen2 DMA ring, ISR/hrtimer, FIFOs, tone synth
│   ├── airoha_si3219x.c            # Zero-blob Si32192 ROM DSP backend (probe/init/DC-DC/AC/ring/hook)
│   └── airoha_fxs_main.c           # Platform driver, /dev/fxs0 chrdev, /sys/class/fxs, optional ALSA, LED trigger
├── tools/
│   ├── Makefile
│   └── airoha-fxs-ctl.c            # Clean-room C11 CLI: info, hook, ring, tone, echo, loopback-test, regs
├── tests/
│   ├── Makefile
│   └── test_fxs_abi_and_dsp.c      # Host C11 unit tests (ABI static_asserts, RAM codec, PCM descriptors, tones, dB gain)
└── scripts/
    └── check_cleanroom.sh          # Automated clean-room, SPDX, and zero-blob verification gate
```

### 4.2 Userspace Character Device (`/dev/fxs0`) & IOCTL Contract
Compatible with the established `/dev/fxs0` single-line FXS contract (usable directly by `fxs-h248d`, `fxs-sipd`, `fxs-v90d`, `airoha-fxs-ctl`, and Asterisk):
- **Audio I/O (`read` / `write` / `poll`)**: 8000 Hz, mono, 16-bit signed little-endian (`S16_LE`). Internal 8192-sample (1024 ms) power-of-2 lock-protected RX/TX ring FIFOs.
- **IOCTLs (`FXS_IOC_MAGIC = 'F'`)**:
  - `FXS_IOC_GET_HOOK` (`_IOR('F', 1, int)`): returns `0` (on-hook) or `1` (off-hook).
  - `FXS_IOC_SET_STATE` (`_IOW('F', 2, int)`): `0`=DISCONNECT (`OPEN`), `1`=STANDBY (`FWD_OHT`), `2`=ACTIVE (`FWD_ACTIVE`), `3`=POLREV (`REV_ACTIVE`), `4`=RING (`RINGING`).
  - `FXS_IOC_SET_RING` (`_IOW('F', 3, int)`): `0`=OFF, `1`=CADENCE (China 1s ON / 4s OFF with auto ring-trip), `2`=CONT (continuous with auto ring-trip).
  - `FXS_IOC_SET_TONE` (`_IOW('F', 4, int)`): `0`=OFF, `1`=DIAL (450 Hz CN), `2`=US_DIAL (350+440 Hz), `3`=JP_DIAL (400 Hz), `4`=BUSY (450 Hz 350ms/350ms), `5`=RINGBACK (450 Hz 1s/4s), `6`=CED (2100 Hz), `7`=1KHZ (1000 Hz).
  - `FXS_IOC_SET_LOOPBACK` (`_IOW('F', 5, int)`): `0`=normal, `1`=Si32192 PCM digital loopback (`REG 0x2b BIT(0)`).
  - `FXS_IOC_SET_AC_PROFILE` (`_IOW('F', 6, int)`): `0`=600R flat, `1`=CN PSTN (`200+680||100nF`), `2`=RAW (bypass).
  - `FXS_IOC_GET_INFO` (`_IOR('F', 7, struct airoha_fxs_info)`): returns chip ID, rev, bus (`ISI`), VBAT mV, hook, state, AC profile, RX/TX frame counters, overruns/underruns, DMA errors.

### 4.3 Sysfs (`/sys/class/fxs/fxs0/`), Optional ALSA & LED Trigger
- **Sysfs attributes** under `/sys/class/fxs/fxs0/`:
  - RO: `chip` (`Si32192`), `bus` (`ISI`), `chip_id` (hex), `hook` (`0`/`1`), `vbat_mv`, `stats`, `regs` (safe read-only register snapshot).
  - WO: `ring_cid` (`sdmf MMDDhhmm digits` / `mdmf MMDDhhmm digits` — Bell 202 Type-I FSK Caller ID played during the first silent ring gap in `FWD_OHT` standby).
  - RW: `state` (`disconnect`/`standby`/`active`/`polrev`/`ring`), `ring` (`off`/`cadence`/`cont`), `tone` (`off`/`dial`/`us_dial`/`jp_dial`/`busy`/`ringback`/`ced`/`1khz`), `dial_tone` (`off`/`dial`/`us_dial`/`jp_dial`), `ac_profile` (`600r`/`cn`/`raw`), `highpass` (`0`/`1`), `loopback` (`0`/`1`), `auto_mode` (`0`/`1`: automatic standby↔active on hook change + default dial tone when `/dev/fxs0` is closed), `ring_preset` (`cn_25hz`/`us_20hz`), `tx_gain_db` (`-24..+12`), `rx_gain_db` (`-24..+12`).
- **ALSA (`#if IS_ENABLED(CONFIG_SND_PCM)`)**: Standard 8000 Hz `SNDRV_PCM_FORMAT_S16_LE` mono full-duplex sound card (`Airoha EN7581 FXS`). Compiles cleanly both with and without `CONFIG_SND_PCM`.
- **LED Trigger (`#if IS_ENABLED(CONFIG_LEDS_TRIGGERS)`)**: Registers `fxs0` LED trigger (off when idle/on-hook, solid on when off-hook, blinking during ringing).
- **Safe Teardown**: Implements `platform_driver.remove` and `platform_driver.shutdown` to power down the Si32192 HV DC-DC converter cleanly on reboot/unload.

### 4.4 Device Tree Binding
```dts
fxs0: fxs@1fbd0000 {
    compatible = "airoha,en7581-fxs-si32192";
    reg = <0x0 0x1fbd0000 0x0 0x1000>,
          <0x0 0x1fbd1000 0x0 0x1000>;
    reg-names = "pcm", "isi";
    interrupts = <GIC_SPI 27 IRQ_TYPE_LEVEL_HIGH>;
    airoha,scu = <&scuclk>;
    airoha,chip-scu = <&chip_scu>;
    pinctrl-names = "default";
    pinctrl-0 = <&pcm_spi_pins>;
    airoha,pcm-iface-ctrl = <0xf5051306>;
    silabs,pcm-tx-slot-bit = <1>;
    silabs,pcm-rx-slot-bit = <1>;
    status = "okay";
};
```
(Also support fallback `syscon_regmap_lookup_by_phandle` AND optional `reset-gpios` if a board wires an external SLIC hardware reset pin.)

### 4.5 Build & Verification Acceptance Criteria
1. **Cross-compile ARM64 kernel module** against `/home/crysister/airoha-758x-immortalwrt/build_dir/target-aarch64_cortex-a53_musl/linux-airoha_an7581/linux-6.18.67` using `/home/crysister/airoha-758x-immortalwrt/staging_dir/toolchain-aarch64_cortex-a53_gcc-15.3.0_musl/bin/aarch64-openwrt-linux-musl-` with `-Wall -Wextra -Werror` (or strict Kbuild checks) producing `kmod/airoha-en7581-fxs.ko` with **0 errors and 0 warnings**.
2. **Cross-compile userspace CLI** `tools/airoha-fxs-ctl` for ARM64 (`aarch64-openwrt-linux-musl-gcc -std=c11 -Wall -Wextra -Werror`) and verify `file` output is valid AArch64 ELF.
3. **Compile & run host C11 unit test suite** (`tests/test_fxs_abi_and_dsp.c`): verify all `static_assert` ABI sizes/offsets, 29-bit RAM pack/unpack/sign-extend roundtrips, dB fixed-point gain scaling accuracy, tone synthesizer cadence/frequencies, PCM descriptor bitfields, and 2 GiB DMA address preservation (`0xc0001000` must NOT be masked!).
4. **Pass clean-room gate** (`bash scripts/check_cleanroom.sh`): 100% SPDX coverage, 0 forbidden vendor symbols, 0 binary/firmware files in source tree.
