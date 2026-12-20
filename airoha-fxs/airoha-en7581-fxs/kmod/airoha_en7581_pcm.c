// SPDX-License-Identifier: GPL-2.0-only
/*
 * EN7581 / AN7581 PCM1 Gen2 15x12B Coherent DMA Engine,
 * IRQ + Fallback hrtimer Servicing, 8192-Sample Audio FIFOs,
 * and Pure-Integer Tone Synthesizer Integration.
 */

#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/errno.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "airoha_en7581_fxs.h"

#define AIROHA_PCM_RING_BYTES \
	(EN7581_PCM_RING_COUNT * sizeof(struct en7581_pcm_desc))
#define AIROHA_PCM_SLAB_BYTES \
	(EN7581_PCM_RING_COUNT * EN7581_PCM_DESC_BUF_STRIDE)

/* 64-entry sine LUT (peak 5000, ~-16 dBFS) for Bell 202 Type-I FSK Caller ID */
static const s16 airoha_cid_sine64[64] = {
	    0,   490,   975,  1451,  1913,  2357,  2778,  3172,
	 3536,  3865,  4157,  4410,  4619,  4785,  4904,  4976,
	 5000,  4976,  4904,  4785,  4619,  4410,  4157,  3865,
	 3536,  3172,  2778,  2357,  1913,  1451,   975,   490,
	    0,  -490,  -975, -1451, -1913, -2357, -2778, -3172,
	-3536, -3865, -4157, -4410, -4619, -4785, -4904, -4976,
	-5000, -4976, -4904, -4785, -4619, -4410, -4157, -3865,
	-3536, -3172, -2778, -2357, -1913, -1451,  -975,  -490,
};

static inline void airoha_swap_sample_pairs(s16 *samples, u32 count)
{
	u32 i;

	for (i = 0; i + 1u < count; i += 2u) {
		s16 tmp = samples[i];

		samples[i] = samples[i + 1u];
		samples[i + 1u] = tmp;
	}
}

static void airoha_pcm_service_rings(struct airoha_fxs *fxs, bool from_irq)
{
	s16 frame[EN7581_PCM_FRAME_SAMPLES];
	bool rx_moved = false;
	bool tx_moved = false;
	bool need_alsa_work = false;
	unsigned long flags;
	u32 iter;

	spin_lock_irqsave(&fxs->pcm_lock, flags);

	if (!fxs->dma_running) {
		spin_unlock_irqrestore(&fxs->pcm_lock, flags);
		return;
	}

	if (!from_irq)
		fxs->hrtimer_count++;

	/* Drain completed RX descriptors (bounded to ring size) */
	for (iter = 0; iter < EN7581_PCM_RING_COUNT; iter++) {
		u32 idx = fxs->rx_head;
		struct en7581_pcm_desc *desc = &fxs->rx_ring[idx];
		u32 st = le32_to_cpu(READ_ONCE(desc->status));
		u8 *slot_buf;
		u32 pushed;

		if (st & EN7581_PCM_DESC_OWN)
			break;

		/* Ensure descriptor ownership clear is observed before payload read */
		dma_rmb();

		slot_buf = (u8 *)fxs->rx_buf + (idx * EN7581_PCM_DESC_BUF_STRIDE);
		memcpy(frame, slot_buf, EN7581_PCM_FRAME_BYTES);
		if (fxs->swap_samples)
			airoha_swap_sample_pairs(frame, EN7581_PCM_FRAME_SAMPLES);

#if IS_ENABLED(CONFIG_SND_PCM)
		if (fxs->alsa_cap_running && fxs->alsa_cap_substream &&
		    fxs->alsa_cap_substream->runtime &&
		    fxs->alsa_cap_substream->runtime->dma_area) {
			struct snd_pcm_runtime *rt = fxs->alsa_cap_substream->runtime;
			s16 *dst = (s16 *)rt->dma_area;
			u32 buf_frames = rt->buffer_size;
			u32 pos = fxs->alsa_cap_pos;
			u32 first = min_t(u32, EN7581_PCM_FRAME_SAMPLES,
					  buf_frames - pos);

			memcpy(dst + pos, frame, first * sizeof(s16));
			if (first < EN7581_PCM_FRAME_SAMPLES)
				memcpy(dst, frame + first,
				       (EN7581_PCM_FRAME_SAMPLES - first) * sizeof(s16));

			fxs->alsa_cap_pos = (pos + EN7581_PCM_FRAME_SAMPLES) % buf_frames;
			fxs->alsa_cap_period_acc += EN7581_PCM_FRAME_SAMPLES;
			if (fxs->alsa_cap_period_acc >= rt->period_size) {
				fxs->alsa_cap_period_acc %= rt->period_size;
				fxs->alsa_cap_elapsed = true;
				need_alsa_work = true;
			}
		}
#endif

		if (atomic_read(&fxs->open_count) > 0) {
			pushed = airoha_fxs_fifo_push(&fxs->rx_fifo, frame,
						      EN7581_PCM_FRAME_SAMPLES);
			if (pushed < EN7581_PCM_FRAME_SAMPLES)
				fxs->rx_overruns++;
		}

		fxs->rx_frames++;
		rx_moved = true;

		/* Re-arm RX descriptor for DMA */
		desc->ch_valid = cpu_to_le32(EN7581_PCM_CHAN0_EN);
		desc->buf_addr = cpu_to_le32(en7581_pcm_dma_addr_to_reg(
			(u64)fxs->rx_buf_dma + (u64)idx * EN7581_PCM_DESC_BUF_STRIDE));
		dma_wmb();
		WRITE_ONCE(desc->status,
			   cpu_to_le32(en7581_pcm_desc_status(EN7581_PCM_FRAME_SAMPLES,
							      true)));

		fxs->rx_head = (idx + 1u) % EN7581_PCM_RING_COUNT;
	}

	/* Refill completed TX descriptors (bounded to ring size) */
	for (iter = 0; iter < EN7581_PCM_RING_COUNT; iter++) {
		u32 idx = fxs->tx_head;
		struct en7581_pcm_desc *desc = &fxs->tx_ring[idx];
		u32 st = le32_to_cpu(READ_ONCE(desc->status));
		u8 *slot_buf;

		if (st & EN7581_PCM_DESC_OWN)
			break;

		if (fxs->cid.playing) {
			u32 k;

			for (k = 0; k < EN7581_PCM_FRAME_SAMPLES; k++) {
				if (fxs->cid.playing)
					frame[k] = fxs_cid_sample(&fxs->cid,
								  airoha_cid_sine64);
				else
					frame[k] = 0;
			}
		} else if (fxs->tone_gen.mode != FXS_TONE_OFF) {
			airoha_fxs_tone_render(&fxs->tone_gen, frame,
					       EN7581_PCM_FRAME_SAMPLES);
#if IS_ENABLED(CONFIG_SND_PCM)
		} else if (fxs->alsa_pb_running && fxs->alsa_pb_substream &&
			   fxs->alsa_pb_substream->runtime &&
			   fxs->alsa_pb_substream->runtime->dma_area) {
			struct snd_pcm_runtime *rt = fxs->alsa_pb_substream->runtime;
			const s16 *src = (const s16 *)rt->dma_area;
			u32 buf_frames = rt->buffer_size;
			u32 pos = fxs->alsa_pb_pos;
			u32 first = min_t(u32, EN7581_PCM_FRAME_SAMPLES,
					  buf_frames - pos);

			memcpy(frame, src + pos, first * sizeof(s16));
			if (first < EN7581_PCM_FRAME_SAMPLES)
				memcpy(frame + first, src,
				       (EN7581_PCM_FRAME_SAMPLES - first) * sizeof(s16));

			fxs->alsa_pb_pos = (pos + EN7581_PCM_FRAME_SAMPLES) % buf_frames;
			fxs->alsa_pb_period_acc += EN7581_PCM_FRAME_SAMPLES;
			if (fxs->alsa_pb_period_acc >= rt->period_size) {
				fxs->alsa_pb_period_acc %= rt->period_size;
				fxs->alsa_pb_elapsed = true;
				need_alsa_work = true;
			}
#endif
		} else {
			u32 popped = airoha_fxs_fifo_pop(&fxs->tx_fifo, frame,
							 EN7581_PCM_FRAME_SAMPLES);
			if (popped < EN7581_PCM_FRAME_SAMPLES) {
				memset(frame + popped, 0,
				       (EN7581_PCM_FRAME_SAMPLES - popped) * sizeof(s16));
				if (popped > 0)
					fxs->tx_underruns++;
			}
		}

		if (fxs->swap_samples)
			airoha_swap_sample_pairs(frame, EN7581_PCM_FRAME_SAMPLES);

		slot_buf = (u8 *)fxs->tx_buf + (idx * EN7581_PCM_DESC_BUF_STRIDE);
		memcpy(slot_buf, frame, EN7581_PCM_FRAME_BYTES);

		desc->ch_valid = cpu_to_le32(EN7581_PCM_CHAN0_EN);
		desc->buf_addr = cpu_to_le32(en7581_pcm_dma_addr_to_reg(
			(u64)fxs->tx_buf_dma + (u64)idx * EN7581_PCM_DESC_BUF_STRIDE));
		/* Ensure payload and descriptor fields hit RAM before DMA OWN */
		dma_wmb();
		WRITE_ONCE(desc->status,
			   cpu_to_le32(en7581_pcm_desc_status(EN7581_PCM_FRAME_SAMPLES,
							      true)));

		fxs->tx_frames++;
		tx_moved = true;
		fxs->tx_head = (idx + 1u) % EN7581_PCM_RING_COUNT;
	}

	if (rx_moved)
		writel(1u, fxs->pcm_base + EN7581_PCM_RX_POLL);
	if (tx_moved)
		writel(1u, fxs->pcm_base + EN7581_PCM_TX_POLL);

	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	if (rx_moved)
		wake_up_interruptible(&fxs->rx_wait);
	if (tx_moved)
		wake_up_interruptible(&fxs->tx_wait);
#if IS_ENABLED(CONFIG_SND_PCM)
	if (need_alsa_work)
		schedule_work(&fxs->alsa_notify_work);
#else
	(void)need_alsa_work;
#endif
}

static enum hrtimer_restart airoha_pcm_hrtimer_cb(struct hrtimer *timer)
{
	struct airoha_fxs *fxs = container_of(timer, struct airoha_fxs, pcm_timer);

	airoha_pcm_service_rings(fxs, false);
	if (!READ_ONCE(fxs->dma_running))
		return HRTIMER_NORESTART;

	hrtimer_forward_now(timer, ns_to_ktime(AIROHA_FXS_PCM_HRTIMER_NS));
	return HRTIMER_RESTART;
}

static irqreturn_t airoha_pcm_irq(int irq, void *dev_id)
{
	struct airoha_fxs *fxs = dev_id;
	u32 isr;
	unsigned long flags;

	isr = readl(fxs->pcm_base + EN7581_PCM_ISR) & EN7581_PCM_IRQ_VALID_MASK;
	if (!isr)
		return IRQ_NONE;

	/* Acknowledge active interrupt status bits */
	writel(isr, fxs->pcm_base + EN7581_PCM_ISR);

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	fxs->irq_count++;
	if (isr & EN7581_PCM_IRQ_TX_UNDERRUN)
		fxs->tx_underruns++;
	if (isr & EN7581_PCM_IRQ_RX_OVERRUN)
		fxs->rx_overruns++;
	if (isr & EN7581_PCM_IRQ_ERR_MASK)
		fxs->dma_errors++;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	airoha_pcm_service_rings(fxs, true);

	/* Re-kick poll registers if end-of-ring or FIFO error occurred */
	if (isr & (EN7581_PCM_IRQ_RX_EOR | EN7581_PCM_IRQ_RX_OVERRUN))
		writel(1u, fxs->pcm_base + EN7581_PCM_RX_POLL);
	if (isr & (EN7581_PCM_IRQ_TX_EOR | EN7581_PCM_IRQ_TX_UNDERRUN))
		writel(1u, fxs->pcm_base + EN7581_PCM_TX_POLL);

	return IRQ_HANDLED;
}

static bool airoha_pcm_check_dma_region(struct airoha_fxs *fxs,
					const char *name,
					dma_addr_t addr, size_t size)
{
	u64 start = (u64)addr;
	u64 end = start + (u64)size - 1ULL;

	if (!en7581_pcm_dma_addr_valid(start) || !en7581_pcm_dma_addr_valid(end)) {
		dev_err(fxs->dev,
			"%s DMA region [0x%llx..0x%llx] exceeds 32-bit PCM DMA space\n",
			name, start, end);
		return false;
	}
	return true;
}

int airoha_pcm_alloc_rings(struct airoha_fxs *fxs)
{
	int ret;

	ret = dma_set_mask_and_coherent(fxs->dev, DMA_BIT_MASK(32));
	if (ret) {
		dev_err(fxs->dev, "failed to set 32-bit DMA mask: %d\n", ret);
		return ret;
	}

	fxs->tx_ring = dma_alloc_coherent(fxs->dev, AIROHA_PCM_RING_BYTES,
					  &fxs->tx_ring_dma, GFP_KERNEL);
	if (!fxs->tx_ring)
		return -ENOMEM;

	fxs->rx_ring = dma_alloc_coherent(fxs->dev, AIROHA_PCM_RING_BYTES,
					  &fxs->rx_ring_dma, GFP_KERNEL);
	if (!fxs->rx_ring)
		goto err_free;

	fxs->tx_buf = dma_alloc_coherent(fxs->dev, AIROHA_PCM_SLAB_BYTES,
					 &fxs->tx_buf_dma, GFP_KERNEL);
	if (!fxs->tx_buf)
		goto err_free;

	fxs->rx_buf = dma_alloc_coherent(fxs->dev, AIROHA_PCM_SLAB_BYTES,
					 &fxs->rx_buf_dma, GFP_KERNEL);
	if (!fxs->rx_buf)
		goto err_free;

	if (!airoha_pcm_check_dma_region(fxs, "tx_ring", fxs->tx_ring_dma,
					 AIROHA_PCM_RING_BYTES) ||
	    !airoha_pcm_check_dma_region(fxs, "rx_ring", fxs->rx_ring_dma,
					 AIROHA_PCM_RING_BYTES) ||
	    !airoha_pcm_check_dma_region(fxs, "tx_buf", fxs->tx_buf_dma,
					 AIROHA_PCM_SLAB_BYTES) ||
	    !airoha_pcm_check_dma_region(fxs, "rx_buf", fxs->rx_buf_dma,
					 AIROHA_PCM_SLAB_BYTES))
		goto err_free;

	hrtimer_setup(&fxs->pcm_timer, airoha_pcm_hrtimer_cb,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	if (fxs->irq > 0) {
		ret = devm_request_irq(fxs->dev, fxs->irq, airoha_pcm_irq,
				       0, AIROHA_FXS_DRV_NAME, fxs);
		if (ret) {
			dev_warn(fxs->dev,
				 "PCM IRQ %d request failed (%d), using hrtimer fallback\n",
				 fxs->irq, ret);
			fxs->irq = 0;
		}
	}

	return 0;

err_free:
	airoha_pcm_free_rings(fxs);
	return -ENOMEM;
}

void airoha_pcm_free_rings(struct airoha_fxs *fxs)
{
	if (fxs->rx_buf) {
		dma_free_coherent(fxs->dev, AIROHA_PCM_SLAB_BYTES,
				  fxs->rx_buf, fxs->rx_buf_dma);
		fxs->rx_buf = NULL;
	}
	if (fxs->tx_buf) {
		dma_free_coherent(fxs->dev, AIROHA_PCM_SLAB_BYTES,
				  fxs->tx_buf, fxs->tx_buf_dma);
		fxs->tx_buf = NULL;
	}
	if (fxs->rx_ring) {
		dma_free_coherent(fxs->dev, AIROHA_PCM_RING_BYTES,
				  fxs->rx_ring, fxs->rx_ring_dma);
		fxs->rx_ring = NULL;
	}
	if (fxs->tx_ring) {
		dma_free_coherent(fxs->dev, AIROHA_PCM_RING_BYTES,
				  fxs->tx_ring, fxs->tx_ring_dma);
		fxs->tx_ring = NULL;
	}
}

int airoha_pcm_start_iface(struct airoha_fxs *fxs)
{
	u32 iface_ctrl;
	int ret;

	/*
	 * Once PCM1 interface clocks (PCLK 2.048 MHz / FSYNC 8 kHz) are live,
	 * keep them running continuously so the Si32192 ISI slave remains
	 * responsive. Never reset PCM1 or clear CFG_VALID after startup.
	 */
	if (fxs->iface_started)
		return 0;

	/* Soft reset PCM1 engine via SCU + 0x0834 BIT(11) */
	ret = airoha_scu_update_bits(fxs, EN7581_SCU_RST_CTRL1,
				     EN7581_SCU_RST_PCM1_SOFT, 0);
	if (ret)
		return ret;
	udelay(500);

	ret = airoha_scu_update_bits(fxs, EN7581_SCU_RST_CTRL1,
				     EN7581_SCU_RST_PCM1_SOFT,
				     EN7581_SCU_RST_PCM1_SOFT);
	if (ret)
		return ret;
	udelay(500);

	ret = airoha_scu_update_bits(fxs, EN7581_SCU_RST_CTRL1,
				     EN7581_SCU_RST_PCM1_SOFT, 0);
	if (ret)
		return ret;
	udelay(500);

	/* Keep DMA and interrupts quiesced while bringing up interface clocks */
	writel(0, fxs->pcm_base + EN7581_PCM_IMR);
	writel(0, fxs->pcm_base + EN7581_PCM_DMA_CTRL);

	/* Program 16-bit linear timeslots CH0..CH7 (CH0 @ bit 0) */
	writel(en7581_pcm_pack_slot_pair(0, true, 16, true),
	       fxs->pcm_base + EN7581_PCM_TX_SLOT0);
	writel(en7581_pcm_pack_slot_pair(32, true, 48, true),
	       fxs->pcm_base + EN7581_PCM_TX_SLOT1);
	writel(en7581_pcm_pack_slot_pair(64, true, 80, true),
	       fxs->pcm_base + EN7581_PCM_TX_SLOT2);
	writel(en7581_pcm_pack_slot_pair(96, true, 112, true),
	       fxs->pcm_base + EN7581_PCM_TX_SLOT3);

	writel(en7581_pcm_pack_slot_pair(0, true, 16, true),
	       fxs->pcm_base + EN7581_PCM_RX_SLOT0);
	writel(en7581_pcm_pack_slot_pair(32, true, 48, true),
	       fxs->pcm_base + EN7581_PCM_RX_SLOT1);
	writel(en7581_pcm_pack_slot_pair(64, true, 80, true),
	       fxs->pcm_base + EN7581_PCM_RX_SLOT2);
	writel(en7581_pcm_pack_slot_pair(96, true, 112, true),
	       fxs->pcm_base + EN7581_PCM_RX_SLOT3);

	writel(EN7581_PCM_CHAN0_EN, fxs->pcm_base + EN7581_PCM_CHAN_ENABLE);

	/* Ensure BIT(17) is never set on EN7581, then toggle CFG_VALID */
	iface_ctrl = en7581_pcm_iface_sanitize(fxs->pcm_iface_ctrl);
	writel(iface_ctrl & ~EN7581_PCM_IFACE_CFG_VALID,
	       fxs->pcm_base + EN7581_PCM_IFACE_CTRL);
	udelay(500);
	writel(iface_ctrl | EN7581_PCM_IFACE_CFG_VALID,
	       fxs->pcm_base + EN7581_PCM_IFACE_CTRL);
	usleep_range(1000, 2000);

	fxs->iface_started = true;
	dev_info(fxs->dev, "PCM1 interface clocks started (IFACE_CTRL=0x%08x)\n",
		 readl(fxs->pcm_base + EN7581_PCM_IFACE_CTRL));
	return 0;
}

int airoha_pcm_start_dma(struct airoha_fxs *fxs)
{
	unsigned long flags;
	u32 i, isr;

	if (!fxs->iface_started)
		return -EINVAL;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (fxs->dma_running) {
		spin_unlock_irqrestore(&fxs->pcm_lock, flags);
		return 0;
	}

	memset(fxs->tx_buf, 0, AIROHA_PCM_SLAB_BYTES);
	memset(fxs->rx_buf, 0, AIROHA_PCM_SLAB_BYTES);

	for (i = 0; i < EN7581_PCM_RING_COUNT; i++) {
		u64 tx_addr = (u64)fxs->tx_buf_dma + (u64)i * EN7581_PCM_DESC_BUF_STRIDE;
		u64 rx_addr = (u64)fxs->rx_buf_dma + (u64)i * EN7581_PCM_DESC_BUF_STRIDE;

		fxs->tx_ring[i].ch_valid = cpu_to_le32(EN7581_PCM_CHAN0_EN);
		fxs->tx_ring[i].buf_addr = cpu_to_le32(en7581_pcm_dma_addr_to_reg(tx_addr));
		fxs->tx_ring[i].status = cpu_to_le32(
			en7581_pcm_desc_status(EN7581_PCM_FRAME_SAMPLES, true));

		fxs->rx_ring[i].ch_valid = cpu_to_le32(EN7581_PCM_CHAN0_EN);
		fxs->rx_ring[i].buf_addr = cpu_to_le32(en7581_pcm_dma_addr_to_reg(rx_addr));
		fxs->rx_ring[i].status = cpu_to_le32(
			en7581_pcm_desc_status(EN7581_PCM_FRAME_SAMPLES, true));
	}
	dma_wmb();

	fxs->tx_head = 0;
	fxs->rx_head = 0;
	airoha_fxs_fifo_reset(&fxs->rx_fifo);
	airoha_fxs_fifo_reset(&fxs->tx_fifo);

	/* Program Gen2 ring bases, 0x3f ring config (15x12B), channel 0 enable */
	writel(en7581_pcm_dma_addr_to_reg((u64)fxs->tx_ring_dma),
	       fxs->pcm_base + EN7581_PCM_TX_DESC_BASE);
	writel(en7581_pcm_dma_addr_to_reg((u64)fxs->rx_ring_dma),
	       fxs->pcm_base + EN7581_PCM_RX_DESC_BASE);
	writel(EN7581_PCM_RING_CFG_GEN2, fxs->pcm_base + EN7581_PCM_RING_CFG);
	writel(EN7581_PCM_CHAN0_EN, fxs->pcm_base + EN7581_PCM_CHAN_ENABLE);

	isr = readl(fxs->pcm_base + EN7581_PCM_ISR) & EN7581_PCM_IRQ_VALID_MASK;
	if (isr)
		writel(isr, fxs->pcm_base + EN7581_PCM_ISR);

	fxs->dma_running = true;

	if (fxs->irq > 0)
		writel(EN7581_PCM_IRQ_ENABLE_ALL, fxs->pcm_base + EN7581_PCM_IMR);
	else
		writel(0, fxs->pcm_base + EN7581_PCM_IMR);

	writel(EN7581_PCM_DMA_CH0_MASK | EN7581_PCM_DMA_TX_EN | EN7581_PCM_DMA_RX_EN,
	       fxs->pcm_base + EN7581_PCM_DMA_CTRL);
	writel(1u, fxs->pcm_base + EN7581_PCM_TX_POLL);
	writel(1u, fxs->pcm_base + EN7581_PCM_RX_POLL);

	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	hrtimer_start(&fxs->pcm_timer,
		      ns_to_ktime(AIROHA_FXS_PCM_HRTIMER_NS),
		      HRTIMER_MODE_REL);

	return 0;
}

void airoha_pcm_stop_dma(struct airoha_fxs *fxs)
{
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (!fxs->dma_running) {
		spin_unlock_irqrestore(&fxs->pcm_lock, flags);
		return;
	}
	fxs->dma_running = false;
	writel(0, fxs->pcm_base + EN7581_PCM_IMR);
	writel(0, fxs->pcm_base + EN7581_PCM_DMA_CTRL);
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	hrtimer_cancel(&fxs->pcm_timer);
	if (fxs->irq > 0)
		synchronize_irq(fxs->irq);
}

void airoha_pcm_set_tone(struct airoha_fxs *fxs, u32 tone_mode)
{
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	airoha_fxs_tone_set(&fxs->tone_gen, tone_mode);
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
}

u32 airoha_pcm_get_tone(struct airoha_fxs *fxs)
{
	unsigned long flags;
	u32 mode;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	mode = fxs->tone_gen.mode;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
	return mode;
}

void airoha_pcm_cancel_cid(struct airoha_fxs *fxs)
{
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	memset(&fxs->cid, 0, sizeof(fxs->cid));
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
}

void airoha_pcm_reset_fifos(struct airoha_fxs *fxs)
{
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	airoha_fxs_fifo_reset(&fxs->rx_fifo);
	airoha_fxs_fifo_reset(&fxs->tx_fifo);
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
}
