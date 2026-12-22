// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha EN7581 / AN7581 + Si32192 Zero-Blob FXS Platform Driver:
 *   - Platform device probe / remove / shutdown
 *   - /dev/fxs0 character device (read / write / poll / unlocked_ioctl)
 *   - /sys/class/fxs/fxs0/ sysfs attributes
 *   - Optional ALSA PCM full-duplex sound card (CONFIG_SND_PCM)
 *   - Optional LED trigger "fxs0" (CONFIG_LEDS_TRIGGERS)
 */

#include <linux/compat.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/uaccess.h>

#include "airoha_en7581_fxs.h"

/* =========================================================================
 * Module Parameters
 * ========================================================================= */

static int tx_slot_bit = -1;
module_param(tx_slot_bit, int, 0444);
MODULE_PARM_DESC(tx_slot_bit,
		 "Override Si32192 PCM TX (capture) start PCLK bit offset (-1 = DT/default 1)");

static int rx_slot_bit = -1;
module_param(rx_slot_bit, int, 0444);
MODULE_PARM_DESC(rx_slot_bit,
		 "Override Si32192 PCM RX (playback) start PCLK bit offset (-1 = DT/default 1)");

static unsigned int rx_acgain;
module_param(rx_acgain, uint, 0444);
MODULE_PARM_DESC(rx_acgain,
		 "Optional raw 29-bit RAM override for RXACGAIN (0x0220), 0 = profile default");

static unsigned int tx_acgain;
module_param(tx_acgain, uint, 0444);
MODULE_PARM_DESC(tx_acgain,
		 "Optional raw 29-bit RAM override for TXACGAIN (0x0221/0x038a), 0 = profile default");

static int tx_gain_db;
module_param(tx_gain_db, int, 0444);
MODULE_PARM_DESC(tx_gain_db,
		 "Initial capture gain trim in dB (-24..+12, default 0)");

static int rx_gain_db;
module_param(rx_gain_db, int, 0444);
MODULE_PARM_DESC(rx_gain_db,
		 "Initial playback gain trim in dB (-24..+12, default 0)");

static int ac_profile = FXS_AC_PROFILE_600R;
module_param(ac_profile, int, 0444);
MODULE_PARM_DESC(ac_profile,
		 "Initial AC impedance profile (0=600R, 1=CN PSTN, 2=RAW)");

static int ring_preset = FXS_RING_PRESET_CN_25HZ;
module_param(ring_preset, int, 0444);
MODULE_PARM_DESC(ring_preset,
		 "Initial ringing preset (0=CN 25 Hz, 1=US 20 Hz)");

static bool swap_samples;
module_param(swap_samples, bool, 0644);
MODULE_PARM_DESC(swap_samples,
		 "Swap adjacent 16-bit PCM sample pairs on RX/TX (default false)");

static bool legacy_chan_sel;
module_param(legacy_chan_sel, bool, 0444);
MODULE_PARM_DESC(legacy_chan_sel,
		 "Write ISI_CHAN_SEL per transaction (diagnostic only, default false)");

static bool auto_mode = true;
module_param(auto_mode, bool, 0444);
MODULE_PARM_DESC(auto_mode,
		 "Automatic standby<->active and dial tone on hook transitions (default true; daemons set auto_mode=0)");

static bool skip_lbcal;
module_param(skip_lbcal, bool, 0444);
MODULE_PARM_DESC(skip_lbcal,
		 "Skip longitudinal balance calibration Pass 3 (diagnostic only, default false)");

/* =========================================================================
 * LED Trigger Helper
 * ========================================================================= */

void airoha_fxs_update_led(struct airoha_fxs *fxs)
{
#if IS_ENABLED(CONFIG_LEDS_TRIGGERS)
	if (!fxs->led_trig)
		return;

	if (fxs->ring_mode != FXS_RING_OFF || fxs->state == FXS_STATE_RING)
		led_trigger_blink(fxs->led_trig, 250, 250);
	else if (fxs->hook)
		led_trigger_event(fxs->led_trig, LED_FULL);
	else
		led_trigger_event(fxs->led_trig, LED_OFF);
#else
	(void)fxs;
#endif
}

/* =========================================================================
 * String Name Tables for Sysfs
 * ========================================================================= */

static const char * const fxs_state_names[FXS_STATE_MAX] = {
	[FXS_STATE_DISCONNECT] = "disconnect",
	[FXS_STATE_STANDBY]    = "standby",
	[FXS_STATE_ACTIVE]     = "active",
	[FXS_STATE_POLREV]     = "polrev",
	[FXS_STATE_RING]       = "ring",
};

static const char * const fxs_ring_names[FXS_RING_MAX] = {
	[FXS_RING_OFF]     = "off",
	[FXS_RING_CADENCE] = "cadence",
	[FXS_RING_CONT]    = "cont",
};

static const char * const fxs_tone_names[FXS_TONE_MAX] = {
	[FXS_TONE_OFF]      = "off",
	[FXS_TONE_DIAL]     = "dial",
	[FXS_TONE_US_DIAL]  = "us_dial",
	[FXS_TONE_JP_DIAL]  = "jp_dial",
	[FXS_TONE_BUSY]     = "busy",
	[FXS_TONE_RINGBACK] = "ringback",
	[FXS_TONE_CED]      = "ced",
	[FXS_TONE_1KHZ]     = "1khz",
};

static const char * const fxs_ac_names[FXS_AC_PROFILE_MAX] = {
	[FXS_AC_PROFILE_600R] = "600r",
	[FXS_AC_PROFILE_CN]   = "cn",
	[FXS_AC_PROFILE_RAW]  = "raw",
};

static const char * const fxs_ring_preset_names[FXS_RING_PRESET_MAX] = {
	[FXS_RING_PRESET_CN_25HZ] = "cn_25hz",
	[FXS_RING_PRESET_US_20HZ] = "us_20hz",
};

static int fxs_parse_enum(const char *buf, const char * const *names,
			  size_t count, u32 *out)
{
	size_t i;
	u32 val;

	for (i = 0; i < count; i++) {
		if (sysfs_streq(buf, names[i])) {
			*out = (u32)i;
			return 0;
		}
	}

	if (kstrtou32(buf, 0, &val) == 0 && val < count) {
		*out = val;
		return 0;
	}

	return -EINVAL;
}

/* =========================================================================
 * /dev/fxs0 Character Device Implementation
 * ========================================================================= */

struct airoha_fxs_file_ctx {
	struct airoha_fxs *fxs;
	int hook_seq;
};

static int airoha_fxs_open(struct inode *inode, struct file *filp)
{
	struct airoha_fxs *fxs = container_of(inode->i_cdev,
					      struct airoha_fxs, cdev);
	struct airoha_fxs_file_ctx *ctx;

	if (READ_ONCE(fxs->shutting_down))
		return -ENODEV;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	ctx->fxs = fxs;
	ctx->hook_seq = atomic_read(&fxs->hook_seq);
	filp->private_data = ctx;

	if (atomic_inc_return(&fxs->open_count) == 1)
		airoha_pcm_reset_fifos(fxs);

	return 0;
}

static int airoha_fxs_release(struct inode *inode, struct file *filp)
{
	struct airoha_fxs_file_ctx *ctx = filp->private_data;

	if (ctx) {
		atomic_dec(&ctx->fxs->open_count);
		kfree(ctx);
		filp->private_data = NULL;
	}
	return 0;
}

static ssize_t airoha_fxs_read(struct file *filp, char __user *buf,
			       size_t count, loff_t *ppos)
{
	struct airoha_fxs_file_ctx *ctx = filp->private_data;
	struct airoha_fxs *fxs = ctx->fxs;
	s16 kbuf[256];
	size_t want_samples, done_samples = 0;
	unsigned long flags;
	u32 popped;
	int ret;

	if (count < sizeof(s16))
		return -EINVAL;

	want_samples = count / sizeof(s16);

	while (done_samples < want_samples) {
		u32 chunk = min_t(u32, want_samples - done_samples,
				  ARRAY_SIZE(kbuf));

		spin_lock_irqsave(&fxs->pcm_lock, flags);
		popped = airoha_fxs_fifo_pop(&fxs->rx_fifo, kbuf, chunk);
		spin_unlock_irqrestore(&fxs->pcm_lock, flags);

		if (popped > 0) {
			if (copy_to_user(buf + done_samples * sizeof(s16),
					 kbuf, popped * sizeof(s16)))
				return done_samples ?
					(ssize_t)(done_samples * sizeof(s16)) : -EFAULT;
			done_samples += popped;
			break;
		}

		if (done_samples > 0)
			break;
		if (READ_ONCE(fxs->shutting_down))
			return -ENODEV;
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(fxs->rx_wait,
			READ_ONCE(fxs->shutting_down) ||
			airoha_fxs_fifo_count(&fxs->rx_fifo) > 0);
		if (ret)
			return ret;
	}

	return (ssize_t)(done_samples * sizeof(s16));
}

static ssize_t airoha_fxs_write(struct file *filp, const char __user *buf,
				size_t count, loff_t *ppos)
{
	struct airoha_fxs_file_ctx *ctx = filp->private_data;
	struct airoha_fxs *fxs = ctx->fxs;
	s16 kbuf[256];
	size_t total_samples, done_samples = 0;
	unsigned long flags;
	u32 pushed;
	int ret;

	if (count < sizeof(s16))
		return -EINVAL;

	total_samples = count / sizeof(s16);

	while (done_samples < total_samples) {
		u32 chunk = min_t(u32, total_samples - done_samples,
				  ARRAY_SIZE(kbuf));

		if (copy_from_user(kbuf, buf + done_samples * sizeof(s16),
				   chunk * sizeof(s16)))
			return done_samples ?
				(ssize_t)(done_samples * sizeof(s16)) : -EFAULT;

		for (;;) {
			if (READ_ONCE(fxs->shutting_down))
				return done_samples ?
					(ssize_t)(done_samples * sizeof(s16)) : -ENODEV;

			spin_lock_irqsave(&fxs->pcm_lock, flags);
			pushed = airoha_fxs_fifo_push(&fxs->tx_fifo, kbuf, chunk);
			spin_unlock_irqrestore(&fxs->pcm_lock, flags);

			if (pushed > 0) {
				done_samples += pushed;
				if (pushed < chunk) {
					/* Partial push: next outer iteration retries remainder */
					break;
				}
				break;
			}

			if (done_samples > 0)
				return (ssize_t)(done_samples * sizeof(s16));
			if (filp->f_flags & O_NONBLOCK)
				return -EAGAIN;

			ret = wait_event_interruptible(fxs->tx_wait,
				READ_ONCE(fxs->shutting_down) ||
				airoha_fxs_fifo_space(&fxs->tx_fifo) > 0);
			if (ret)
				return ret;
		}
	}

	return (ssize_t)(done_samples * sizeof(s16));
}

static __poll_t airoha_fxs_poll(struct file *filp, poll_table *wait)
{
	struct airoha_fxs_file_ctx *ctx = filp->private_data;
	struct airoha_fxs *fxs = ctx->fxs;
	__poll_t mask = 0;
	unsigned long flags;

	poll_wait(filp, &fxs->rx_wait, wait);
	poll_wait(filp, &fxs->tx_wait, wait);

	if (READ_ONCE(fxs->shutting_down))
		return EPOLLERR | EPOLLHUP;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (airoha_fxs_fifo_count(&fxs->rx_fifo) > 0)
		mask |= EPOLLIN | EPOLLRDNORM;
	if (airoha_fxs_fifo_space(&fxs->tx_fifo) > 0)
		mask |= EPOLLOUT | EPOLLWRNORM;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	if (ctx->hook_seq != atomic_read(&fxs->hook_seq))
		mask |= EPOLLPRI;

	return mask;
}

static void airoha_fxs_fill_info(struct airoha_fxs *fxs,
				 struct airoha_fxs_info *info)
{
	unsigned long flags;
	s32 vbat_mv = fxs->last_vbat_mv;

	memset(info, 0, sizeof(*info));

	if (si3219x_read_vbat_mv(fxs, &vbat_mv) != 0)
		vbat_mv = fxs->last_vbat_mv;

	mutex_lock(&fxs->slic_lock);
	info->version = AIROHA_FXS_ABI_VERSION;
	info->chip_id = fxs->chip_id;
	info->chip_part = fxs->chip_part;
	info->chip_rev = fxs->chip_rev;
	strscpy(info->chip_name, si3219x_part_name(fxs->chip_part),
		sizeof(info->chip_name));
	strscpy(info->bus_name, "ISI", sizeof(info->bus_name));
	info->vbat_mv = vbat_mv;
	info->hook = fxs->hook;
	info->state = fxs->state;
	info->ring_mode = fxs->ring_mode;
	info->ac_profile = fxs->ac_profile;
	info->ring_preset = fxs->ring_preset;
	info->loopback = fxs->loopback;
	info->tx_gain_db = fxs->tx_gain_db;
	info->rx_gain_db = fxs->rx_gain_db;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	info->tone_mode = fxs->tone_gen.mode;
	info->rx_frames = fxs->rx_frames;
	info->tx_frames = fxs->tx_frames;
	info->rx_overruns = fxs->rx_overruns;
	info->tx_underruns = fxs->tx_underruns;
	info->dma_errors = fxs->dma_errors;
	info->irq_count = fxs->irq_count;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	mutex_unlock(&fxs->slic_lock);
}

static long airoha_fxs_ioctl(struct file *filp, unsigned int cmd,
			     unsigned long arg)
{
	struct airoha_fxs_file_ctx *ctx = filp->private_data;
	struct airoha_fxs *fxs = ctx->fxs;
	struct airoha_fxs_info info;
	int val;
	int ret = 0;

	if (READ_ONCE(fxs->shutting_down))
		return -ENODEV;

	switch (cmd) {
	case FXS_IOC_GET_HOOK:
		mutex_lock(&fxs->slic_lock);
		val = (int)fxs->hook;
		ctx->hook_seq = atomic_read(&fxs->hook_seq);
		mutex_unlock(&fxs->slic_lock);
		if (put_user(val, (int __user *)arg))
			return -EFAULT;
		return 0;

	case FXS_IOC_SET_STATE:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val < 0 || val >= FXS_STATE_MAX)
			return -EINVAL;
		return si3219x_set_state(fxs, (u32)val);

	case FXS_IOC_SET_RING:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val < 0 || val >= FXS_RING_MAX)
			return -EINVAL;
		return si3219x_set_ring(fxs, (u32)val);

	case FXS_IOC_SET_TONE:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val < 0 || val >= FXS_TONE_MAX)
			return -EINVAL;
		airoha_pcm_set_tone(fxs, (u32)val);
		return 0;

	case FXS_IOC_SET_LOOPBACK:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val != 0 && val != 1)
			return -EINVAL;
		return si3219x_set_loopback(fxs, val != 0);

	case FXS_IOC_SET_AC_PROFILE:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val < 0 || val >= FXS_AC_PROFILE_MAX)
			return -EINVAL;
		return si3219x_set_ac_profile(fxs, (u32)val);

	case FXS_IOC_GET_INFO:
		airoha_fxs_fill_info(fxs, &info);
		if (copy_to_user((void __user *)arg, &info, sizeof(info)))
			return -EFAULT;
		return 0;

	default:
		ret = -ENOTTY;
		break;
	}

	return ret;
}

static const struct file_operations airoha_fxs_fops = {
	.owner          = THIS_MODULE,
	.open           = airoha_fxs_open,
	.release        = airoha_fxs_release,
	.read           = airoha_fxs_read,
	.write          = airoha_fxs_write,
	.poll           = airoha_fxs_poll,
	.unlocked_ioctl = airoha_fxs_ioctl,
	.compat_ioctl   = compat_ptr_ioctl,
};

/* =========================================================================
 * /sys/class/fxs/fxs0/ Sysfs Attributes
 * ========================================================================= */

static ssize_t chip_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", si3219x_part_name(fxs->chip_part));
}
static DEVICE_ATTR_RO(chip);

static ssize_t bus_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "ISI\n");
}
static DEVICE_ATTR_RO(bus);

static ssize_t chip_id_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);

	return sysfs_emit(buf, "0x%02x\n", fxs->chip_id);
}
static DEVICE_ATTR_RO(chip_id);

static ssize_t hook_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 hook;

	mutex_lock(&fxs->slic_lock);
	hook = fxs->hook;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%u\n", hook);
}
static DEVICE_ATTR_RO(hook);

static ssize_t vbat_mv_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	s32 vbat_mv = 0;
	int ret;

	ret = si3219x_read_vbat_mv(fxs, &vbat_mv);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", vbat_mv);
}
static DEVICE_ATTR_RO(vbat_mv);

static ssize_t stats_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u64 rx_f, tx_f, rx_ov, tx_un, dma_e, irq_c, hrt_c;
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	rx_f = fxs->rx_frames;
	tx_f = fxs->tx_frames;
	rx_ov = fxs->rx_overruns;
	tx_un = fxs->tx_underruns;
	dma_e = fxs->dma_errors;
	irq_c = fxs->irq_count;
	hrt_c = fxs->hrtimer_count;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	return sysfs_emit(buf,
			  "rx_frames: %llu\n"
			  "tx_frames: %llu\n"
			  "rx_overruns: %llu\n"
			  "tx_underruns: %llu\n"
			  "dma_errors: %llu\n"
			  "irq_count: %llu\n"
			  "hrtimer_count: %llu\n",
			  rx_f, tx_f, rx_ov, tx_un, dma_e, irq_c, hrt_c);
}
static DEVICE_ATTR_RO(stats);

static ssize_t regs_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u8 id = 0, mstr = 0, pcmmode = 0, txlo = 0, txhi = 0, rxlo = 0, rxhi = 0;
	u8 lf = 0, lcrrtp = 0, lb = 0, digcon = 0, zscale = 0;
	u8 enh = 0, autoreg = 0, jmpen = 0, umode = 0;
	u32 vbat = 0, dcdc_ctrl = 0, dcdc_st = 0, rx_g = 0, tx_g = 0;
	u32 scu_bus = 0, cscu_pin = 0, cscu_clk = 0;
	int len = 0;

	airoha_scu_read(fxs, EN7581_SCU_VOIP_BUS_MODE, &scu_bus);
	airoha_chip_scu_read(fxs, EN7581_CHIP_SCU_VOIP_PINMUX, &cscu_pin);
	airoha_chip_scu_read(fxs, EN7581_CHIP_SCU_VOIP_CLKSRC, &cscu_clk);

	mutex_lock(&fxs->slic_lock);
	si3219x_read_reg(fxs, SI3219X_REG_ID, &id);
	si3219x_read_reg(fxs, SI3219X_REG_MSTRSTAT, &mstr);
	si3219x_read_reg(fxs, SI3219X_REG_PCMMODE, &pcmmode);
	si3219x_read_reg(fxs, SI3219X_REG_PCMTXLO, &txlo);
	si3219x_read_reg(fxs, SI3219X_REG_PCMTXHI, &txhi);
	si3219x_read_reg(fxs, SI3219X_REG_PCMRXLO, &rxlo);
	si3219x_read_reg(fxs, SI3219X_REG_PCMRXHI, &rxhi);
	si3219x_read_reg(fxs, SI3219X_REG_LINEFEED, &lf);
	si3219x_read_reg(fxs, SI3219X_REG_LCRRTP, &lcrrtp);
	si3219x_read_reg(fxs, SI3219X_REG_LOOPBACK, &lb);
	si3219x_read_reg(fxs, SI3219X_REG_DIGCON, &digcon);
	si3219x_read_reg(fxs, SI3219X_REG_ZSYNTH_SCALE, &zscale);
	si3219x_read_reg(fxs, SI3219X_REG_ENHANCE, &enh);
	si3219x_read_reg(fxs, SI3219X_REG_AUTO, &autoreg);
	si3219x_read_reg(fxs, SI3219X_REG_JMPEN, &jmpen);
	si3219x_read_reg(fxs, SI3219X_REG_USERMODE, &umode);

	si3219x_read_ram(fxs, SI3219X_RAM_MADC_VBAT, &vbat);
	si3219x_read_ram(fxs, SI3219X_RAM_DCDC_CTRL, &dcdc_ctrl);
	si3219x_read_ram(fxs, SI3219X_RAM_DCDC_STATUS, &dcdc_st);
	si3219x_read_ram(fxs, SI3219X_RAM_RXACGAIN, &rx_g);
	si3219x_read_ram(fxs, SI3219X_RAM_TXACGAIN, &tx_g);
	mutex_unlock(&fxs->slic_lock);

	len += sysfs_emit_at(buf, len,
			     "SCU_BUS_MODE=0x%08x CHIP_PINMUX=0x%08x CHIP_CLKSRC=0x%08x\n",
			     scu_bus, cscu_pin, cscu_clk);
	len += sysfs_emit_at(buf, len,
			     "PCM_IFACE_CTRL=0x%08x TX_SLOT0=0x%08x RX_SLOT0=0x%08x\n",
			     readl(fxs->pcm_base + EN7581_PCM_IFACE_CTRL),
			     readl(fxs->pcm_base + EN7581_PCM_TX_SLOT0),
			     readl(fxs->pcm_base + EN7581_PCM_RX_SLOT0));
	len += sysfs_emit_at(buf, len,
			     "PCM_RING_CFG=0x%08x DMA_CTRL=0x%08x CHAN_EN=0x%08x IMR=0x%08x\n",
			     readl(fxs->pcm_base + EN7581_PCM_RING_CFG),
			     readl(fxs->pcm_base + EN7581_PCM_DMA_CTRL),
			     readl(fxs->pcm_base + EN7581_PCM_CHAN_ENABLE),
			     readl(fxs->pcm_base + EN7581_PCM_IMR));
	len += sysfs_emit_at(buf, len,
			     "ISI_WRAPPER_CFG=0x%08x ISI_CTRL_STAT=0x%08x\n",
			     readl(fxs->isi_base + EN7581_ISI_WRAPPER_CFG),
			     readl(fxs->isi_base + EN7581_ISI_CTRL_STAT));
	len += sysfs_emit_at(buf, len,
			     "SI32192 ID=0x%02x MSTRSTAT=0x%02x PCMMODE=0x%02x TX=%u RX=%u\n",
			     id, mstr, pcmmode,
			     ((u32)(txhi & 0x03u) << 8) | txlo,
			     ((u32)(rxhi & 0x03u) << 8) | rxlo);
	len += sysfs_emit_at(buf, len,
			     "SI32192 LINEFEED=0x%02x LCRRTP=0x%02x LOOPBACK=0x%02x DIGCON=0x%02x ZSCALE=0x%02x\n",
			     lf, lcrrtp, lb, digcon, zscale);
	len += sysfs_emit_at(buf, len,
			     "SI32192 ENHANCE=0x%02x AUTO=0x%02x JMPEN=0x%02x USERMODE=0x%02x\n",
			     enh, autoreg, jmpen, umode);
	len += sysfs_emit_at(buf, len,
			     "SI32192 RAM VBAT=0x%08x (%d mV) DCDC_CTRL=0x%08x DCDC_ST=0x%08x RXG=0x%08x TXG=0x%08x\n",
			     vbat, si3219x_vbat_raw_to_mv(vbat),
			     dcdc_ctrl, dcdc_st, rx_g, tx_g);

	return len;
}
static DEVICE_ATTR_RO(regs);

static ssize_t state_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 st;

	mutex_lock(&fxs->slic_lock);
	st = fxs->state;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%s\n",
			  st < FXS_STATE_MAX ? fxs_state_names[st] : "unknown");
}

static ssize_t state_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 st;
	int ret;

	ret = fxs_parse_enum(buf, fxs_state_names, FXS_STATE_MAX, &st);
	if (ret)
		return ret;
	ret = si3219x_set_state(fxs, st);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(state);

static ssize_t ring_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 rm;

	mutex_lock(&fxs->slic_lock);
	rm = fxs->ring_mode;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%s\n",
			  rm < FXS_RING_MAX ? fxs_ring_names[rm] : "off");
}

static ssize_t ring_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 rm;
	int ret;

	ret = fxs_parse_enum(buf, fxs_ring_names, FXS_RING_MAX, &rm);
	if (ret)
		return ret;
	ret = si3219x_set_ring(fxs, rm);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(ring);

static ssize_t ring_cid_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	struct fxs_cid cid = {};
	int ret;

	if (!fxs_cid_prepare(&cid, buf, count))
		return -EINVAL;
	ret = si3219x_set_ring_cid(fxs, &cid);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(ring_cid);

static ssize_t tone_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 tm = airoha_pcm_get_tone(fxs);

	return sysfs_emit(buf, "%s\n",
			  tm < FXS_TONE_MAX ? fxs_tone_names[tm] : "off");
}

static ssize_t tone_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 tm;
	int ret;

	ret = fxs_parse_enum(buf, fxs_tone_names, FXS_TONE_MAX, &tm);
	if (ret)
		return ret;
	airoha_pcm_set_tone(fxs, tm);
	return count;
}
static DEVICE_ATTR_RW(tone);

static ssize_t dial_tone_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 dt;

	mutex_lock(&fxs->slic_lock);
	dt = fxs->default_dial_tone;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%s\n",
			  dt < FXS_TONE_MAX ? fxs_tone_names[dt] : "dial");
}

static ssize_t dial_tone_store(struct device *dev, struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 dt;
	int ret;

	ret = fxs_parse_enum(buf, fxs_tone_names, FXS_TONE_MAX, &dt);
	if (ret)
		return ret;
	if (dt != FXS_TONE_OFF && dt != FXS_TONE_DIAL &&
	    dt != FXS_TONE_US_DIAL && dt != FXS_TONE_JP_DIAL)
		return -EINVAL;

	mutex_lock(&fxs->slic_lock);
	fxs->default_dial_tone = dt;
	mutex_unlock(&fxs->slic_lock);
	return count;
}
static DEVICE_ATTR_RW(dial_tone);

static ssize_t ac_profile_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 ap;

	mutex_lock(&fxs->slic_lock);
	ap = fxs->ac_profile;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%s\n",
			  ap < FXS_AC_PROFILE_MAX ? fxs_ac_names[ap] : "600r");
}

static ssize_t ac_profile_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 ap;
	int ret;

	ret = fxs_parse_enum(buf, fxs_ac_names, FXS_AC_PROFILE_MAX, &ap);
	if (ret)
		return ret;
	ret = si3219x_set_ac_profile(fxs, ap);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(ac_profile);

static ssize_t highpass_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	bool hp;

	mutex_lock(&fxs->slic_lock);
	hp = fxs->highpass;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%u\n", hp ? 1u : 0u);
}

static ssize_t highpass_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	bool hp;
	int ret;

	ret = kstrtobool(buf, &hp);
	if (ret)
		return ret;
	ret = si3219x_set_highpass(fxs, hp);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(highpass);

static ssize_t loopback_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 lb;

	mutex_lock(&fxs->slic_lock);
	lb = fxs->loopback;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%u\n", lb);
}

static ssize_t loopback_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	bool lb;
	int ret;

	ret = kstrtobool(buf, &lb);
	if (ret)
		return ret;
	ret = si3219x_set_loopback(fxs, lb);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(loopback);

static ssize_t auto_mode_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	bool am;

	mutex_lock(&fxs->slic_lock);
	am = fxs->auto_mode;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%u\n", am ? 1u : 0u);
}

static ssize_t auto_mode_store(struct device *dev, struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	bool am;
	int ret;

	ret = kstrtobool(buf, &am);
	if (ret)
		return ret;
	mutex_lock(&fxs->slic_lock);
	fxs->auto_mode = am;
	mutex_unlock(&fxs->slic_lock);
	return count;
}
static DEVICE_ATTR_RW(auto_mode);

static ssize_t ring_preset_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 rp;

	mutex_lock(&fxs->slic_lock);
	rp = fxs->ring_preset;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%s\n",
			  rp < FXS_RING_PRESET_MAX ? fxs_ring_preset_names[rp] : "cn_25hz");
}

static ssize_t ring_preset_store(struct device *dev, struct device_attribute *attr,
				 const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	u32 rp;
	int ret;

	ret = fxs_parse_enum(buf, fxs_ring_preset_names, FXS_RING_PRESET_MAX, &rp);
	if (ret)
		return ret;
	ret = si3219x_set_ring_preset(fxs, rp);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(ring_preset);

static ssize_t tx_gain_db_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	s32 db;

	mutex_lock(&fxs->slic_lock);
	db = fxs->tx_gain_db;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%d\n", db);
}

static ssize_t tx_gain_db_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	s32 db, cur_rx;
	int ret;

	ret = kstrtos32(buf, 10, &db);
	if (ret)
		return ret;
	mutex_lock(&fxs->slic_lock);
	cur_rx = fxs->rx_gain_db;
	mutex_unlock(&fxs->slic_lock);
	ret = si3219x_set_gains(fxs, db, cur_rx);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(tx_gain_db);

static ssize_t rx_gain_db_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	s32 db;

	mutex_lock(&fxs->slic_lock);
	db = fxs->rx_gain_db;
	mutex_unlock(&fxs->slic_lock);
	return sysfs_emit(buf, "%d\n", db);
}

static ssize_t rx_gain_db_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct airoha_fxs *fxs = dev_get_drvdata(dev);
	s32 db, cur_tx;
	int ret;

	ret = kstrtos32(buf, 10, &db);
	if (ret)
		return ret;
	mutex_lock(&fxs->slic_lock);
	cur_tx = fxs->tx_gain_db;
	mutex_unlock(&fxs->slic_lock);
	ret = si3219x_set_gains(fxs, cur_tx, db);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(rx_gain_db);

static struct attribute *airoha_fxs_attrs[] = {
	&dev_attr_chip.attr,
	&dev_attr_bus.attr,
	&dev_attr_chip_id.attr,
	&dev_attr_hook.attr,
	&dev_attr_vbat_mv.attr,
	&dev_attr_stats.attr,
	&dev_attr_regs.attr,
	&dev_attr_state.attr,
	&dev_attr_ring.attr,
	&dev_attr_ring_cid.attr,
	&dev_attr_tone.attr,
	&dev_attr_dial_tone.attr,
	&dev_attr_ac_profile.attr,
	&dev_attr_highpass.attr,
	&dev_attr_loopback.attr,
	&dev_attr_auto_mode.attr,
	&dev_attr_ring_preset.attr,
	&dev_attr_tx_gain_db.attr,
	&dev_attr_rx_gain_db.attr,
	NULL,
};

static const struct attribute_group airoha_fxs_group = {
	.attrs = airoha_fxs_attrs,
};

static const struct attribute_group *airoha_fxs_groups[] = {
	&airoha_fxs_group,
	NULL,
};

/* =========================================================================
 * Optional ALSA PCM Full-Duplex Sound Card (8000 Hz, S16_LE, mono)
 * ========================================================================= */

#if IS_ENABLED(CONFIG_SND_PCM)

static const struct snd_pcm_hardware airoha_alsa_pcm_hw = {
	.info = SNDRV_PCM_INFO_MMAP |
		SNDRV_PCM_INFO_INTERLEAVED |
		SNDRV_PCM_INFO_MMAP_VALID,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_8000,
	.rate_min = EN7581_PCM_SAMPLE_RATE,
	.rate_max = EN7581_PCM_SAMPLE_RATE,
	.channels_min = 1,
	.channels_max = 1,
	.buffer_bytes_max = 65536,
	.period_bytes_min = EN7581_PCM_FRAME_BYTES,
	.period_bytes_max = 8192,
	.periods_min = 2,
	.periods_max = 64,
};

static void airoha_alsa_notify_work_fn(struct work_struct *work)
{
	struct airoha_fxs *fxs = container_of(work, struct airoha_fxs,
					      alsa_notify_work);
	struct snd_pcm_substream *pb = NULL;
	struct snd_pcm_substream *cap = NULL;
	unsigned long flags;

	mutex_lock(&fxs->alsa_notify_lock);

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (fxs->alsa_pb_elapsed && fxs->alsa_pb_running) {
		fxs->alsa_pb_elapsed = false;
		pb = fxs->alsa_pb_substream;
	}
	if (fxs->alsa_cap_elapsed && fxs->alsa_cap_running) {
		fxs->alsa_cap_elapsed = false;
		cap = fxs->alsa_cap_substream;
	}
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	if (pb)
		snd_pcm_period_elapsed(pb);
	if (cap)
		snd_pcm_period_elapsed(cap);

	mutex_unlock(&fxs->alsa_notify_lock);
}

static int airoha_alsa_open(struct snd_pcm_substream *substream)
{
	struct airoha_fxs *fxs = snd_pcm_substream_chip(substream);
	unsigned long flags;

	substream->runtime->hw = airoha_alsa_pcm_hw;

	mutex_lock(&fxs->alsa_notify_lock);
	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		fxs->alsa_pb_substream = substream;
		fxs->alsa_pb_running = false;
		fxs->alsa_pb_elapsed = false;
		fxs->alsa_pb_pos = 0;
		fxs->alsa_pb_period_acc = 0;
	} else {
		fxs->alsa_cap_substream = substream;
		fxs->alsa_cap_running = false;
		fxs->alsa_cap_elapsed = false;
		fxs->alsa_cap_pos = 0;
		fxs->alsa_cap_period_acc = 0;
	}
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
	mutex_unlock(&fxs->alsa_notify_lock);

	return 0;
}

static int airoha_alsa_close(struct snd_pcm_substream *substream)
{
	struct airoha_fxs *fxs = snd_pcm_substream_chip(substream);
	unsigned long flags;

	mutex_lock(&fxs->alsa_notify_lock);
	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		fxs->alsa_pb_running = false;
		fxs->alsa_pb_elapsed = false;
		fxs->alsa_pb_substream = NULL;
	} else {
		fxs->alsa_cap_running = false;
		fxs->alsa_cap_elapsed = false;
		fxs->alsa_cap_substream = NULL;
	}
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
	mutex_unlock(&fxs->alsa_notify_lock);

	return 0;
}

static int airoha_alsa_prepare(struct snd_pcm_substream *substream)
{
	struct airoha_fxs *fxs = snd_pcm_substream_chip(substream);
	unsigned long flags;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		fxs->alsa_pb_pos = 0;
		fxs->alsa_pb_period_acc = 0;
		fxs->alsa_pb_elapsed = false;
	} else {
		fxs->alsa_cap_pos = 0;
		fxs->alsa_cap_period_acc = 0;
		fxs->alsa_cap_elapsed = false;
	}
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
	return 0;
}

static int airoha_alsa_trigger(struct snd_pcm_substream *substream, int cmd)
{
	struct airoha_fxs *fxs = snd_pcm_substream_chip(substream);
	unsigned long flags;
	bool start;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
		start = true;
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
		start = false;
		break;
	default:
		return -EINVAL;
	}

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		fxs->alsa_pb_running = start;
	else
		fxs->alsa_cap_running = start;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);
	return 0;
}

static snd_pcm_uframes_t airoha_alsa_pointer(struct snd_pcm_substream *substream)
{
	struct airoha_fxs *fxs = snd_pcm_substream_chip(substream);
	unsigned long flags;
	u32 pos;

	spin_lock_irqsave(&fxs->pcm_lock, flags);
	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK)
		pos = fxs->alsa_pb_pos;
	else
		pos = fxs->alsa_cap_pos;
	spin_unlock_irqrestore(&fxs->pcm_lock, flags);

	return pos;
}

static const struct snd_pcm_ops airoha_alsa_pcm_ops = {
	.open      = airoha_alsa_open,
	.close     = airoha_alsa_close,
	.ioctl     = snd_pcm_lib_ioctl,
	.prepare   = airoha_alsa_prepare,
	.trigger   = airoha_alsa_trigger,
	.pointer   = airoha_alsa_pointer,
};

static int airoha_fxs_alsa_init(struct airoha_fxs *fxs)
{
	struct snd_card *card;
	struct snd_pcm *pcm;
	int ret;

	mutex_init(&fxs->alsa_notify_lock);
	INIT_WORK(&fxs->alsa_notify_work, airoha_alsa_notify_work_fn);

	ret = snd_card_new(fxs->dev, SNDRV_DEFAULT_IDX1, "airohafxs",
			   THIS_MODULE, 0, &card);
	if (ret)
		return ret;

	strscpy(card->driver, AIROHA_FXS_DRV_NAME, sizeof(card->driver));
	strscpy(card->shortname, "Airoha EN7581 FXS", sizeof(card->shortname));
	snprintf(card->longname, sizeof(card->longname),
		 "Airoha EN7581 FXS (%s)", si3219x_part_name(fxs->chip_part));

	ret = snd_pcm_new(card, "FXS PCM", 0, 1, 1, &pcm);
	if (ret)
		goto err_card;

	pcm->private_data = fxs;
	strscpy(pcm->name, "EN7581 FXS PCM", sizeof(pcm->name));
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK, &airoha_alsa_pcm_ops);
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE, &airoha_alsa_pcm_ops);
	snd_pcm_set_managed_buffer_all(pcm, SNDRV_DMA_TYPE_VMALLOC,
				       NULL, 16384, 65536);

	ret = snd_card_register(card);
	if (ret)
		goto err_card;

	fxs->alsa_card = card;
	fxs->alsa_pcm = pcm;
	return 0;

err_card:
	snd_card_free(card);
	return ret;
}

static void airoha_fxs_alsa_exit(struct airoha_fxs *fxs)
{
	if (fxs->alsa_card) {
		cancel_work_sync(&fxs->alsa_notify_work);
		snd_card_free(fxs->alsa_card);
		fxs->alsa_card = NULL;
		fxs->alsa_pcm = NULL;
	}
}

#else /* !CONFIG_SND_PCM */

static inline int airoha_fxs_alsa_init(struct airoha_fxs *fxs)
{
	return 0;
}

static inline void airoha_fxs_alsa_exit(struct airoha_fxs *fxs)
{
}

#endif /* CONFIG_SND_PCM */

/* =========================================================================
 * Platform Driver Probe / Remove / Shutdown
 * ========================================================================= */

static int airoha_fxs_parse_config(struct airoha_fxs *fxs)
{
	struct device_node *np = fxs->dev->of_node;
	u32 val;

	fxs->pcm_iface_ctrl = EN7581_PCM_IFACE_CTRL_DEFAULT;
	fxs->tx_slot_bit = 1; /* XG2010G validated 1-PCLK capture alignment (BIT_DELAY_1) */
	fxs->rx_slot_bit = 1; /* XG2010G validated 1-PCLK playback alignment (BIT_DELAY_1) */
	fxs->highpass = true;
	fxs->default_dial_tone = FXS_TONE_DIAL;

	if (np) {
		if (of_property_read_u32(np, "airoha,pcm-iface-ctrl", &val) == 0)
			fxs->pcm_iface_ctrl = en7581_pcm_iface_sanitize(val);
		if (of_property_read_u32(np, "silabs,pcm-tx-slot-bit", &val) == 0 &&
		    val <= 0x3ffu)
			fxs->tx_slot_bit = (u16)val;
		if (of_property_read_u32(np, "silabs,pcm-rx-slot-bit", &val) == 0 &&
		    val <= 0x3ffu)
			fxs->rx_slot_bit = (u16)val;
	}

	/* Module parameter overrides */
	if (tx_slot_bit >= 0 && tx_slot_bit <= 0x3ff)
		fxs->tx_slot_bit = (u16)tx_slot_bit;
	if (rx_slot_bit >= 0 && rx_slot_bit <= 0x3ff)
		fxs->rx_slot_bit = (u16)rx_slot_bit;

	fxs->rx_acgain_override = rx_acgain;
	fxs->tx_acgain_override = tx_acgain;
	fxs->tx_gain_db = clamp_t(s32, tx_gain_db,
				  SI3219X_GAIN_DB_MIN, SI3219X_GAIN_DB_MAX);
	fxs->rx_gain_db = clamp_t(s32, rx_gain_db,
				  SI3219X_GAIN_DB_MIN, SI3219X_GAIN_DB_MAX);
	fxs->ac_profile = (ac_profile >= 0 && ac_profile < FXS_AC_PROFILE_MAX) ?
			  (u32)ac_profile : FXS_AC_PROFILE_600R;
	fxs->ring_preset = (ring_preset >= 0 && ring_preset < FXS_RING_PRESET_MAX) ?
			   (u32)ring_preset : FXS_RING_PRESET_CN_25HZ;
	fxs->swap_samples = swap_samples;
	fxs->legacy_chan_sel = legacy_chan_sel;
	fxs->auto_mode = auto_mode;
	fxs->skip_lbcal = skip_lbcal;

	return 0;
}

static int airoha_fxs_probe(struct platform_device *pdev)
{
	struct airoha_fxs *fxs;
	struct pinctrl *pctrl;
	int ret;

	fxs = devm_kzalloc(&pdev->dev, sizeof(*fxs), GFP_KERNEL);
	if (!fxs)
		return -ENOMEM;

	fxs->dev = &pdev->dev;
	platform_set_drvdata(pdev, fxs);

	mutex_init(&fxs->slic_lock);
	spin_lock_init(&fxs->pcm_lock);
	spin_lock_init(&fxs->scu_lock);
	init_waitqueue_head(&fxs->rx_wait);
	init_waitqueue_head(&fxs->tx_wait);
	atomic_set(&fxs->open_count, 0);
	atomic_set(&fxs->hook_seq, 0);
	airoha_fxs_tone_set(&fxs->tone_gen, FXS_TONE_OFF);
	INIT_DELAYED_WORK(&fxs->poll_work, si3219x_poll_work_fn);

	airoha_fxs_parse_config(fxs);

	/* Map PCM1 (0x1fbd0000) and ISI-SPI (0x1fbd1000) registers */
	fxs->pcm_base = devm_platform_ioremap_resource_byname(pdev, "pcm");
	if (IS_ERR(fxs->pcm_base))
		fxs->pcm_base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(fxs->pcm_base))
		return PTR_ERR(fxs->pcm_base);

	fxs->isi_base = devm_platform_ioremap_resource_byname(pdev, "isi");
	if (IS_ERR(fxs->isi_base))
		fxs->isi_base = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(fxs->isi_base))
		return PTR_ERR(fxs->isi_base);

	/* Optional pinctrl default state (pcm_spi, pcm_spi_cs1) */
	pctrl = devm_pinctrl_get_select_default(&pdev->dev);
	if (IS_ERR(pctrl)) {
		ret = PTR_ERR(pctrl);
		if (ret == -EPROBE_DEFER)
			return ret;
		dev_dbg(&pdev->dev, "no default pinctrl state (%d)\n", ret);
	}

	/* Optional external SLIC reset GPIO */
	fxs->reset_gpio = devm_gpiod_get_optional(&pdev->dev, "reset",
						  GPIOD_OUT_HIGH);
	if (IS_ERR(fxs->reset_gpio))
		return PTR_ERR(fxs->reset_gpio);

	/* Optional PCM1 DMA IRQ (GIC_SPI 27); falls back to hrtimer if absent */
	ret = platform_get_irq_optional(pdev, 0);
	if (ret > 0)
		fxs->irq = ret;
	else if (ret == -EPROBE_DEFER)
		return ret;
	else
		fxs->irq = 0;

	/* Bind SCU and CHIP_SCU */
	ret = airoha_isi_bind_scu(fxs);
	if (ret)
		return ret;

	/* Allocate coherent Gen2 PCM1 DMA rings & slabs */
	ret = airoha_pcm_alloc_rings(fxs);
	if (ret)
		goto err_unbind_scu;

	/*
	 * Step 1: Start PCM1 interface clocks (PCLK 2.048 MHz / FSYNC 8 kHz)
	 * FIRST because PCM1 soft reset (SCU_RST_CTRL1 BIT(11)) must complete
	 * before ISI-SPI wrapper init and Si32192 PLL lock.
	 */
	ret = airoha_pcm_start_iface(fxs);
	if (ret)
		goto err_free_rings;

	/* Step 2: Configure SCU/CHIP_SCU routing and reset/enable ISI-SPI wrapper */
	ret = airoha_isi_init_hw(fxs);
	if (ret)
		goto err_free_rings;

	/* Step 3: Probe and initialize Si32192 in zero-blob ROM DSP mode */
	ret = si3219x_probe_and_init(fxs);
	if (ret)
		goto err_free_rings;

	/* Step 4: Start EN7581 PCM1 Gen2 15x12B DMA rings */
	ret = airoha_pcm_start_dma(fxs);
	if (ret)
		goto err_slic_down;

	/* Step 5: Register /dev/fxs0 and /sys/class/fxs/fxs0/ */
	ret = alloc_chrdev_region(&fxs->devt, 0, 1, "fxs");
	if (ret)
		goto err_slic_down;

	cdev_init(&fxs->cdev, &airoha_fxs_fops);
	fxs->cdev.owner = THIS_MODULE;
	ret = cdev_add(&fxs->cdev, fxs->devt, 1);
	if (ret)
		goto err_unreg_chrdev;

	fxs->fxs_class = class_create("fxs");
	if (IS_ERR(fxs->fxs_class)) {
		ret = PTR_ERR(fxs->fxs_class);
		fxs->fxs_class = NULL;
		goto err_del_cdev;
	}

	fxs->fxs_dev = device_create_with_groups(fxs->fxs_class, &pdev->dev,
						 fxs->devt, fxs,
						 airoha_fxs_groups, "fxs0");
	if (IS_ERR(fxs->fxs_dev)) {
		ret = PTR_ERR(fxs->fxs_dev);
		fxs->fxs_dev = NULL;
		goto err_destroy_class;
	}

	/* Step 6: Optional ALSA sound card */
	ret = airoha_fxs_alsa_init(fxs);
	if (ret) {
		dev_err(&pdev->dev, "ALSA registration failed: %d\n", ret);
		goto err_destroy_dev;
	}

	/* Step 7: Optional LED trigger "fxs0" */
#if IS_ENABLED(CONFIG_LEDS_TRIGGERS)
	led_trigger_register_simple("fxs0", &fxs->led_trig);
	airoha_fxs_update_led(fxs);
#endif

	/* Start 20 ms hook / ring-trip / ring-cadence supervision work */
	schedule_delayed_work(&fxs->poll_work,
			      msecs_to_jiffies(AIROHA_FXS_POLL_INTERVAL_MS));

	dev_info(&pdev->dev,
		 "Airoha EN7581 zero-blob FXS ready (/dev/fxs0, %s, TX=%u RX=%u, VBAT=%d mV)\n",
		 si3219x_part_name(fxs->chip_part),
		 fxs->tx_slot_bit, fxs->rx_slot_bit, fxs->last_vbat_mv);
	return 0;

err_destroy_dev:
	device_destroy(fxs->fxs_class, fxs->devt);
err_destroy_class:
	class_destroy(fxs->fxs_class);
err_del_cdev:
	cdev_del(&fxs->cdev);
err_unreg_chrdev:
	unregister_chrdev_region(fxs->devt, 1);
err_slic_down:
	si3219x_power_down(fxs);
err_free_rings:
	airoha_pcm_free_rings(fxs);
err_unbind_scu:
	airoha_isi_unbind_scu(fxs);
	return ret;
}

static void airoha_fxs_remove(struct platform_device *pdev)
{
	struct airoha_fxs *fxs = platform_get_drvdata(pdev);

	WRITE_ONCE(fxs->shutting_down, true);
	wake_up_interruptible_all(&fxs->rx_wait);
	wake_up_interruptible_all(&fxs->tx_wait);

	cancel_delayed_work_sync(&fxs->poll_work);

#if IS_ENABLED(CONFIG_LEDS_TRIGGERS)
	if (fxs->led_trig) {
		led_trigger_event(fxs->led_trig, LED_OFF);
		led_trigger_unregister_simple(fxs->led_trig);
		fxs->led_trig = NULL;
	}
#endif

	airoha_fxs_alsa_exit(fxs);

	if (fxs->fxs_dev) {
		device_destroy(fxs->fxs_class, fxs->devt);
		fxs->fxs_dev = NULL;
	}
	if (fxs->fxs_class) {
		class_destroy(fxs->fxs_class);
		fxs->fxs_class = NULL;
	}
	cdev_del(&fxs->cdev);
	unregister_chrdev_region(fxs->devt, 1);

	/* Safely discharge HV DC-DC and stop PCM DMA before freeing DMA slabs */
	si3219x_power_down(fxs);
	airoha_pcm_free_rings(fxs);
	airoha_isi_unbind_scu(fxs);
}

static void airoha_fxs_shutdown(struct platform_device *pdev)
{
	struct airoha_fxs *fxs = platform_get_drvdata(pdev);

	if (!fxs)
		return;

	WRITE_ONCE(fxs->shutting_down, true);
	cancel_delayed_work_sync(&fxs->poll_work);
	si3219x_power_down(fxs);
}

static const struct of_device_id airoha_fxs_of_match[] = {
	{ .compatible = "airoha,en7581-fxs-si32192" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, airoha_fxs_of_match);

static struct platform_driver airoha_fxs_driver = {
	.probe    = airoha_fxs_probe,
	.remove   = airoha_fxs_remove,
	.shutdown = airoha_fxs_shutdown,
	.driver   = {
		.name           = AIROHA_FXS_DRV_NAME,
		.of_match_table = airoha_fxs_of_match,
	},
};

module_platform_driver(airoha_fxs_driver);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Clean-Room Open Source Contributors");
MODULE_DESCRIPTION("Airoha EN7581 / Si32192 zero-blob FXS/POTS driver");
