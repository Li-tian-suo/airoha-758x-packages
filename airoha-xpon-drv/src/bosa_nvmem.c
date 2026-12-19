// SPDX-License-Identifier: GPL-2.0-only
/*
 * Parse the board NVMEM "bosa" cell and synthesise the runtime calibration
 * table.  See bosa_nvmem.h for the byte-exact clean-room format.
 *
 * All four supported BOSA families (UX3363, UX3320, GN28L95, EN7572) expose
 * the SFF-8472 A2h diagnostic words with the standard LSB weights
 * (temperature 1/256 C, Vcc 100 uV, bias 2 uA, TX/RX power 0.1 uW).
 * Those weights are the only per-vendor data encoded in the profile table;
 * board-specific values come exclusively from the NVMEM cell.
 */
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/math64.h>
#include <linux/crc32.h>
#include <linux/byteorder/generic.h>
#include <linux/unaligned.h>

#include "bosa_nvmem.h"

struct airoha_bosa_vendor_profile {
	const char *name;
	enum airoha_bosa_vendor_id id;
	u32 required_mask;
	/* Raw SFF-8472 LSB -> physical output unit: num / den. */
	s32 unit_num[AIROHA_BOSA_CH_MAX];
	s32 unit_den[AIROHA_BOSA_CH_MAX];
	/* Channels whose calibration entry is mandatory for this family. */
	u32 needs_gain_mask;
};

static const struct airoha_bosa_vendor_profile airoha_bosa_profiles[] = {
	[AIROHA_BOSA_VENDOR_UX3363] = {
		.name = "UX3363",
		.id = AIROHA_BOSA_VENDOR_UX3363,
		.required_mask = AIROHA_BOSA_REQ_TEMP | AIROHA_BOSA_REQ_VCC |
				 AIROHA_BOSA_REQ_BIAS | AIROHA_BOSA_REQ_TX |
				 AIROHA_BOSA_REQ_RX,
		.unit_num = { 1000, 1, 2, 1, 1 },
		.unit_den = { 256, 10, 1, 10, 10 },
	},
	[AIROHA_BOSA_VENDOR_UX3320] = {
		.name = "UX3320",
		.id = AIROHA_BOSA_VENDOR_UX3320,
		.required_mask = AIROHA_BOSA_REQ_TEMP | AIROHA_BOSA_REQ_BIAS |
				 AIROHA_BOSA_REQ_TX | AIROHA_BOSA_REQ_RX,
		.unit_num = { 1000, 1, 2, 1, 1 },
		.unit_den = { 256, 10, 1, 10, 10 },
	},
	[AIROHA_BOSA_VENDOR_GN28L95] = {
		.name = "GN28L95",
		.id = AIROHA_BOSA_VENDOR_GN28L95,
		.required_mask = AIROHA_BOSA_REQ_TEMP | AIROHA_BOSA_REQ_BIAS |
				 AIROHA_BOSA_REQ_TX | AIROHA_BOSA_REQ_RX,
		.unit_num = { 1000, 1, 2, 1, 1 },
		.unit_den = { 256, 10, 1, 10, 10 },
	},
	[AIROHA_BOSA_VENDOR_EN7572] = {
		.name = "EN7572",
		.id = AIROHA_BOSA_VENDOR_EN7572,
		.required_mask = AIROHA_BOSA_REQ_TEMP | AIROHA_BOSA_REQ_VCC |
				 AIROHA_BOSA_REQ_BIAS | AIROHA_BOSA_REQ_TX |
				 AIROHA_BOSA_REQ_RX,
		.unit_num = { 1000, 1, 2, 1, 1 },
		.unit_den = { 256, 10, 1, 10, 10 },
	},
};

static const struct airoha_bosa_vendor_profile *
airoha_bosa_profile(enum airoha_bosa_vendor_id vendor)
{
	if (vendor >= ARRAY_SIZE(airoha_bosa_profiles))
		return NULL;
	return &airoha_bosa_profiles[vendor];
}

static s32 airoha_bosa_unit_gain(const struct airoha_bosa_vendor_profile *p,
				 enum airoha_bosa_chan_id ch)
{
	s64 num = (s64)p->unit_num[ch] << 16;

	return (s32)div_s64(num, p->unit_den[ch]);
}

void airoha_bosa_cal_defaults(enum airoha_bosa_vendor_id vendor,
			      struct airoha_bosa_cal_table *out)
{
	const struct airoha_bosa_vendor_profile *p = airoha_bosa_profile(vendor);
	int i;

	memset(out, 0, sizeof(*out));
	out->vendor = p ? p->id : AIROHA_BOSA_VENDOR_UNKNOWN;
	if (p) {
		strscpy(out->vendor_name, p->name, sizeof(out->vendor_name));
		out->required_mask = p->required_mask;
		for (i = 0; i < AIROHA_BOSA_CH_MAX; i++) {
			out->ch[i].gain_q16 = airoha_bosa_unit_gain(p, i);
			out->ch[i].offset_phys = 0;
		}
	} else {
		strscpy(out->vendor_name, "unknown", sizeof(out->vendor_name));
		/* Safe SFF-8472 default scaling even without a vendor profile. */
		out->ch[AIROHA_BOSA_CH_TEMP].gain_q16 = (1000 << 16) / 256;
		out->ch[AIROHA_BOSA_CH_VCC].gain_q16 = (1 << 16) / 10;
		out->ch[AIROHA_BOSA_CH_BIAS].gain_q16 = 2 << 16;
		out->ch[AIROHA_BOSA_CH_TX_POWER].gain_q16 = (1 << 16) / 10;
		out->ch[AIROHA_BOSA_CH_RX_POWER].gain_q16 = (1 << 16) / 10;
	}
	out->valid = false;
	out->table_crc = crc32_le(0, (const u8 *)out->ch, sizeof(out->ch));
}
EXPORT_SYMBOL_GPL(airoha_bosa_cal_defaults);

s32 airoha_bosa_cal_apply(const struct airoha_bosa_cal_coeff *coeff, s32 raw)
{
	return (s32)((((s64)raw * coeff->gain_q16) >> 16) +
		     coeff->offset_phys);
}
EXPORT_SYMBOL_GPL(airoha_bosa_cal_apply);

static int airoha_bosa_tlv_channel(u16 type)
{
	switch (type) {
	case AIROHA_BOSA_TLV_CAL_VCC_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_VCC_OFFSET_MV:
		return AIROHA_BOSA_CH_VCC;
	case AIROHA_BOSA_TLV_CAL_BIAS_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_BIAS_OFFSET_UA:
		return AIROHA_BOSA_CH_BIAS;
	case AIROHA_BOSA_TLV_CAL_TX_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_TX_OFFSET_UW:
		return AIROHA_BOSA_CH_TX_POWER;
	case AIROHA_BOSA_TLV_CAL_RX_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_RX_OFFSET_UW:
		return AIROHA_BOSA_CH_RX_POWER;
	default:
		return -1;
	}
}

static bool airoha_bosa_tlv_is_gain(u16 type)
{
	switch (type) {
	case AIROHA_BOSA_TLV_CAL_VCC_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_BIAS_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_TX_GAIN_Q16:
	case AIROHA_BOSA_TLV_CAL_RX_GAIN_Q16:
		return true;
	default:
		return false;
	}
}

int airoha_bosa_cal_parse(const void *data, size_t len,
			  struct airoha_bosa_cal_table *out)
{
	const struct airoha_bosa_vendor_profile *p;
	const u8 *payload;
	struct airoha_bosa_nvm_hdr hdr;
	s32 gain_raw[AIROHA_BOSA_CH_MAX] = { 0 };
	s32 offset_phys[AIROHA_BOSA_CH_MAX] = { 0 };
	bool gain_seen[AIROHA_BOSA_CH_MAX] = { 0 };
	bool offset_seen[AIROHA_BOSA_CH_MAX] = { 0 };
	u32 tlv_mask = 0, table_crc, crc;
	size_t off, end;
	int i;

	if (len < AIROHA_BOSA_NVMEM_HDR_LEN)
		return -EINVAL;

	memcpy(&hdr, data, sizeof(hdr));
	if (le32_to_cpu(hdr.magic) != AIROHA_BOSA_NVMEM_MAGIC)
		return -EINVAL;
	if (hdr.version != AIROHA_BOSA_NVMEM_VERSION)
		return -EINVAL;
	if (le16_to_cpu(hdr.hdr_len) < AIROHA_BOSA_NVMEM_HDR_LEN)
		return -EINVAL;
	if (hdr.vendor >= ARRAY_SIZE(airoha_bosa_profiles))
		return -EINVAL;

	p = &airoha_bosa_profiles[hdr.vendor];
	if (le16_to_cpu(hdr.hdr_len) > len)
		return -EINVAL;
	if (le32_to_cpu(hdr.payload_len) > len - le16_to_cpu(hdr.hdr_len))
		return -EINVAL;

	payload = (const u8 *)data + le16_to_cpu(hdr.hdr_len);
	end = le32_to_cpu(hdr.payload_len);
	crc = crc32_le(0, payload, end);
	if (crc != le32_to_cpu(hdr.crc32))
		return -EINVAL;

	airoha_bosa_cal_defaults(p->id, out);
	out->tlv_mask = 0;
	out->cal_code = 0;

	for (off = 0; off + sizeof(struct airoha_bosa_tlv) <= end;) {
		struct airoha_bosa_tlv tlv;
		u32 val;
		u16 type;
		int ch;

		memcpy(&tlv, payload + off, sizeof(tlv));
		type = le16_to_cpu(tlv.type);
		if (type == AIROHA_BOSA_TLV_END)
			break;
		if (le16_to_cpu(tlv.len) != 4)
			return -EINVAL;
		if (off + sizeof(tlv) + 4 > end)
			return -EINVAL;
		if (type >= 32)
			return -EINVAL;
		val = get_unaligned_le32(payload + off + sizeof(tlv));
		tlv_mask |= BIT(type);

		if (type == AIROHA_BOSA_TLV_CAL_TEMP_OFFSET_MC) {
			offset_phys[AIROHA_BOSA_CH_TEMP] = (s32)val;
			offset_seen[AIROHA_BOSA_CH_TEMP] = true;
		} else if (type == AIROHA_BOSA_TLV_CAL_CODE) {
			out->cal_code = val;
		} else {
			ch = airoha_bosa_tlv_channel(type);
			if (ch < 0)
				return -EINVAL;
			if (airoha_bosa_tlv_is_gain(type)) {
				gain_raw[ch] = (s32)val;
				gain_seen[ch] = true;
			} else {
				offset_phys[ch] = (s32)val;
				offset_seen[ch] = true;
			}
		}
		off += sizeof(tlv) + 4;
	}

	out->tlv_mask = tlv_mask;
	for (i = 0; i < AIROHA_BOSA_CH_MAX; i++) {
		struct airoha_bosa_cal_coeff *c = &out->ch[i];
		bool ok = true;

		if (i == AIROHA_BOSA_CH_TEMP) {
			/* Temperature has no gain TLV; offset alone calibrates it. */
			if (offset_seen[i])
				c->offset_phys = offset_phys[i];
			if (offset_phys[i] < -100000 || offset_phys[i] > 100000)
				ok = false;
			out->calibrated[i] = offset_seen[i] && ok;
			continue;
		}

		if (gain_seen[i]) {
			s64 g = (s64)gain_raw[i] * p->unit_num[i];

			g = div_s64(g, p->unit_den[i]);
			if (g <= 0 || g > ((s64)16 << 16))
				ok = false;
			else
				c->gain_q16 = (s32)g;
		}
		c->offset_phys = offset_seen[i] ? offset_phys[i] : 0;
		if (c->offset_phys < -1000000 || c->offset_phys > 1000000)
			ok = false;
		out->calibrated[i] = gain_seen[i] && ok;
	}

	out->valid = true;
	for (i = 0; i < AIROHA_BOSA_CH_MAX; i++) {
		u32 bit = BIT(i);

		if (!(p->required_mask & bit))
			continue;
		if (!out->calibrated[i])
			out->valid = false;
	}
	out->required_mask = p->required_mask;
	table_crc = crc32_le(0, (const u8 *)out->ch, sizeof(out->ch));
	out->table_crc = crc32_le(table_crc, (const u8 *)&out->cal_code,
				  sizeof(out->cal_code));
	return 0;
}
EXPORT_SYMBOL_GPL(airoha_bosa_cal_parse);
