// SPDX-License-Identifier: GPL-2.0-only
/*
 * Clean-room Airoha AN7581 XG-PON (ITU-T G.987) and XGS-PON (ITU-T G.9807.1)
 * MAC activation, hardware KEY_GEN derivation, AES-128 / AES-CMAC-128 data-key
 * exchange, and PLOAMd/PLOAMu state machine.
 *
 * Every function in this file expects p->lock to be held by the caller.
 */
#include <crypto/aes.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/overflow.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/unaligned.h>

#include "airoha_xpon.h"
#include "airoha_pon_phy.h"

#define XPON_XG_KEY_STATE_IDLE		0U
#define XPON_XG_KEY_STATE_WAIT_CONFIRM	1U
#define XPON_XG_KEY_STATE_ACTIVE	2U

#define XPON_XG_PLOAMD_MAX_DRAIN	20U
#define XPON_XG_ACK_OK			0x00U
#define XPON_XG_ACK_PROCESS_ERR		0x01U
#define XPON_XG_ACK_UNKNOWN_MSG		0x04U
#define XPON_XG_STOCK_BWM_CHK_CTRL	0x00820000U

static bool xgpon_stock_bwmap = true;
module_param(xgpon_stock_bwmap, bool, 0644);
MODULE_PARM_DESC(xgpon_stock_bwmap,
		 "Program stock XG(S)-PON DBG_BWM_CHK_CTRL baseline 0x00820000 (default true)");

static bool xpon_xg_is_bcast(const struct airoha_xpon_dev *p, u16 dst)
{
	return dst == XPON_XG_BROADCAST_ONU_ID ||
	       (p->mode == AIROHA_PON_XGSPON && dst == XPON_XG_ALL_ONU_ID);
}

static bool xpon_xg_has_serial(const struct airoha_xpon_dev *p)
{
	const u8 *s = p->auth.serial;

	return s[0] || s[1] || s[2] || s[3] || s[4] || s[5] || s[6] || s[7];
}

void xpon_xg_set_onu_state_unlocked(struct airoha_xpon_dev *p, u32 hw_state)
{
	u32 val;

	val = readl(p->xgpon + XPON_XG_ACTIVATION_ST);
	val = (val & ~XPON_XG_ACTIVATION_ST_MASK) |
	      (hw_state & XPON_XG_ACTIVATION_ST_MASK);
	writel(val, p->xgpon + XPON_XG_ACTIVATION_ST);

	switch (hw_state) {
	case XPON_XG_ACT_ST_O1:
		p->ploam_state = AIROHA_PLOAM_O1_INITIAL;
		break;
	case XPON_XG_ACT_ST_O2_3:
		p->ploam_state = p->xg_profile_ready ?
				 AIROHA_PLOAM_O3_SERIAL :
				 AIROHA_PLOAM_O2_STANDBY;
		break;
	case XPON_XG_ACT_ST_O4:
		p->ploam_state = AIROHA_PLOAM_O4_RANGING;
		break;
	case XPON_XG_ACT_ST_O5:
		p->ploam_state = AIROHA_PLOAM_O5_OPERATION;
		break;
	case XPON_XG_ACT_ST_O7:
		p->ploam_state = AIROHA_PLOAM_O7_EMERGENCY;
		break;
	default:
		break;
	}
}

void xpon_xg_program_identity_unlocked(struct airoha_xpon_dev *p)
{
	u8 reg_id[AIROHA_NL_REG_ID_LEN] = { 0 };
	unsigned int i;

	if (xpon_xg_has_serial(p)) {
		writel(get_unaligned_be32(p->auth.serial),
		       p->xgpon + XPON_XG_VENDOR_ID);
		writel(get_unaligned_be32(p->auth.serial + 4),
		       p->xgpon + XPON_XG_VS_SN);
	} else {
		writel(0, p->xgpon + XPON_XG_VENDOR_ID);
		writel(0, p->xgpon + XPON_XG_VS_SN);
	}

	if (p->auth.reg_id_len > 0)
		memcpy(reg_id, p->auth.reg_id_bytes,
		       min_t(size_t, p->auth.reg_id_len, sizeof(reg_id)));

	/* Hardware maps Registration-ID words in reverse 32-bit word order. */
	for (i = 0; i < 9; i++)
		writel(get_unaligned_be32(reg_id + (8 - i) * 4),
		       p->xgpon + XPON_XG_RGS_ID3_0 + i * 4);
}

static int xpon_xg_hw_key_gen(struct airoha_xpon_dev *p, u32 op)
{
	u32 st;
	int ret;

	writel(XPON_XG_INT_KEY_CAL_DONE, p->xgpon + XPON_XG_INT_STATUS);
	writel(op, p->xgpon + XPON_XG_KEY_GEN);
	ret = readl_poll_timeout_atomic(p->xgpon + XPON_XG_INT_STATUS, st,
					st & XPON_XG_INT_KEY_CAL_DONE, 1, 200);
	if (ret)
		return ret;
	writel(XPON_XG_INT_KEY_CAL_DONE, p->xgpon + XPON_XG_INT_STATUS);
	return 0;
}

static void xpon_xg_copy_key_bank(struct airoha_xpon_dev *p, u32 src, u32 dst)
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		writel(readl(p->xgpon + src + i * 4), p->xgpon + dst + i * 4);
}

static void xpon_xg_read_key_bytes(struct airoha_xpon_dev *p, u32 base,
				   u8 out[16])
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		put_unaligned_be32(readl(p->xgpon + base + (3 - i) * 4),
				   out + i * 4);
}

static void xpon_xg_write_key_bytes(struct airoha_xpon_dev *p, u32 base,
				    const u8 in[16])
{
	unsigned int i;

	for (i = 0; i < 4; i++)
		writel(get_unaligned_be32(in + (3 - i) * 4),
		       p->xgpon + base + i * 4);
}

int xpon_xg_program_activation_keys_unlocked(struct airoha_xpon_dev *p)
{
	/* ITU-T G.987.3 / G.9807.1 default MSK for O2/O3 activation epoch. */
	static const u32 default_msk[4] = {
		0xb5d432ebU, 0x538bb1b4U, 0xe95e6ee3U, 0x2437be54U,
	};
	unsigned int i;
	int ret;

	p->xg_keys_ready = false;

	/* Group 1: default MSK + standard 0x55555555 default PLOAM_IK. */
	for (i = 0; i < 4; i++)
		writel(default_msk[i], p->xgpon + XPON_XG_MSK_0 + i * 4);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_SK);
	if (ret)
		goto fail;
	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_OMCI_IK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0, XPON_XG_OIK1_0);

	for (i = 0; i < 4; i++)
		writel(0x55555555U, p->xgpon + XPON_XG_PIK1_0 + i * 4);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_KEK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0, XPON_XG_KEK1_0);

	/* Group 0: derived from Registration-ID + PON-Tag for O4/O5. */
	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_REGMSK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_REGMSK_0, XPON_XG_MSK_0);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_SK);
	if (ret)
		goto fail;
	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_OMCI_IK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0, XPON_XG_OIK0_0);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_PLOAM_IK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0, XPON_XG_PIK0_0);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_KEK);
	if (ret)
		goto fail;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0, XPON_XG_KEK0_0);

	/* Select group 1 for O2/O3; hardware switches to group 0 at O4. */
	writel(XPON_XG_SW_SET_PIK_EN | XPON_XG_SW_SET_PIK_IDX |
	       XPON_XG_SW_SET_OIK_EN | XPON_XG_SW_SET_OIK_IDX,
	       p->xgpon + XPON_XG_SW_SET_KIDX);
	p->xg_pon_tag0 = readl(p->xgpon + XPON_XG_PON_TAG_0);
	p->xg_pon_tag1 = readl(p->xgpon + XPON_XG_PON_TAG_1);
	p->xg_keys_ready = true;
	dev_info(p->dev,
		 "XG(S)-PON activation keys derived (PON-Tag=%08x%08x); group1 armed for O2/3\n",
		 p->xg_pon_tag1, p->xg_pon_tag0);
	return 0;

fail:
	dev_err(p->dev, "XG(S)-PON hardware KEY_GEN timed out (%d)\n", ret);
	return ret;
}

int xpon_xg_install_omci_msk_unlocked(struct airoha_xpon_dev *p,
				      const u8 key[16])
{
	u32 kidx, sw;
	bool next_oik1, next_pik1;
	int ret;

	if (p->mode != AIROHA_PON_XGPON && p->mode != AIROHA_PON_XGSPON)
		return -EOPNOTSUPP;

	kidx = readl(p->xgpon + XPON_XG_CUR_KIDX);
	next_oik1 = !(kidx & XPON_XG_CUR_OIK_IDX);
	next_pik1 = !(kidx & XPON_XG_CUR_PIK_IDX);

	xpon_xg_write_key_bytes(p, XPON_XG_MSK_0, key);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_SK);
	if (ret)
		return ret;
	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_OMCI_IK);
	if (ret)
		return ret;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0,
			      next_oik1 ? XPON_XG_OIK1_0 : XPON_XG_OIK0_0);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_PLOAM_IK);
	if (ret)
		return ret;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0,
			      next_pik1 ? XPON_XG_PIK1_0 : XPON_XG_PIK0_0);

	ret = xpon_xg_hw_key_gen(p, XPON_XG_KEY_GEN_KEK);
	if (ret)
		return ret;
	xpon_xg_copy_key_bank(p, XPON_XG_HW_GENK_0,
			      next_pik1 ? XPON_XG_KEK1_0 : XPON_XG_KEK0_0);

	sw = readl(p->xgpon + XPON_XG_SW_SET_KIDX);
	sw &= ~(XPON_XG_SW_SET_OIK_IDX | XPON_XG_SW_SET_OIK_EN);
	if (next_oik1)
		sw |= XPON_XG_SW_SET_OIK_IDX;
	sw |= XPON_XG_SW_SET_OIK_EN;
	writel(sw, p->xgpon + XPON_XG_SW_SET_KIDX);

	dev_info(p->dev,
		 "XG(S)-PON OMCI enhanced-security MSK installed; OIK switched to group%u\n",
		 next_oik1 ? 1U : 0U);
	return 0;
}

void xpon_xg_reset_data_keys_unlocked(struct airoha_xpon_dev *p)
{
	unsigned int i;
	u32 val;

	val = readl(p->xgpon + XPON_XG_AES_KEY_CTRL);
	writel(val & ~XPON_XG_AES_KEY_VALID, p->xgpon + XPON_XG_AES_KEY_CTRL);

	val = readl(p->xgpon + XPON_XG_AES_KEY_VLD);
	writel(val & ~XPON_XG_AES_UC_VLD_MASK, p->xgpon + XPON_XG_AES_KEY_VLD);

	for (i = 0; i < 4; i++) {
		writel(0, p->xgpon + XPON_XG_AES_UC_IDX0_KEY0 + i * 4);
		writel(0, p->xgpon + XPON_XG_AES_UC_IDX1_KEY0 + i * 4);
	}
	memzero_explicit(p->xg_data_keys, sizeof(p->xg_data_keys));
	memzero_explicit(p->xg_enc_data_key, sizeof(p->xg_enc_data_key));
	memzero_explicit(p->xg_confirm_digest, sizeof(p->xg_confirm_digest));
	p->xg_pending_key_idx = 0;
	p->xg_active_key_idx = 0;
	p->xg_key_state = XPON_XG_KEY_STATE_IDLE;
}

/* Built-in AES-128 ECB and RFC 4493 AES-CMAC-128 over 32-byte Key Confirm input. */
static int xpon_xg_aes128_ecb(const u8 key[16], const u8 in[16], u8 out[16])
{
	struct crypto_aes_ctx ctx;
	int ret;

	ret = aes_expandkey(&ctx, key, 16);
	if (ret)
		return ret;
	aes_encrypt(&ctx, out, in);
	memzero_explicit(&ctx, sizeof(ctx));
	return 0;
}

static void xpon_xg_cmac_shift_l(u8 out[16], const u8 in[16])
{
	u8 carry = 0;
	int i;

	for (i = 15; i >= 0; i--) {
		u8 next = (in[i] & 0x80U) ? 1U : 0U;

		out[i] = (u8)((in[i] << 1) | carry);
		carry = next;
	}
	if (in[0] & 0x80U)
		out[15] ^= 0x87U;
}

static int xpon_xg_aes128_cmac32(const u8 key[16], const u8 msg[32],
				 u8 digest[16])
{
	struct crypto_aes_ctx ctx;
	u8 zero[16] = { 0 }, l[16], k1[16], x[16], blk[16];
	unsigned int i;
	int ret;

	ret = aes_expandkey(&ctx, key, 16);
	if (ret)
		return ret;

	aes_encrypt(&ctx, l, zero);
	xpon_xg_cmac_shift_l(k1, l);

	aes_encrypt(&ctx, x, msg);
	for (i = 0; i < 16; i++)
		blk[i] = x[i] ^ msg[16 + i] ^ k1[i];
	aes_encrypt(&ctx, digest, blk);

	memzero_explicit(&ctx, sizeof(ctx));
	memzero_explicit(l, sizeof(l));
	memzero_explicit(k1, sizeof(k1));
	memzero_explicit(x, sizeof(x));
	memzero_explicit(blk, sizeof(blk));
	return 0;
}

static int xpon_xg_send_ploamu(struct airoha_xpon_dev *p, const u8 msg[44])
{
	u32 st;
	unsigned int i;

	if (atomic_read(&p->tx_disable_state) != 0 ||
	    atomic_read(&p->frontend_parked) != 0)
		return -EACCES;

	st = readl(p->xgpon + XPON_XG_PLOAMU_FIFO);
	if (st & XPON_XG_PLOAMU_FIFO_OVERRUN)
		return -EOVERFLOW;
	if ((st & XPON_PLOAMU_FIFO_AVAIL_MASK) < XPON_XG_PLOAMU_WORDS)
		return -ENOSPC;

	for (i = 0; i < XPON_XG_PLOAMU_WORDS; i++)
		writel(get_unaligned_be32(msg + i * 4),
		       p->xgpon + XPON_XG_PLOAMU_WDATA);
	wmb();
	return 0;
}

static u8 xpon_xg_cur_pik_idx(struct airoha_xpon_dev *p)
{
	return !!(readl(p->xgpon + XPON_XG_CUR_KIDX) & XPON_XG_CUR_PIK_IDX);
}

static int xpon_xg_send_ack(struct airoha_xpon_dev *p, u8 seq, u8 code)
{
	u8 msg[XPON_XG_PLOAMU_BYTES] = { 0 };

	msg[3] = xpon_xg_cur_pik_idx(p);
	msg[4] = (p->onu_id >> 8) & 0x03U;
	msg[5] = p->onu_id & 0xffU;
	msg[6] = XPON_PLOAMU_MSG_ACKNOWLEDGE;
	msg[7] = seq;
	msg[8] = code;
	return xpon_xg_send_ploamu(p, msg);
}

static int xpon_xg_send_registration(struct airoha_xpon_dev *p, u8 seq)
{
	u8 msg[XPON_XG_PLOAMU_BYTES] = { 0 };

	msg[3] = xpon_xg_cur_pik_idx(p);
	msg[4] = (p->onu_id >> 8) & 0x03U;
	msg[5] = p->onu_id & 0xffU;
	msg[6] = XPON_PLOAMU_MSG_REGISTRATION;
	msg[7] = seq;
	if (p->auth.reg_id_len > 0)
		memcpy(msg + 8, p->auth.reg_id_bytes,
		       min_t(size_t, p->auth.reg_id_len, AIROHA_NL_REG_ID_LEN));
	return xpon_xg_send_ploamu(p, msg);
}

static int xpon_xg_send_key_report(struct airoha_xpon_dev *p, u8 seq,
				   u8 report_type, u8 key_idx,
				   const u8 frag[16])
{
	u8 msg[XPON_XG_PLOAMU_BYTES] = { 0 };
	int ret;

	msg[3] = xpon_xg_cur_pik_idx(p);
	msg[4] = (p->onu_id >> 8) & 0x03U;
	msg[5] = p->onu_id & 0xffU;
	msg[6] = XPON_PLOAMU_MSG_KEY_REPORT;
	msg[7] = seq;
	msg[8] = report_type & 0x01U;
	msg[9] = key_idx & 0x03U;
	msg[10] = 0; /* fragment 0 */
	memcpy(msg + 12, frag, 16);

	ret = xpon_xg_send_ploamu(p, msg);
	if (!ret) {
		p->xg_key_rpt_cnt++;
		dev_info(p->dev,
			 "XG(S)-PON Key_Report sent: seq=%u type=%s idx=%u\n",
			 seq, report_type ? "confirm" : "generate", key_idx);
	}
	return ret;
}

static void xpon_xg_clear_nondefault_tconts(struct airoha_xpon_dev *p)
{
	unsigned int ch;

	for (ch = 1; ch < 32; ch++) {
		xpon_xg_write_tcont_unlocked(p, ch, XPON_XG_BROADCAST_ONU_ID,
					     false);
		if (READ_ONCE(p->tconts[ch].from_dt))
			WRITE_ONCE(p->tconts[ch].valid, 0);
		else
			memset(&p->tconts[ch], 0, sizeof(p->tconts[ch]));
	}
	smp_wmb();
}

static void xpon_xg_clear_err_regs(struct airoha_xpon_dev *p)
{
	writel(0xffffffffU, p->xgpon + XPON_XG_FIFO_ERR_STS);
	writel(0xffffffffU, p->xgpon + XPON_XG_TX_ERR_STS);
	writel(0xffffffffU, p->xgpon + XPON_XG_RX_ERR_STS);
	writel(0xffffffffU, p->xgpon + XPON_XG_DBG_BWM_CHK_STS);
	writel(XPON_XG_INT_BWM_ERR | XPON_XG_INT_FIFO_ERR |
	       XPON_XG_INT_TX_ERR | XPON_XG_INT_RX_ERR,
	       p->xgpon + XPON_XG_INT_STATUS);
}

static int xpon_xg_apply_profile(struct airoha_xpon_dev *p, const u8 *b)
{
	const struct airoha_pon_phy_ops *(*get_ops)(void);
	const struct airoha_pon_phy_ops *phy_ops = NULL;
	struct airoha_pon_phy_xg_profile prof = { 0 };
	bool xgspon = (p->mode == AIROHA_PON_XGSPON);
	u8 idx = b[4] & 0x03U;
	u8 ver = b[4] >> 4;
	u8 delim_len = b[6] & 0x0fU;
	u8 pream_len = b[15] & 0x0fU;
	u8 repeat = xgspon ? b[16] : (b[16] & 0x1fU);
	u32 total_len, len_reg, val, vld, pon_tag0, pon_tag1;
	int ret;

	/* G.9807.1 Table C.11.4: control bit 2 distinguishes 10G vs 2.5G US. */
	if (!!(b[4] & BIT(2)) != xgspon)
		return -EINVAL;
	if (delim_len > 8U || pream_len > 8U)
		return -EINVAL;

	total_len = (u32)pream_len * (u32)repeat + (u32)delim_len;
	len_reg = (idx < 2U) ? XPON_XG_US_PROF_LEN_01 : XPON_XG_US_PROF_LEN_23;
	val = readl(p->xgpon + len_reg);
	if (idx & 1U)
		val = (val & 0x0000ffffU) | ((total_len & 0xffffU) << 16);
	else
		val = (val & 0xffff0000U) | (total_len & 0xffffU);
	writel(val, p->xgpon + len_reg);

	prof.index = idx;
	prof.delim_len = delim_len;
	prof.pream_len = pream_len;
	prof.repeat = repeat;
	prof.fec_en = !!(b[5] & BIT(0));
	prof.pream[0] = get_unaligned_be32(b + 17);
	prof.pream[1] = get_unaligned_be32(b + 21);
	prof.delim[0] = get_unaligned_be32(b + 7);
	prof.delim[1] = get_unaligned_be32(b + 11);

	get_ops = symbol_get(airoha_pon_phy_get_ops);
	if (get_ops) {
		phy_ops = get_ops();
		if (phy_ops && phy_ops->set_xg_profile)
			ret = phy_ops->set_xg_profile(&prof);
		else
			ret = -EOPNOTSUPP;
		symbol_put(airoha_pon_phy_get_ops);
		if (ret)
			return ret;
	}

	/* PON_TAG_0 holds the last 4 bytes, PON_TAG_1 holds the first 4 bytes. */
	pon_tag0 = get_unaligned_be32(b + 29);
	pon_tag1 = get_unaligned_be32(b + 25);
	writel(pon_tag0, p->xgpon + XPON_XG_PON_TAG_0);
	writel(pon_tag1, p->xgpon + XPON_XG_PON_TAG_1);

	if ((p->ploam_state == AIROHA_PLOAM_O2_STANDBY ||
	     p->ploam_state == AIROHA_PLOAM_O3_SERIAL) &&
	    (!p->xg_keys_ready || p->xg_pon_tag0 != pon_tag0 ||
	     p->xg_pon_tag1 != pon_tag1)) {
		ret = xpon_xg_program_activation_keys_unlocked(p);
		if (ret)
			return ret;
	}

	xpon_xg_clear_err_regs(p);

	vld = readl(p->xgpon + XPON_XG_US_PROF_VLD);
	vld &= ~(0xf0U << (idx * 8U));
	vld |= BIT(idx * 8U) | ((u32)ver << (idx * 8U + 4U));
	writel(vld, p->xgpon + XPON_XG_US_PROF_VLD);

	p->xg_profile_ready = true;
	if (p->ploam_state == AIROHA_PLOAM_O2_STANDBY)
		p->ploam_state = AIROHA_PLOAM_O3_SERIAL;
	return 0;
}

static int xpon_xg_accept_assign_onu_id(struct airoha_xpon_dev *p, const u8 *b)
{
	u16 dst = get_unaligned_be16(b);
	u16 onu_id = ((u16)(b[4] & 0x03U) << 8) | b[5];
	int ret;

	if (!xpon_xg_is_bcast(p, dst))
		return -EINVAL;
	if (!xpon_xg_has_serial(p))
		return -EINVAL;
	if (memcmp(b + 6, p->auth.serial, 8) != 0)
		return -EINVAL;

	if (p->ploam_state == AIROHA_PLOAM_O4_RANGING ||
	    p->ploam_state == AIROHA_PLOAM_O5_OPERATION)
		return (p->onu_id == onu_id) ? 0 : -EINVAL;
	if (p->ploam_state != AIROHA_PLOAM_O2_STANDBY &&
	    p->ploam_state != AIROHA_PLOAM_O3_SERIAL)
		return -EINVAL;

	writel((onu_id & XPON_XG_ONU_ID_MASK) | XPON_XG_ONU_ID_VLD,
	       p->xgpon + XPON_XG_ONU_ID);
	ret = xpon_xg_write_gem_unlocked(p, onu_id, true, true);
	if (ret) {
		writel(XPON_XG_BROADCAST_ONU_ID, p->xgpon + XPON_XG_ONU_ID);
		return ret;
	}

	p->onu_id = onu_id;
	p->omci_gem = onu_id;
	p->omci_gem_set = true;
	p->omci_channel = 0;

	memset(&p->tconts[0], 0, sizeof(p->tconts[0]));
	p->tconts[0].alloc_id = onu_id;
	p->tconts[0].gem_or_llid = onu_id;
	p->tconts[0].pbit_override = 0xff;
	p->tconts[0].ani_tpid = 0x8100;
	WRITE_ONCE(p->tconts[0].valid, 1);
	smp_wmb();

	p->line_state = 1;
	xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O4);
	dev_info(p->dev,
		 "XG(S)-PON Assign_ONU-ID=%u committed with unicast OMCC GEM; entered O4\n",
		 onu_id);
	return 0;
}

static int xpon_xg_accept_ranging_time(struct airoha_xpon_dev *p, const u8 *b)
{
	u16 dst = get_unaligned_be16(b);
	bool xgspon = (p->mode == AIROHA_PON_XGSPON);
	bool absolute = !!(b[4] & BIT(0));
	bool positive = !(b[4] & BIT(1));
	u32 delay = get_unaligned_be32(b + 5);
	u32 eqd, adjusted;
	int ret;

	if (xgspon && delay > U32_MAX / 4U)
		return -ERANGE;
	eqd = xgspon ? (delay * 4U) : delay;

	if (p->ploam_state == AIROHA_PLOAM_O4_RANGING) {
		if (dst != p->onu_id || !absolute)
			return -EINVAL;
		p->xg_eqd = eqd;
		writel(eqd, p->xgpon + XPON_XG_EQD);
		xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O5);
		p->line_state = 2;
		if (p->netdev)
			netif_carrier_on(p->netdev);
		ret = xpon_xg_send_ack(p, b[3], XPON_XG_ACK_OK);
		xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_UP, 0, p->onu_id);
		dev_info(p->dev,
			 "XG(S)-PON Ranging_Time -> entered O5 (onu_id=%u eqd=0x%08x ack=%d)\n",
			 p->onu_id, eqd, ret);
		return ret;
	}

	if (p->ploam_state != AIROHA_PLOAM_O5_OPERATION)
		return -EINVAL;
	if (dst != p->onu_id && (absolute || !xpon_xg_is_bcast(p, dst)))
		return -EINVAL;

	if (absolute) {
		p->xg_eqd = eqd;
	} else if (positive) {
		if (check_add_overflow(p->xg_eqd, eqd, &adjusted))
			return -ERANGE;
		p->xg_eqd = adjusted;
	} else {
		p->xg_eqd -= min(eqd, p->xg_eqd);
	}
	writel(p->xg_eqd, p->xgpon + XPON_XG_EQD);

	if (dst == p->onu_id && eqd)
		return xpon_xg_send_ack(p, b[3], XPON_XG_ACK_OK);
	return 0;
}

static int xpon_xg_accept_alloc_id(struct airoha_xpon_dev *p, const u8 *b)
{
	u16 dst = get_unaligned_be16(b);
	u16 alloc_id = ((u16)(b[4] & 0x3fU) << 8) | b[5];
	u8 type = b[6];
	int ch, free_ch = -1, ret = -EINVAL;

	if (p->ploam_state != AIROHA_PLOAM_O5_OPERATION || dst != p->onu_id)
		return -EINVAL;

	/* T-CONT 0 permanently holds the default OMCC Alloc-ID (== ONU-ID). */
	if (alloc_id == p->onu_id)
		return xpon_xg_send_ack(p, b[3], XPON_XG_ACK_OK);

	if (type == XPON_PLOAM_ALLOC_ASSIGN) {
		for (ch = 1; ch < 32; ch++) {
			if (READ_ONCE(p->tconts[ch].valid) &&
			    READ_ONCE(p->tconts[ch].alloc_id) == alloc_id) {
				ret = xpon_xg_write_tcont_unlocked(p, (u32)ch,
								   alloc_id,
								   true);
				if (!ret)
					xpon_netlink_event(p,
							   AIROHA_XPON_EVENT_ALLOC_ASSIGNED,
							   (u32)ch, alloc_id);
				goto ack;
			}
			if (!READ_ONCE(p->tconts[ch].valid) && free_ch < 0)
				free_ch = ch;
		}
		if (free_ch < 0) {
			ret = -ENOSPC;
			goto ack;
		}
		ret = xpon_xg_write_tcont_unlocked(p, (u32)free_ch, alloc_id,
						   true);
		if (!ret) {
			u16 keep_gem = p->tconts[free_ch].gem_or_llid;
			u16 keep_vid = p->tconts[free_ch].outer_vid;

			memset(&p->tconts[free_ch], 0,
			       sizeof(p->tconts[free_ch]));
			p->tconts[free_ch].alloc_id = alloc_id;
			p->tconts[free_ch].gem_or_llid = keep_gem;
			p->tconts[free_ch].outer_vid = keep_vid;
			p->tconts[free_ch].pbit_override = 0xff;
			p->tconts[free_ch].ani_tpid = 0x8100;
			WRITE_ONCE(p->tconts[free_ch].valid, 1);
			smp_wmb();
			xpon_netlink_event(p, AIROHA_XPON_EVENT_ALLOC_ASSIGNED,
					   (u32)free_ch, alloc_id);
			dev_info(p->dev,
				 "XG(S)-PON Assign_Alloc-ID %u -> T-CONT %d\n",
				 alloc_id, free_ch);
		}
	} else if (type == XPON_XG_PLOAM_ALLOC_DEASSIGN) {
		ret = -ENOENT;
		for (ch = 1; ch < 32; ch++) {
			if (!READ_ONCE(p->tconts[ch].valid) ||
			    READ_ONCE(p->tconts[ch].alloc_id) != alloc_id)
				continue;
			ret = xpon_tcont_retire_unlocked(p, (u8)ch, true);
			if (!ret)
				xpon_netlink_event(p,
						   AIROHA_XPON_EVENT_TCONT_RETIRED,
						   (u32)ch, alloc_id);
			break;
		}
	}

ack:
	if (ret) {
		xpon_xg_send_ack(p, b[3], XPON_XG_ACK_PROCESS_ERR);
		return ret;
	}
	return xpon_xg_send_ack(p, b[3], XPON_XG_ACK_OK);
}

static int xpon_xg_activate_us_data_key(struct airoha_xpon_dev *p, u8 key_idx)
{
	u32 val, st;
	int ret;

	writel(XPON_INT_AES_KEY_SWITCH_DONE, p->xgpon + XPON_XG_INT_STATUS);
	val = readl(p->xgpon + XPON_XG_AES_KEY_CTRL);
	val &= ~(XPON_XG_AES_KEY_VALID | XPON_XG_AES_KEY_IDX);
	if (key_idx == 2U)
		val |= XPON_XG_AES_KEY_IDX;
	writel(val, p->xgpon + XPON_XG_AES_KEY_CTRL);

	ret = readl_poll_timeout_atomic(p->xgpon + XPON_XG_INT_STATUS, st,
					st & XPON_INT_AES_KEY_SWITCH_DONE,
					1, 3000);
	if (!ret)
		writel(XPON_INT_AES_KEY_SWITCH_DONE,
		       p->xgpon + XPON_XG_INT_STATUS);
	return 0;
}

static void xpon_xg_retire_other_data_key(struct airoha_xpon_dev *p,
					  u8 active_idx)
{
	u8 old_idx = (active_idx == 1U) ? 2U : 1U;
	u32 base = (old_idx == 1U) ? XPON_XG_AES_UC_IDX0_KEY0 :
				     XPON_XG_AES_UC_IDX1_KEY0;
	u32 vbit = (old_idx == 1U) ? XPON_XG_AES_UC_IDX0_VLD :
				     XPON_XG_AES_UC_IDX1_VLD;
	unsigned int i;

	writel(readl(p->xgpon + XPON_XG_AES_KEY_VLD) & ~vbit,
	       p->xgpon + XPON_XG_AES_KEY_VLD);
	for (i = 0; i < 4; i++)
		writel(0, p->xgpon + base + i * 4);
	memzero_explicit(p->xg_data_keys[old_idx - 1U], 16);
}

static int xpon_xg_handle_key_control(struct airoha_xpon_dev *p, const u8 *b)
{
	static const u8 key_name[16] = "3141592653589793";
	u16 dst = get_unaligned_be16(b);
	u8 ctrl = b[5] & 0x01U;
	u8 key_idx = b[6] & 0x03U;
	u8 key_len = b[7];
	u8 kek[16] = { 0 }, cmac_in[32] = { 0 };
	bool repeated;
	u32 base, vbit;
	int ret;

	if (p->ploam_state != AIROHA_PLOAM_O5_OPERATION || dst != p->onu_id)
		return -EINVAL;

	p->xg_key_ctrl_cnt++;
	if (key_idx != 1U && key_idx != 2U)
		return -EINVAL;
	if (!key_len) /* 0 requests 256-bit key; hardware slots are 128-bit */
		return -EOPNOTSUPP;

	xpon_xg_read_key_bytes(p, xpon_xg_cur_pik_idx(p) ? XPON_XG_KEK1_0 :
							   XPON_XG_KEK0_0,
			       kek);

	if (ctrl == 0U) {
		repeated = (p->xg_key_state == XPON_XG_KEY_STATE_WAIT_CONFIRM &&
			    p->xg_pending_key_idx == key_idx);
		if (p->xg_key_state == XPON_XG_KEY_STATE_WAIT_CONFIRM &&
		    !repeated) {
			ret = -EBUSY;
			goto out;
		}
		if (!repeated) {
			get_random_bytes(p->xg_data_keys[key_idx - 1U], 16);
			ret = xpon_xg_aes128_ecb(kek,
						 p->xg_data_keys[key_idx - 1U],
						 p->xg_enc_data_key);
			if (ret)
				goto out;
			base = (key_idx == 1U) ? XPON_XG_AES_UC_IDX0_KEY0 :
						 XPON_XG_AES_UC_IDX1_KEY0;
			xpon_xg_write_key_bytes(p, base,
						p->xg_data_keys[key_idx - 1U]);
			wmb();
			p->xg_pending_key_idx = key_idx;
			p->xg_key_state = XPON_XG_KEY_STATE_WAIT_CONFIRM;
		}
		ret = xpon_xg_send_key_report(p, b[3], 0U, key_idx,
					      p->xg_enc_data_key);
		if (ret)
			goto out;
		vbit = (key_idx == 1U) ? XPON_XG_AES_UC_IDX0_VLD :
					 XPON_XG_AES_UC_IDX1_VLD;
		writel(readl(p->xgpon + XPON_XG_AES_KEY_VLD) | vbit,
		       p->xgpon + XPON_XG_AES_KEY_VLD);
		goto out;
	}

	/* ctrl == 1: Confirm existing pending key and switch active slot. */
	repeated = (p->xg_key_state == XPON_XG_KEY_STATE_ACTIVE &&
		    p->xg_active_key_idx == key_idx);
	if (!repeated) {
		if (p->xg_key_state != XPON_XG_KEY_STATE_WAIT_CONFIRM ||
		    p->xg_pending_key_idx != key_idx) {
			ret = -EINVAL;
			goto out;
		}
		memcpy(cmac_in, p->xg_data_keys[key_idx - 1U], 16);
		memcpy(cmac_in + 16, key_name, 16);
		ret = xpon_xg_aes128_cmac32(kek, cmac_in, p->xg_confirm_digest);
		if (ret)
			goto out;

		xpon_xg_activate_us_data_key(p, key_idx);
		xpon_xg_retire_other_data_key(p, key_idx);
		p->xg_active_key_idx = key_idx;
		p->active_key_slot = key_idx - 1U;
		p->xg_key_state = XPON_XG_KEY_STATE_ACTIVE;
		xpon_netlink_event(p, AIROHA_XPON_EVENT_KEY_ROTATED,
				   p->active_key_slot, 0);
	}
	ret = xpon_xg_send_key_report(p, b[3], 1U, key_idx,
				      p->xg_confirm_digest);

out:
	memzero_explicit(kek, sizeof(kek));
	memzero_explicit(cmac_in, sizeof(cmac_in));
	if (ret)
		dev_warn_ratelimited(p->dev,
			"XG(S)-PON Key_Control failed: seq=%u ctrl=%u idx=%u len=%u ret=%d\n",
			b[3], ctrl, key_idx, key_len, ret);
	return ret;
}

static void xpon_xg_deactivate_unlocked(struct airoha_xpon_dev *p, u32 reason,
					bool emergency_o7)
{
	if (p->line_state == 2)
		xpon_netlink_event(p, AIROHA_XPON_EVENT_LINE_DOWN, reason, 0);
	if (p->netdev)
		netif_carrier_off(p->netdev);

	writel(XPON_XG_BROADCAST_ONU_ID, p->xgpon + XPON_XG_ONU_ID);
	xpon_xg_reset_data_keys_unlocked(p);
	xpon_xg_clear_nondefault_tconts(p);
	WRITE_ONCE(p->tconts[0].valid, 0);
	smp_wmb();

	p->onu_id = XPON_XG_BROADCAST_ONU_ID;
	p->omci_gem = 0;
	p->omci_gem_set = false;
	p->xg_eqd = 0;
	p->xg_profile_ready = false;
	p->xg_keys_ready = false;
	p->line_state = 0;

	if (emergency_o7) {
		writel(0, p->xgpon + XPON_XG_US_PROF_VLD);
		xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O7);
	} else {
		xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O2_3);
	}
}

void xpon_xg_mac_init_unlocked(struct airoha_xpon_dev *p, u32 mode)
{
	u32 val;

	writel(0, p->xgpon + XPON_XG_INT_ENABLE);

	/* Release active-low MAC reset and clear MBI/MPI stop bits. */
	val = readl(p->xgpon + XPON_XG_SW_RST);
	writel(val | XPON_XG_SW_RST_N, p->xgpon + XPON_XG_SW_RST);
	wmb();
	udelay(10);

	val = readl(p->xgpon + XPON_XG_MBI_MPI_STOP_V2);
	writel(val & ~XPON_XG_MBI_MPI_STOP_ALL,
	       p->xgpon + XPON_XG_MBI_MPI_STOP_V2);
	writel(0, p->xgpon + XPON_XG_US_PROF_VLD);

	/* Response time (in 64 upstream bit periods): 0x0551 XG, 0x1600 XGS. */
	val = readl(p->xgpon + XPON_XG_RSP_TIME);
	val = (val & ~XPON_XG_RSP_TIME_MASK) |
	      (mode == AIROHA_PON_XGSPON ? XPON_XG_RSP_TIME_XGSPON :
					   XPON_XG_RSP_TIME_XGPON);
	writel(val, p->xgpon + XPON_XG_RSP_TIME);

	/* Let hardware emit cycle-accurate O2/3 SN and O4 Ranging bursts. */
	val = readl(p->xgpon + XPON_XG_O23_O4_PLOAMU_CTRL);
	writel(val & ~XPON_XG_O23_O4_SW_REPLY,
	       p->xgpon + XPON_XG_O23_O4_PLOAMU_CTRL);

	/* Enable hardware OMCI MIC generation/verification and O5.2 idle-only. */
	val = readl(p->xgpon + XPON_XG_DBG_CAP_SETTING);
	val |= XPON_XG_DBG_O52_IDLE_ONLY |
	       XPON_XG_DBG_HW_US_OMCI_MIC |
	       XPON_XG_DBG_HW_DS_OMCI_MIC;
	writel(val, p->xgpon + XPON_XG_DBG_CAP_SETTING);

	/* Disable uncontrolled auto TX late resync (software manages resync). */
	val = readl(p->xgpon + XPON_XG_DBG_RESYNC);
	writel(val & ~XPON_XG_DBG_TX_LATE_EN, p->xgpon + XPON_XG_DBG_RESYNC);

	/* Apply stock BWmap check control baseline to avoid spurious BWM_ERR. */
	if (READ_ONCE(xgpon_stock_bwmap))
		writel(XPON_XG_STOCK_BWM_CHK_CTRL,
		       p->xgpon + XPON_XG_DBG_BWM_CHK_CTRL);
	p->xg_fifo_err_masked = false;

	xpon_xg_program_identity_unlocked(p);
	xpon_xg_reset_data_keys_unlocked(p);
	writel(XPON_XG_BROADCAST_ONU_ID, p->xgpon + XPON_XG_ONU_ID);
	xpon_xg_clear_nondefault_tconts(p);

	p->onu_id = XPON_XG_BROADCAST_ONU_ID;
	p->omci_gem = 0;
	p->omci_gem_set = false;
	p->xg_eqd = 0;
	p->xg_profile_ready = false;
	p->xg_keys_ready = false;
	p->xg_pon_tag0 = 0;
	p->xg_pon_tag1 = 0;

	xpon_xg_set_onu_state_unlocked(p, XPON_XG_ACT_ST_O2_3);

	/* Drain any stale words left in PLOAMd FIFO and clear W1C error flags. */
	while ((readl(p->xgpon + XPON_XG_PLOAMD_FIFO) &
		XPON_PLOAMD_FIFO_USED_MASK) >= XPON_XG_PLOAMD_WORDS) {
		unsigned int i;

		for (i = 0; i < XPON_XG_PLOAMD_WORDS; i++)
			(void)readl(p->xgpon + XPON_XG_PLOAMD_RDATA);
	}
	xpon_xg_clear_err_regs(p);

	dev_info(p->dev,
		 "XG(S)-PON MAC initialized (mode=%u rsp=0x%x cap=0x%x state=O2/3)\n",
		 mode, readl(p->xgpon + XPON_XG_RSP_TIME) & XPON_XG_RSP_TIME_MASK,
		 readl(p->xgpon + XPON_XG_DBG_CAP_SETTING));
}

void xpon_xg_handle_ploamd_unlocked(struct airoha_xpon_dev *p)
{
	unsigned int msg;

	for (msg = 0; msg < XPON_XG_PLOAMD_MAX_DRAIN; msg++) {
		u8 b[XPON_XG_PLOAMD_BYTES];
		u32 fifo, i;
		u16 dst;
		int ret = -EOPNOTSUPP;

		fifo = readl(p->xgpon + XPON_XG_PLOAMD_FIFO);
		if ((fifo & XPON_PLOAMD_FIFO_USED_MASK) < XPON_XG_PLOAMD_WORDS)
			break;

		for (i = 0; i < XPON_XG_PLOAMD_WORDS; i++)
			put_unaligned_be32(readl(p->xgpon + XPON_XG_PLOAMD_RDATA),
					   b + i * 4);

		/* Hardware places the MIC verification verdict in byte 51 bit 0. */
		if (!(b[XPON_XG_PLOAMD_BYTES - 1] & BIT(0))) {
			p->xg_ploamd_rej++;
			continue;
		}

		dst = get_unaligned_be16(b);
		switch (b[2]) {
		case XPON_PLOAM_MSG_OVERHEAD_PROFILE:
			if (dst != p->onu_id && !xpon_xg_is_bcast(p, dst))
				ret = -EADDRNOTAVAIL;
			else
				ret = xpon_xg_apply_profile(p, b);
			break;
		case XPON_PLOAM_MSG_ASSIGN_ONU_ID:
			ret = xpon_xg_accept_assign_onu_id(p, b);
			break;
		case XPON_PLOAM_MSG_RANGING_TIME:
			ret = xpon_xg_accept_ranging_time(p, b);
			break;
		case XPON_PLOAM_MSG_ASSIGN_ALLOC_ID:
			ret = xpon_xg_accept_alloc_id(p, b);
			break;
		case XPON_PLOAM_MSG_REQ_REGISTRATION:
			if (p->ploam_state != AIROHA_PLOAM_O5_OPERATION ||
			    dst != p->onu_id)
				ret = -EINVAL;
			else
				ret = xpon_xg_send_registration(p, b[3]);
			if (ret == -EACCES)
				ret = 0;
			break;
		case XPON_PLOAM_MSG_KEY_CONTROL:
			ret = xpon_xg_handle_key_control(p, b);
			break;
		case XPON_PLOAM_MSG_DEACTIVATE_ONU:
			if (dst == p->onu_id ||
			    dst == XPON_XG_BROADCAST_ONU_ID ||
			    dst == XPON_XG_ALL_ONU_ID) {
				xpon_xg_deactivate_unlocked(
					p, XPON_PLOAM_MSG_DEACTIVATE_ONU, false);
				ret = 0;
			} else {
				ret = -EINVAL;
			}
			break;
		case XPON_PLOAM_MSG_DISABLE_SN:
			if (b[4] == 0xffU &&
			    (!xpon_xg_has_serial(p) ||
			     memcmp(b + 5, p->auth.serial, 8) == 0)) {
				xpon_xg_deactivate_unlocked(
					p, XPON_PLOAM_MSG_DISABLE_SN, true);
				ret = 0;
			} else if ((b[4] == 0x00U || b[4] == 0x0fU) &&
				   p->ploam_state == AIROHA_PLOAM_O7_EMERGENCY) {
				xpon_xg_set_onu_state_unlocked(
					p, XPON_XG_ACT_ST_O2_3);
				ret = 0;
			} else {
				ret = -EINVAL;
			}
			break;
		default:
			if (p->ploam_state == AIROHA_PLOAM_O5_OPERATION &&
			    dst == p->onu_id && b[2] != 0U) {
				dev_info_ratelimited(p->dev,
					"XG(S)-PON unsupported unicast PLOAMd msg=0x%02x seq=%u; replying ACK(0x04)\n",
					b[2], b[3]);
				ret = xpon_xg_send_ack(p, b[3],
						       XPON_XG_ACK_UNKNOWN_MSG);
			} else {
				ret = -EOPNOTSUPP;
			}
			break;
		}

		if (!ret)
			p->xg_ploamd_ok++;
		else
			p->xg_ploamd_rej++;

		if (fifo & XPON_XG_PLOAMD_FIFO_OVERRUN)
			dev_warn_ratelimited(p->dev,
				"XG(S)-PON PLOAMd FIFO overrun\n");
	}
}
