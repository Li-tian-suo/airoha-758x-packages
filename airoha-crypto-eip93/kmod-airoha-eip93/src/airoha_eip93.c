// SPDX-License-Identifier: GPL-2.0-only
/*
 * Airoha EIP-93 crypto engine driver (0x1fb70000).
 *
 * Real, synchronous implementation of AES-ECB / AES-CBC / AES-CTR through
 * the Linux Crypto API skcipher interface.  Each request is copied into a
 * coherent DMA bounce buffer, one EIP-93 command descriptor is submitted to
 * the packet engine ring, and completion is polled through PE_RD_COUNT.
 *
 * Status of the broader scope:
 *   - skcipher: ecb(aes), cbc(aes), ctr(aes) implemented with mandatory
 *     boot-time NIST FIPS-197 / SP 800-38A AES-128/192/256 KAT self-test.
 *     If KAT fails, the driver fails closed without registering skciphers.
 *   - ahash: NOT registered in this revision (the digest output/state
 *     sequencing of hash-only SA records is not verified).  Lookups for
 *     ahash algorithms fall through to the generic implementations.
 *   - XFRM / IPsec ESP offload: not implemented.
 * No zero-copy or async stubs are registered.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/dma-mapping.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/scatterlist.h>
#include <linux/string.h>
#include <linux/delay.h>
#include <linux/clk.h>
#include <linux/reset.h>
#include <linux/atomic.h>
#include <linux/sysfs.h>
#include <crypto/aes.h>
#include <crypto/skcipher.h>
#include <crypto/internal/skcipher.h>

#include "airoha_soc_map.h"
#include "airoha_eip93_hw.h"

#define EIP93_RING_SIZE		32U
#define EIP93_MAX_SG		32
#define EIP93_POLL_TIMEOUT_US	100000U

struct airoha_eip93 {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	struct reset_control *rst;
	struct mutex lock;		/* one outstanding descriptor at a time */
	struct eip93_desc *cdr;		/* command descriptor ring */
	struct eip93_desc *rdr;		/* result descriptor ring */
	dma_addr_t cdr_dma;
	dma_addr_t rdr_dma;
	u32 cd_idx;
	u32 rd_idx;

	bool kat_passed;
	bool registered;
	atomic64_t ops_enc;
	atomic64_t ops_dec;
	atomic64_t timeouts;
};

struct eip93_tfm_ctx {
	struct airoha_eip93 *dev;
	struct eip93_sa *sa_enc;
	struct eip93_sa *sa_dec;
	dma_addr_t sa_enc_dma;
	dma_addr_t sa_dec_dma;
	u32 mode;			/* EIP93_MODE_* */
	u32 ivsize;
};

static struct airoha_eip93 *g_eip93;

/* ---------------------------------------------------------------------- */
/* Engine programming                                                     */
/* ---------------------------------------------------------------------- */

static void eip93_sa_build(struct eip93_sa *sa, u32 mode, bool decrypt,
			   const u8 *key, unsigned int keylen)
{
	u32 c0 = 0, c1 = 0;

	memset(sa, 0, sizeof(*sa));
	if (decrypt)
		c0 |= EIP93_SA0_DIRECTION;
	c0 |= EIP93_PAD_TYPE_3 << EIP93_SA0_PADTYPE_SHIFT;
	c0 |= EIP93_CIPHER_AES << EIP93_SA0_CIPHER_SHIFT;
	c0 |= EIP93_HASH_NONE << EIP93_SA0_HASH_SHIFT;
	c0 |= 2U << EIP93_SA0_IVSOURCE_SHIFT;	/* state IV from stateAddr */
	if (mode != EIP93_MODE_ECB)
		c0 |= EIP93_SA0_SAVEIV;

	c1 |= (mode & 0x3U) << EIP93_SA1_CIPHER_MODE_SHIFT;
	c1 |= ((keylen >> 3) & 0x7U) << EIP93_SA1_AES_KEYLEN_SHIFT;

	sa->sa_cmd0 = c0;
	sa->sa_cmd1 = c1;
	memcpy(sa->key, key, keylen);
	sa->seq_num_mask[0] = 0xffffffffU;
}

static void eip93_engine_init(struct airoha_eip93 *dev)
{
	void __iomem *b = dev->base;
	u32 val;

	/* reset packet engine and rings, mode 3, CDR update enabled */
	val = EIP93_PE_CONFIG_RESET_PE | EIP93_PE_CONFIG_RESET_RING |
	      (3U << EIP93_PE_CONFIG_MODE_SHIFT) |
	      EIP93_PE_CONFIG_CDR_UPDATE;
	writel(val, b + EIP93_PE_CONFIG);
	udelay(10);
	val &= ~(EIP93_PE_CONFIG_RESET_PE | EIP93_PE_CONFIG_RESET_RING);
	writel(val, b + EIP93_PE_CONFIG);

	memset(dev->cdr, 0, EIP93_RING_SIZE * sizeof(*dev->cdr));
	memset(dev->rdr, 0, EIP93_RING_SIZE * sizeof(*dev->rdr));
	dev->cd_idx = 0;
	dev->rd_idx = 0;

	writel(0, b + EIP93_PE_ENDIAN_CONFIG);
	writel(0, b + EIP93_INT_CFG);
	writel(EIP93_CLK_PE | EIP93_CLK_AES | EIP93_CLK_HASH,
	       b + EIP93_PE_CLOCK_CTRL);

	writel((128U << EIP93_BUF_INPUT_SHIFT) |
	       (128U << EIP93_BUF_OUTPUT_SHIFT), b + EIP93_PE_BUF_THRESH);

	writel(0xffffffffU, b + EIP93_INT_CLR);
	writel(0xffffffffU, b + EIP93_MASK_DISABLE);

	writel(((EIP93_RING_SIZE - 8U) & EIP93_RING_THR_CDR_MASK) |
	       (5U << EIP93_RING_THR_RD_TIMEOUT_SHIFT) |
	       EIP93_RING_THR_EN_TIMEOUT, b + EIP93_PE_RING_THRESH);

	writel(lower_32_bits(dev->cdr_dma), b + EIP93_PE_CDR_BASE);
	writel(lower_32_bits(dev->rdr_dma), b + EIP93_PE_RDR_BASE);
	writel(((EIP93_RING_SIZE - 1U) & EIP93_RING_CFG_SIZE_MASK) |
	       ((sizeof(struct eip93_desc) / 4U) << EIP93_RING_CFG_OFFSET_SHIFT),
	       b + EIP93_PE_RING_CONFIG);
	wmb();
}

/* Submit one descriptor built in @d and wait for the result descriptor. */
static int eip93_submit(struct airoha_eip93 *dev, const struct eip93_desc *d)
{
	struct eip93_desc *cd, *rd;
	u32 idx, val, err;
	int ret;

	idx = dev->cd_idx;
	cd = &dev->cdr[idx];
	memset(cd, 0, sizeof(*cd));
	memcpy(cd, d, sizeof(*cd));
	dev->cd_idx = (idx + 1) % EIP93_RING_SIZE;
	memset(&dev->rdr[dev->rd_idx], 0, sizeof(*rd));

	dma_wmb();
	writel(1, dev->base + EIP93_PE_CD_COUNT);

	ret = readl_poll_timeout(dev->base + EIP93_PE_RD_COUNT, val,
				 val & EIP93_RD_COUNT_MASK, 10,
				 EIP93_POLL_TIMEOUT_US);
	if (ret) {
		atomic64_inc(&dev->timeouts);
		dev_err_ratelimited(dev->dev,
				    "EIP93 descriptor timeout (pe_status=%#x int=%#x); resetting engine\n",
				    readl(dev->base + EIP93_PE_STATUS),
				    readl(dev->base + EIP93_INT_UNMASK_STAT));
		eip93_engine_init(dev);
		return -ETIMEDOUT;
	}

	rd = &dev->rdr[dev->rd_idx];
	dev->rd_idx = (dev->rd_idx + 1) % EIP93_RING_SIZE;
	dma_rmb();
	if (!(rd->ctrl_stat & EIP93_DESC_PE_READY)) {
		dev_err_ratelimited(dev->dev,
				    "EIP93 result missing PE_READY (ctrl_stat=%#x); resetting engine\n",
				    rd->ctrl_stat);
		eip93_engine_init(dev);
		return -EIO;
	}
	err = (rd->ctrl_stat >> EIP93_DESC_ERR_SHIFT) & EIP93_DESC_ERR_MASK;
	writel(1, dev->base + EIP93_PE_RD_COUNT);
	if (err) {
		dev_err_ratelimited(dev->dev, "EIP93 error status %#x\n", err);
		eip93_engine_init(dev);
		return -EIO;
	}
	return 0;
}

/* ---------------------------------------------------------------------- */
/* Boot-time NIST FIPS-197 / SP 800-38A KAT self-test                     */
/* ---------------------------------------------------------------------- */

static int eip93_run_single_kat(struct airoha_eip93 *dev, u32 mode,
				const char *mode_name, const u8 *key,
				unsigned int keylen, const u8 *iv,
				const u8 *pt, const u8 *expected_ct,
				bool decrypt)
{
	struct eip93_sa *sa = NULL;
	struct eip93_sa_state *state = NULL;
	u8 *in = NULL, *out = NULL;
	dma_addr_t sa_dma = 0, state_dma = 0, in_dma = 0, out_dma = 0;
	struct eip93_desc d = { 0 };
	const u8 *src_blk = decrypt ? expected_ct : pt;
	const u8 *exp_blk = decrypt ? pt : expected_ct;
	int ret;

	sa = dma_alloc_coherent(dev->dev, sizeof(*sa), &sa_dma, GFP_KERNEL);
	in = dma_alloc_coherent(dev->dev, AES_BLOCK_SIZE, &in_dma, GFP_KERNEL);
	out = dma_alloc_coherent(dev->dev, AES_BLOCK_SIZE, &out_dma, GFP_KERNEL);
	if (iv)
		state = dma_alloc_coherent(dev->dev, sizeof(*state),
					   &state_dma, GFP_KERNEL);
	if (!sa || !in || !out || (iv && !state)) {
		ret = -ENOMEM;
		goto out;
	}

	eip93_sa_build(sa, mode, decrypt, key, keylen);
	memcpy(in, src_blk, AES_BLOCK_SIZE);
	memset(out, 0, AES_BLOCK_SIZE);
	if (state) {
		memset(state, 0, sizeof(*state));
		memcpy(state->iv, iv, AES_BLOCK_SIZE);
	}

	d.ctrl_stat = EIP93_DESC_HOST_READY;
	d.src_addr = lower_32_bits(in_dma);
	d.dst_addr = lower_32_bits(out_dma);
	d.sa_addr = lower_32_bits(sa_dma);
	d.state_addr = state ? lower_32_bits(state_dma) : 0;
	d.user_id = 0;
	d.length = (AES_BLOCK_SIZE & EIP93_DESC_LEN_MASK) |
		   EIP93_DESC_LEN_HOST_READY;

	mutex_lock(&dev->lock);
	ret = eip93_submit(dev, &d);
	mutex_unlock(&dev->lock);
	if (ret) {
		dev_err(dev->dev, "EIP93 KAT %s-%u %s submit failed: %d\n",
			mode_name, keylen * 8U, decrypt ? "dec" : "enc", ret);
		goto out;
	}

	dma_rmb();
	if (memcmp(out, exp_blk, AES_BLOCK_SIZE) != 0) {
		dev_err(dev->dev,
			"EIP93 KAT MISMATCH %s-%u %s (got %*phN, expected %*phN)\n",
			mode_name, keylen * 8U, decrypt ? "dec" : "enc",
			AES_BLOCK_SIZE, out, AES_BLOCK_SIZE, exp_blk);
		ret = -EBADMSG;
	}

out:
	if (state)
		dma_free_coherent(dev->dev, sizeof(*state), state, state_dma);
	if (out)
		dma_free_coherent(dev->dev, AES_BLOCK_SIZE, out, out_dma);
	if (in)
		dma_free_coherent(dev->dev, AES_BLOCK_SIZE, in, in_dma);
	if (sa)
		dma_free_coherent(dev->dev, sizeof(*sa), sa, sa_dma);
	return ret;
}

static int eip93_selftest_kat(struct airoha_eip93 *dev)
{
	/* Official NIST FIPS-197 / SP 800-38A F.1/F.2/F.5 vectors */
	static const u8 pt[16] = {
		0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
		0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
	};
	static const u8 iv_cbc[16] = {
		0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
		0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
	};
	static const u8 iv_ctr[16] = {
		0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
		0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
	};
	static const u8 key128[16] = {
		0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
		0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
	};
	static const u8 key192[24] = {
		0x8e, 0x73, 0xb0, 0xf7, 0xda, 0x0e, 0x64, 0x52,
		0xc8, 0x10, 0xf3, 0x2b, 0x80, 0x90, 0x79, 0xe5,
		0x62, 0xf8, 0xea, 0xd2, 0x52, 0x2c, 0x6b, 0x7b,
	};
	static const u8 key256[32] = {
		0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
		0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
		0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
		0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4,
	};
	static const struct {
		u32 mode;
		const char *name;
		const u8 *key;
		unsigned int keylen;
		const u8 *iv;
		u8 ct[16];
	} vectors[] = {
		{ EIP93_MODE_ECB, "ecb(aes)", key128, 16, NULL,
		  { 0x3a, 0xd7, 0x7b, 0xb4, 0x0d, 0x7a, 0x36, 0x60,
		    0xa8, 0x9e, 0xca, 0xf3, 0x24, 0x66, 0xef, 0x97 } },
		{ EIP93_MODE_ECB, "ecb(aes)", key192, 24, NULL,
		  { 0xbd, 0x33, 0x4f, 0x1d, 0x6e, 0x45, 0xf2, 0x5f,
		    0xf7, 0x12, 0xa2, 0x14, 0x57, 0x1f, 0xa5, 0xcc } },
		{ EIP93_MODE_ECB, "ecb(aes)", key256, 32, NULL,
		  { 0xf3, 0xee, 0xd1, 0xbd, 0xb5, 0xd2, 0xa0, 0x3c,
		    0x06, 0x4b, 0x5a, 0x7e, 0x3d, 0xb1, 0x81, 0xf8 } },
		{ EIP93_MODE_CBC, "cbc(aes)", key128, 16, iv_cbc,
		  { 0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
		    0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d } },
		{ EIP93_MODE_CBC, "cbc(aes)", key192, 24, iv_cbc,
		  { 0x4f, 0x02, 0x1d, 0xb2, 0x43, 0xbc, 0x63, 0x3d,
		    0x71, 0x78, 0x18, 0x3a, 0x9f, 0xa0, 0x71, 0xe8 } },
		{ EIP93_MODE_CBC, "cbc(aes)", key256, 32, iv_cbc,
		  { 0xf5, 0x8c, 0x4c, 0x04, 0xd6, 0xe5, 0xf1, 0xba,
		    0x77, 0x9e, 0xab, 0xfb, 0x5f, 0x7b, 0xfb, 0xd6 } },
		{ EIP93_MODE_CTR, "ctr(aes)", key128, 16, iv_ctr,
		  { 0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26,
		    0x1b, 0xef, 0x68, 0x64, 0x99, 0x0d, 0xb6, 0xce } },
		{ EIP93_MODE_CTR, "ctr(aes)", key192, 24, iv_ctr,
		  { 0x1a, 0xbc, 0x93, 0x24, 0x17, 0x52, 0x1c, 0xa2,
		    0x4f, 0x2b, 0x04, 0x59, 0xfe, 0x7e, 0x6e, 0x0b } },
		{ EIP93_MODE_CTR, "ctr(aes)", key256, 32, iv_ctr,
		  { 0x60, 0x1e, 0xc3, 0x13, 0x77, 0x57, 0x89, 0xa5,
		    0xb7, 0xa7, 0xf5, 0x04, 0xbb, 0xf3, 0xd2, 0x28 } },
	};
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(vectors); i++) {
		ret = eip93_run_single_kat(dev, vectors[i].mode,
					   vectors[i].name, vectors[i].key,
					   vectors[i].keylen, vectors[i].iv,
					   pt, vectors[i].ct, false);
		if (ret)
			return ret;
		ret = eip93_run_single_kat(dev, vectors[i].mode,
					   vectors[i].name, vectors[i].key,
					   vectors[i].keylen, vectors[i].iv,
					   pt, vectors[i].ct, true);
		if (ret)
			return ret;
	}
	return 0;
}

/* ---------------------------------------------------------------------- */
/* Crypto API                                                             */
/* ---------------------------------------------------------------------- */

static int eip93_ctx_init(struct crypto_tfm *tfm)
{
	struct eip93_tfm_ctx *ctx = crypto_tfm_ctx(tfm);
	struct airoha_eip93 *dev = READ_ONCE(g_eip93);

	if (!dev)
		return -ENODEV;
	ctx->dev = dev;
	ctx->sa_enc = dma_alloc_coherent(dev->dev, sizeof(*ctx->sa_enc),
					 &ctx->sa_enc_dma, GFP_KERNEL);
	ctx->sa_dec = dma_alloc_coherent(dev->dev, sizeof(*ctx->sa_dec),
					 &ctx->sa_dec_dma, GFP_KERNEL);
	if (!ctx->sa_enc || !ctx->sa_dec) {
		if (ctx->sa_enc)
			dma_free_coherent(dev->dev, sizeof(*ctx->sa_enc),
					  ctx->sa_enc, ctx->sa_enc_dma);
		if (ctx->sa_dec)
			dma_free_coherent(dev->dev, sizeof(*ctx->sa_dec),
					  ctx->sa_dec, ctx->sa_dec_dma);
		return -ENOMEM;
	}
	return 0;
}

static void eip93_ctx_exit(struct crypto_tfm *tfm)
{
	struct eip93_tfm_ctx *ctx = crypto_tfm_ctx(tfm);
	struct airoha_eip93 *dev = ctx->dev;

	if (!dev)
		return;
	if (ctx->sa_enc)
		dma_free_coherent(dev->dev, sizeof(*ctx->sa_enc), ctx->sa_enc,
				  ctx->sa_enc_dma);
	if (ctx->sa_dec)
		dma_free_coherent(dev->dev, sizeof(*ctx->sa_dec), ctx->sa_dec,
				  ctx->sa_dec_dma);
}

static int eip93_setkey(struct crypto_skcipher *tfm, const u8 *key,
			unsigned int keylen)
{
	struct eip93_tfm_ctx *ctx = crypto_skcipher_ctx(tfm);

	if (keylen != AES_KEYSIZE_128 && keylen != AES_KEYSIZE_192 &&
	    keylen != AES_KEYSIZE_256)
		return -EINVAL;
	eip93_sa_build(ctx->sa_enc, ctx->mode, false, key, keylen);
	eip93_sa_build(ctx->sa_dec, ctx->mode, true, key, keylen);
	return 0;
}

static int eip93_crypt(struct skcipher_request *req, bool decrypt)
{
	struct crypto_skcipher *tfm = crypto_skcipher_reqtfm(req);
	struct eip93_tfm_ctx *ctx = crypto_skcipher_ctx(tfm);
	struct airoha_eip93 *dev = ctx->dev;
	struct eip93_desc d = { 0 };
	struct eip93_sa_state *state = NULL;
	dma_addr_t state_dma = 0;
	void *in = NULL, *out = NULL;
	dma_addr_t in_dma = 0, out_dma = 0;
	unsigned int len = req->cryptlen;
	unsigned int dma_len;
	int src_nents, dst_nents;
	int ret;

	if (!len)
		return 0;
	if (len > EIP93_DESC_LEN_MASK)
		return -EINVAL;
	if (ctx->mode != EIP93_MODE_CTR && (len % AES_BLOCK_SIZE))
		return -EINVAL;
	if (ctx->ivsize && !req->iv)
		return -EINVAL;
	if (!req->src || !req->dst)
		return -EINVAL;

	src_nents = sg_nents_for_len(req->src, len);
	dst_nents = sg_nents_for_len(req->dst, len);
	if (src_nents < 0 || dst_nents < 0)
		return -EINVAL;

	/* Round bounce buffer allocation up to full AES block alignment. */
	dma_len = ALIGN(len, AES_BLOCK_SIZE);
	in = dma_alloc_coherent(dev->dev, dma_len, &in_dma, GFP_KERNEL);
	out = dma_alloc_coherent(dev->dev, dma_len, &out_dma, GFP_KERNEL);
	if (ctx->ivsize) {
		state = dma_alloc_coherent(dev->dev, sizeof(*state),
					   &state_dma, GFP_KERNEL);
		if (!state) {
			ret = -ENOMEM;
			goto out;
		}
		memset(state, 0, sizeof(*state));
		memcpy(state->iv, req->iv, ctx->ivsize);
	}
	if (!in || !out) {
		ret = -ENOMEM;
		goto out;
	}

	if (dma_len > len)
		memset((u8 *)in + len, 0, dma_len - len);
	memset(out, 0, dma_len);

	if (sg_copy_to_buffer(req->src, src_nents, in, len) != len) {
		ret = -EINVAL;
		goto out;
	}

	d.ctrl_stat = EIP93_DESC_HOST_READY;
	d.src_addr = lower_32_bits(in_dma);
	d.dst_addr = lower_32_bits(out_dma);
	d.sa_addr = lower_32_bits(decrypt ? ctx->sa_dec_dma : ctx->sa_enc_dma);
	d.state_addr = state ? lower_32_bits(state_dma) : 0;
	d.user_id = 0;
	d.length = (len & EIP93_DESC_LEN_MASK) | EIP93_DESC_LEN_HOST_READY;

	mutex_lock(&dev->lock);
	ret = eip93_submit(dev, &d);
	mutex_unlock(&dev->lock);
	if (ret)
		goto out;

	dma_rmb();
	if (sg_copy_from_buffer(req->dst, dst_nents, out, len) != len) {
		ret = -EINVAL;
		goto out;
	}

	/* Write back updated chaining IV / counter for CBC and CTR. */
	if (state && ctx->ivsize)
		memcpy(req->iv, state->iv, ctx->ivsize);

	if (decrypt)
		atomic64_inc(&dev->ops_dec);
	else
		atomic64_inc(&dev->ops_enc);

out:
	if (state)
		dma_free_coherent(dev->dev, sizeof(*state), state, state_dma);
	if (in)
		dma_free_coherent(dev->dev, dma_len, in, in_dma);
	if (out)
		dma_free_coherent(dev->dev, dma_len, out, out_dma);
	return ret;
}

static int eip93_encrypt(struct skcipher_request *req)
{
	return eip93_crypt(req, false);
}

static int eip93_decrypt(struct skcipher_request *req)
{
	return eip93_crypt(req, true);
}

static int eip93_alg_init(struct crypto_tfm *tfm)
{
	struct eip93_tfm_ctx *ctx = crypto_tfm_ctx(tfm);
	const char *name = crypto_tfm_alg_name(tfm);

	if (strstr(name, "ecb(aes)"))
		ctx->mode = EIP93_MODE_ECB;
	else if (strstr(name, "cbc(aes)"))
		ctx->mode = EIP93_MODE_CBC;
	else if (strstr(name, "ctr(aes)"))
		ctx->mode = EIP93_MODE_CTR;
	else
		return -EOPNOTSUPP;

	{
		int ret = eip93_ctx_init(tfm);

		if (ret)
			return ret;
	}
	ctx->ivsize = (ctx->mode == EIP93_MODE_ECB) ? 0 : AES_BLOCK_SIZE;
	return 0;
}

static struct skcipher_alg eip93_algs[] = {
	{
		.base = {
			.cra_name = "ecb(aes)",
			.cra_driver_name = "ecb-aes-eip93",
			.cra_priority = 1500,
			.cra_blocksize = AES_BLOCK_SIZE,
			.cra_ctxsize = sizeof(struct eip93_tfm_ctx),
			.cra_alignmask = 0xf,
			.cra_init = eip93_alg_init,
			.cra_exit = eip93_ctx_exit,
			.cra_module = THIS_MODULE,
		},
		.setkey = eip93_setkey,
		.encrypt = eip93_encrypt,
		.decrypt = eip93_decrypt,
		.min_keysize = AES_MIN_KEY_SIZE,
		.max_keysize = AES_MAX_KEY_SIZE,
		.ivsize = 0,
	},
	{
		.base = {
			.cra_name = "cbc(aes)",
			.cra_driver_name = "cbc-aes-eip93",
			.cra_priority = 1500,
			.cra_blocksize = AES_BLOCK_SIZE,
			.cra_ctxsize = sizeof(struct eip93_tfm_ctx),
			.cra_alignmask = 0xf,
			.cra_init = eip93_alg_init,
			.cra_exit = eip93_ctx_exit,
			.cra_module = THIS_MODULE,
		},
		.setkey = eip93_setkey,
		.encrypt = eip93_encrypt,
		.decrypt = eip93_decrypt,
		.min_keysize = AES_MIN_KEY_SIZE,
		.max_keysize = AES_MAX_KEY_SIZE,
		.ivsize = AES_BLOCK_SIZE,
	},
	{
		.base = {
			.cra_name = "ctr(aes)",
			.cra_driver_name = "ctr-aes-eip93",
			.cra_priority = 1500,
			.cra_blocksize = 1,
			.cra_ctxsize = sizeof(struct eip93_tfm_ctx),
			.cra_alignmask = 0xf,
			.cra_init = eip93_alg_init,
			.cra_exit = eip93_ctx_exit,
			.cra_module = THIS_MODULE,
		},
		.setkey = eip93_setkey,
		.encrypt = eip93_encrypt,
		.decrypt = eip93_decrypt,
		.min_keysize = AES_MIN_KEY_SIZE,
		.max_keysize = AES_MAX_KEY_SIZE,
		.ivsize = AES_BLOCK_SIZE,
	},
};

/* ---------------------------------------------------------------------- */
/* Sysfs diagnostics                                                      */
/* ---------------------------------------------------------------------- */

static ssize_t kat_passed_show(struct device *d, struct device_attribute *attr,
			       char *buf)
{
	struct airoha_eip93 *dev = dev_get_drvdata(d);

	return sysfs_emit(buf, "%u\n", dev && dev->kat_passed ? 1U : 0U);
}
static DEVICE_ATTR_RO(kat_passed);

static ssize_t ops_enc_show(struct device *d, struct device_attribute *attr,
			    char *buf)
{
	struct airoha_eip93 *dev = dev_get_drvdata(d);

	return sysfs_emit(buf, "%lld\n",
			  dev ? (long long)atomic64_read(&dev->ops_enc) : 0LL);
}
static DEVICE_ATTR_RO(ops_enc);

static ssize_t ops_dec_show(struct device *d, struct device_attribute *attr,
			    char *buf)
{
	struct airoha_eip93 *dev = dev_get_drvdata(d);

	return sysfs_emit(buf, "%lld\n",
			  dev ? (long long)atomic64_read(&dev->ops_dec) : 0LL);
}
static DEVICE_ATTR_RO(ops_dec);

static ssize_t timeouts_show(struct device *d, struct device_attribute *attr,
			     char *buf)
{
	struct airoha_eip93 *dev = dev_get_drvdata(d);

	return sysfs_emit(buf, "%lld\n",
			  dev ? (long long)atomic64_read(&dev->timeouts) : 0LL);
}
static DEVICE_ATTR_RO(timeouts);

static struct attribute *eip93_attrs[] = {
	&dev_attr_kat_passed.attr,
	&dev_attr_ops_enc.attr,
	&dev_attr_ops_dec.attr,
	&dev_attr_timeouts.attr,
	NULL,
};
ATTRIBUTE_GROUPS(eip93);

/* ---------------------------------------------------------------------- */
/* Probe / remove                                                         */
/* ---------------------------------------------------------------------- */

static int eip93_probe(struct platform_device *pdev)
{
	struct airoha_eip93 *dev;
	struct resource *res;
	unsigned int i;
	int ret;

	dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;
	dev->dev = &pdev->dev;
	mutex_init(&dev->lock);
	atomic64_set(&dev->ops_enc, 0);
	atomic64_set(&dev->ops_dec, 0);
	atomic64_set(&dev->timeouts, 0);

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (res)
		dev->base = devm_ioremap_resource(&pdev->dev, res);
	else
		dev->base = devm_ioremap(&pdev->dev, AIROHA_EIP93_CRYPTO_BASE,
					 0x2000);
	if (IS_ERR(dev->base))
		return PTR_ERR(dev->base);

	dev->clk = devm_clk_get_optional_enabled(&pdev->dev, NULL);
	if (IS_ERR(dev->clk))
		return PTR_ERR(dev->clk);

	dev->rst = devm_reset_control_get_optional_exclusive(&pdev->dev, NULL);
	if (IS_ERR(dev->rst))
		return PTR_ERR(dev->rst);
	if (dev->rst) {
		ret = reset_control_deassert(dev->rst);
		if (ret)
			return ret;
	}

	ret = dma_set_mask_and_coherent(dev->dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_rst;

	dev->cdr = dma_alloc_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
				      &dev->cdr_dma, GFP_KERNEL);
	dev->rdr = dma_alloc_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
				      &dev->rdr_dma, GFP_KERNEL);
	if (!dev->cdr || !dev->rdr) {
		ret = -ENOMEM;
		goto err_rings;
	}

	eip93_engine_init(dev);
	platform_set_drvdata(pdev, dev);

	/*
	 * Mandatory boot-time NIST FIPS-197 / SP 800-38A KAT BEFORE exposing
	 * algorithms to Linux Crypto API.  Fail-closed on any mismatch/timeout
	 * so TLS, WireGuard, or IPsec traffic can never be corrupted.
	 */
	ret = eip93_selftest_kat(dev);
	if (ret) {
		dev->kat_passed = false;
		dev_err(dev->dev,
			"EIP93 NIST AES-128/192/256 ECB/CBC/CTR KAT FAILED (%d); failing closed (no skciphers registered)\n",
			ret);
		return 0;
	}
	dev->kat_passed = true;

	WRITE_ONCE(g_eip93, dev);
	for (i = 0; i < ARRAY_SIZE(eip93_algs); i++) {
		ret = crypto_register_skcipher(&eip93_algs[i]);
		if (ret) {
			while (i--)
				crypto_unregister_skcipher(&eip93_algs[i]);
			WRITE_ONCE(g_eip93, NULL);
			goto err_rings;
		}
	}
	dev->registered = true;
	dev_info(dev->dev,
		 "EIP93 crypto engine KAT passed (rev=%#x); registered %zu skcipher algorithms\n",
		 readl(dev->base + EIP93_PE_REVISION), ARRAY_SIZE(eip93_algs));
	return 0;

err_rings:
	if (dev->cdr)
		dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
				  dev->cdr, dev->cdr_dma);
	if (dev->rdr)
		dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
				  dev->rdr, dev->rdr_dma);
err_rst:
	if (dev->rst)
		reset_control_assert(dev->rst);
	return ret;
}

static void eip93_remove(struct platform_device *pdev)
{
	struct airoha_eip93 *dev = platform_get_drvdata(pdev);
	unsigned int i;

	if (!dev)
		return;
	if (dev->registered) {
		for (i = 0; i < ARRAY_SIZE(eip93_algs); i++)
			crypto_unregister_skcipher(&eip93_algs[i]);
		dev->registered = false;
	}
	WRITE_ONCE(g_eip93, NULL);
	writel(0, dev->base + EIP93_PE_CLOCK_CTRL);
	dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
			  dev->cdr, dev->cdr_dma);
	dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
			  dev->rdr, dev->rdr_dma);
	if (dev->rst)
		reset_control_assert(dev->rst);
	mutex_destroy(&dev->lock);
}

static const struct of_device_id eip93_of_match[] = {
	{ .compatible = "inside-secure,safexcel-eip93ies" },
	{ .compatible = "airoha,airoha-eip93" },
	{ .compatible = "airoha,en7581-eip93" },
	{ .compatible = "airoha,an7581-eip93" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, eip93_of_match);

static struct platform_driver eip93_driver = {
	.probe = eip93_probe,
	.remove = eip93_remove,
	.driver = {
		.name = "airoha-eip93",
		.of_match_table = eip93_of_match,
		.dev_groups = eip93_groups,
	},
};
module_platform_driver(eip93_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Airoha EIP-93 AES skcipher crypto engine driver");
