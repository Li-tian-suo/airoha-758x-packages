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
 *   - skcipher: ecb(aes), cbc(aes), ctr(aes) implemented.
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
#include <crypto/aes.h>
#include <crypto/skcipher.h>
#include <crypto/internal/skcipher.h>

#include "airoha_soc_map.h"
#include "airoha_eip93_hw.h"

#define EIP93_RING_SIZE		32U
#define EIP93_MAX_SG		32

struct airoha_eip93 {
	struct device *dev;
	void __iomem *base;
	struct mutex lock;		/* one outstanding descriptor at a time */
	struct eip93_desc *cdr;		/* command descriptor ring */
	struct eip93_desc *rdr;		/* result descriptor ring */
	dma_addr_t cdr_dma;
	dma_addr_t rdr_dma;
	u32 cd_idx;
	u32 rd_idx;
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
				 val & EIP93_RD_COUNT_MASK, 10, 100000);
	if (ret)
		return -ETIMEDOUT;

	rd = &dev->rdr[dev->rd_idx];
	dev->rd_idx = (dev->rd_idx + 1) % EIP93_RING_SIZE;
	dma_rmb();
	if (!(rd->ctrl_stat & EIP93_DESC_PE_READY))
		return -EIO;
	err = (rd->ctrl_stat >> EIP93_DESC_ERR_SHIFT) & EIP93_DESC_ERR_MASK;
	writel(1, dev->base + EIP93_PE_RD_COUNT);
	if (err) {
		dev_err(dev->dev, "EIP93 error status %#x\n", err);
		return -EIO;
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
	int ret;

	if (!len)
		return 0;
	if (ctx->mode != EIP93_MODE_CTR && (len % AES_BLOCK_SIZE))
		return -EINVAL;

	in = dma_alloc_coherent(dev->dev, len, &in_dma, GFP_KERNEL);
	out = dma_alloc_coherent(dev->dev, len, &out_dma, GFP_KERNEL);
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

	if (sg_copy_to_buffer(req->src, sg_nents(req->src), in, len) != len) {
		ret = -EINVAL;
		goto out;
	}

	d.ctrl_stat = EIP93_DESC_HOST_READY;
	d.src_addr = (u32)in_dma;
	d.dst_addr = (u32)out_dma;
	d.sa_addr = (u32)(decrypt ? ctx->sa_dec_dma : ctx->sa_enc_dma);
	d.state_addr = state ? (u32)state_dma : 0;
	d.user_id = 0;
	d.length = (len & EIP93_DESC_LEN_MASK) | EIP93_DESC_LEN_HOST_READY;

	mutex_lock(&dev->lock);
	ret = eip93_submit(dev, &d);
	mutex_unlock(&dev->lock);
	if (ret)
		goto out;

	if (sg_copy_from_buffer(req->dst, sg_nents(req->dst), out, len) != len)
		ret = -EINVAL;

out:
	if (state)
		dma_free_coherent(dev->dev, sizeof(*state), state, state_dma);
	if (in)
		dma_free_coherent(dev->dev, len, in, in_dma);
	if (out)
		dma_free_coherent(dev->dev, len, out, out_dma);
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

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (res)
		dev->base = devm_ioremap_resource(&pdev->dev, res);
	else
		dev->base = devm_ioremap(&pdev->dev, AIROHA_EIP93_CRYPTO_BASE,
					 0x2000);
	if (IS_ERR(dev->base))
		return PTR_ERR(dev->base);

	ret = dma_set_mask_and_coherent(dev->dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	dev->cdr = dma_alloc_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
				      &dev->cdr_dma, GFP_KERNEL);
	dev->rdr = dma_alloc_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
				      &dev->rdr_dma, GFP_KERNEL);
	if (!dev->cdr || !dev->rdr) {
		ret = -ENOMEM;
		goto err_rings;
	}
	memset(dev->cdr, 0, EIP93_RING_SIZE * sizeof(*dev->cdr));
	memset(dev->rdr, 0, EIP93_RING_SIZE * sizeof(*dev->rdr));

	eip93_engine_init(dev);
	WRITE_ONCE(g_eip93, dev);
	platform_set_drvdata(pdev, dev);

	for (i = 0; i < ARRAY_SIZE(eip93_algs); i++) {
		ret = crypto_register_skcipher(&eip93_algs[i]);
		if (ret) {
			while (i--)
				crypto_unregister_skcipher(&eip93_algs[i]);
			WRITE_ONCE(g_eip93, NULL);
			goto err_rings;
		}
	}
	dev_info(dev->dev, "EIP93 crypto engine registered (%zu skcipher algorithms)\n",
		 ARRAY_SIZE(eip93_algs));
	return 0;

err_rings:
	if (dev->cdr)
		dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
				  dev->cdr, dev->cdr_dma);
	if (dev->rdr)
		dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
				  dev->rdr, dev->rdr_dma);
	return ret;
}

static void eip93_remove(struct platform_device *pdev)
{
	struct airoha_eip93 *dev = platform_get_drvdata(pdev);
	unsigned int i;

	if (!dev)
		return;
	for (i = 0; i < ARRAY_SIZE(eip93_algs); i++)
		crypto_unregister_skcipher(&eip93_algs[i]);
	WRITE_ONCE(g_eip93, NULL);
	writel(0, dev->base + EIP93_PE_CLOCK_CTRL);
	dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->cdr),
			  dev->cdr, dev->cdr_dma);
	dma_free_coherent(dev->dev, EIP93_RING_SIZE * sizeof(*dev->rdr),
			  dev->rdr, dev->rdr_dma);
	mutex_destroy(&dev->lock);
}

static const struct of_device_id eip93_of_match[] = {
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
	},
};
module_platform_driver(eip93_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Airoha EIP-93 AES skcipher crypto engine driver");
