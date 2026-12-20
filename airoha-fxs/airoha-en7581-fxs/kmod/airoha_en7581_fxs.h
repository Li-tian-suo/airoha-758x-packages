/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Internal definitions, locking hierarchy, and module prototypes for the
 * clean-room Airoha EN7581 / Si32192 zero-blob FXS driver.
 */

#ifndef _AIROHA_EN7581_FXS_H_
#define _AIROHA_EN7581_FXS_H_

#include <linux/atomic.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/gpio/consumer.h>
#include <linux/hrtimer.h>
#include <linux/leds.h>
#include <linux/mutex.h>
#include <linux/regmap.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#if IS_ENABLED(CONFIG_SND_PCM)
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>
#endif

#include "airoha_en7581_pcm_hw.h"
#include "si3219x_hw.h"
#include "uapi/linux/airoha_fxs.h"
#include "airoha_fxs_dsp.h"
#include "fxs-cid.h"

#define AIROHA_FXS_DRV_NAME		"airoha-en7581-fxs"
#define AIROHA_FXS_POLL_INTERVAL_MS	20u
#define AIROHA_FXS_PCM_HRTIMER_NS	(5ULL * 1000ULL * 1000ULL) /* 5 ms safety net */

/*
 * Locking Hierarchy (MUST be strictly obeyed to prevent deadlock):
 *
 *   1. slic_lock (struct mutex, sleeping context only):
 *      Serializes all ISI-SPI transactions, Si32192 register/RAM access,
 *      linefeed transitions, DC-DC bring-up/shutdown, ringing cadence,
 *      AC profile/gain updates, and hook polling.
 *
 *   2. pcm_lock (spinlock_t, irqsave):
 *      Protects EN7581 PCM1 DMA ring heads, RX/TX 8192-sample FIFOs,
 *      software tone synthesizer state, ALSA stream pointers/positions,
 *      and DMA frame/error counters.
 *      Ordering: slic_lock -> pcm_lock (NEVER pcm_lock -> slic_lock).
 *
 *   3. scu_lock (spinlock_t, irqsave):
 *      Leaf lock used only for fallback MMIO RMW when SCU/CHIP_SCU is
 *      not backed by a syscon regmap.
 *
 *   4. alsa_notify_lock (struct mutex, when CONFIG_SND_PCM enabled):
 *      Serializes ALSA period_elapsed notification work against stream close.
 *      Ordering: alsa_notify_lock -> snd_pcm_stream_lock -> pcm_lock.
 */
struct airoha_fxs {
	struct device *dev;
	void __iomem *pcm_base;
	void __iomem *isi_base;

	/* SCU / CHIP_SCU handles (regmap preferred, raw iomap fallback) */
	struct regmap *scu_regmap;
	struct regmap *chip_scu_regmap;
	void __iomem *scu_base;
	void __iomem *chip_scu_base;
	spinlock_t scu_lock;

	struct gpio_desc *reset_gpio;
	int irq;

	/* Hardware / runtime configuration */
	u32 pcm_iface_ctrl;
	u16 tx_slot_bit;
	u16 rx_slot_bit;
	u32 rx_acgain_override;
	u32 tx_acgain_override;
	s32 tx_gain_db;
	s32 rx_gain_db;
	bool swap_samples;
	bool legacy_chan_sel;
	bool auto_mode;
	bool highpass;
	bool skip_lbcal;

	/* Core locks & lifecycle flags */
	struct mutex slic_lock;
	spinlock_t pcm_lock;
	bool shutting_down;
	bool iface_started;
	bool dma_running;
	bool dcdc_powered;

	/* PCM1 Gen2 15 x 12B coherent DMA rings and 15 x 1280B slabs */
	struct en7581_pcm_desc *tx_ring;
	struct en7581_pcm_desc *rx_ring;
	dma_addr_t tx_ring_dma;
	dma_addr_t rx_ring_dma;
	void *tx_buf;
	void *rx_buf;
	dma_addr_t tx_buf_dma;
	dma_addr_t rx_buf_dma;
	u32 tx_head;
	u32 rx_head;
	struct hrtimer pcm_timer;

	/* Audio FIFOs, tone synthesizer, CID FSK, waitqueues & counters (pcm_lock) */
	struct airoha_fxs_fifo rx_fifo;
	struct airoha_fxs_fifo tx_fifo;
	struct airoha_fxs_tone_gen tone_gen;
	struct fxs_cid cid;
	u32 default_dial_tone;
	wait_queue_head_t rx_wait;
	wait_queue_head_t tx_wait;
	atomic_t open_count;
	atomic_t hook_seq;

	u64 rx_frames;
	u64 tx_frames;
	u64 rx_overruns;
	u64 tx_underruns;
	u64 dma_errors;
	u64 irq_count;
	u64 hrtimer_count;

	/* Si32192 state (slic_lock) */
	u8 chip_id;
	u8 chip_part;
	u8 chip_rev;
	u32 state;
	u32 ring_mode;
	u32 ring_preset;
	u32 ac_profile;
	u32 loopback;
	u32 hook;
	u8 hook_debounce_raw;
	u8 hook_debounce_cnt;
	s32 last_vbat_mv;
	bool ring_cad_active;
	u64 ring_cad_start_ns;
	struct delayed_work poll_work;

	/* Character device & sysfs class */
	dev_t devt;
	struct cdev cdev;
	struct class *fxs_class;
	struct device *fxs_dev;

#if IS_ENABLED(CONFIG_LEDS_TRIGGERS)
	struct led_trigger *led_trig;
#endif

#if IS_ENABLED(CONFIG_SND_PCM)
	struct snd_card *alsa_card;
	struct snd_pcm *alsa_pcm;
	struct mutex alsa_notify_lock;
	struct work_struct alsa_notify_work;
	struct snd_pcm_substream *alsa_pb_substream;
	struct snd_pcm_substream *alsa_cap_substream;
	bool alsa_pb_running;
	bool alsa_cap_running;
	bool alsa_pb_elapsed;
	bool alsa_cap_elapsed;
	u32 alsa_pb_pos;
	u32 alsa_cap_pos;
	u32 alsa_pb_period_acc;
	u32 alsa_cap_period_acc;
#endif
};

/* =========================================================================
 * SCU / CHIP_SCU & ISI-SPI Transport (airoha_en7581_isi.c)
 * ========================================================================= */

int airoha_isi_bind_scu(struct airoha_fxs *fxs);
void airoha_isi_unbind_scu(struct airoha_fxs *fxs);
int airoha_scu_read(struct airoha_fxs *fxs, u32 offset, u32 *val);
int airoha_scu_update_bits(struct airoha_fxs *fxs, u32 offset, u32 mask, u32 val);
int airoha_chip_scu_read(struct airoha_fxs *fxs, u32 offset, u32 *val);
int airoha_chip_scu_update_bits(struct airoha_fxs *fxs, u32 offset, u32 mask, u32 val);

int airoha_isi_init_hw(struct airoha_fxs *fxs);
int airoha_isi_write_byte(struct airoha_fxs *fxs, u8 byte);
int airoha_isi_read_byte(struct airoha_fxs *fxs, u8 *out);

/* =========================================================================
 * EN7581 PCM1 Gen2 DMA Engine & Tone Synth (airoha_en7581_pcm.c)
 * ========================================================================= */

int airoha_pcm_alloc_rings(struct airoha_fxs *fxs);
void airoha_pcm_free_rings(struct airoha_fxs *fxs);
int airoha_pcm_start_iface(struct airoha_fxs *fxs);
int airoha_pcm_start_dma(struct airoha_fxs *fxs);
void airoha_pcm_stop_dma(struct airoha_fxs *fxs);
void airoha_pcm_set_tone(struct airoha_fxs *fxs, u32 tone_mode);
u32 airoha_pcm_get_tone(struct airoha_fxs *fxs);
void airoha_pcm_cancel_cid(struct airoha_fxs *fxs);
void airoha_pcm_reset_fifos(struct airoha_fxs *fxs);

/* =========================================================================
 * Si32192 Zero-Blob ROM DSP Backend (airoha_si3219x.c)
 * ========================================================================= */

int si3219x_read_reg(struct airoha_fxs *fxs, u8 reg, u8 *val);
int si3219x_write_reg(struct airoha_fxs *fxs, u8 reg, u8 val);
int si3219x_read_ram(struct airoha_fxs *fxs, u16 addr, u32 *val);
int si3219x_write_ram(struct airoha_fxs *fxs, u16 addr, u32 val);

int si3219x_probe_and_init(struct airoha_fxs *fxs);
void si3219x_power_down(struct airoha_fxs *fxs);

int si3219x_set_state(struct airoha_fxs *fxs, u32 state);
int si3219x_set_ring(struct airoha_fxs *fxs, u32 ring_mode);
int si3219x_set_ring_cid(struct airoha_fxs *fxs, const struct fxs_cid *cid);
int si3219x_set_ring_preset(struct airoha_fxs *fxs, u32 preset);
int si3219x_set_ac_profile(struct airoha_fxs *fxs, u32 profile);
int si3219x_set_gains(struct airoha_fxs *fxs, s32 tx_db, s32 rx_db);
int si3219x_set_highpass(struct airoha_fxs *fxs, bool enable);
int si3219x_set_loopback(struct airoha_fxs *fxs, bool enable);
int si3219x_read_vbat_mv(struct airoha_fxs *fxs, s32 *vbat_mv);
void si3219x_poll_work_fn(struct work_struct *work);

/* =========================================================================
 * LED Helper (airoha_fxs_main.c)
 * ========================================================================= */

void airoha_fxs_update_led(struct airoha_fxs *fxs);

#endif /* _AIROHA_EN7581_FXS_H_ */
