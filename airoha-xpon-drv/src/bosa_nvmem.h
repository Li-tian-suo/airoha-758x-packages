/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Clean-room NVMEM "bosa" cell format and runtime calibration synthesis.
 *
 * No per-board calibration values live in this repository.  The board DT
 * supplies an NVMEM cell named "bosa"; its payload is parsed at probe time
 * and transformed into the linear calibration table used by the hwmon and
 * GET_BOSA paths.  The format is an ABI of this driver, not a vendor blob:
 *
 *   struct airoha_bosa_nvm_hdr (16 bytes, little-endian)
 *     magic       = 0x41534f42 ("BOSA" in little-endian byte order)
 *     version     = 1
 *     vendor      = enum airoha_bosa_vendor_id (0..3)
 *     hdr_len     = 16
 *     payload_len = number of TLV bytes following the header
 *     crc32       = crc32_le(0, payload, payload_len)
 *   payload = zero or more TLVs followed by an optional 4-byte zero pad
 *     struct airoha_bosa_tlv { __le16 type; __le16 len; __u8 value[len]; }
 *     len must be 4 for every numeric TLV defined below.
 *
 * Calibration semantics: every slope is a Q16.16 gain applied to the raw
 * SFF-8472 16-bit ADC code read from A2h bytes 96..105; every offset is in
 * physical output units (mC, mV, uA, uW).  The per-vendor synthesis profile
 * converts the raw code into physical units, so the final table entry is
 *   physical = ((raw * gain_q16) >> 16) + offset_phys
 * with the sign extended only for the temperature channel.
 */
#ifndef AIROHA_BOSA_NVMEM_H
#define AIROHA_BOSA_NVMEM_H

#include <linux/types.h>
#include "airoha_bosa.h"

#define AIROHA_BOSA_NVMEM_MAGIC		0x41534f42U
#define AIROHA_BOSA_NVMEM_VERSION	1U
#define AIROHA_BOSA_NVMEM_HDR_LEN	16U

struct airoha_bosa_nvm_hdr {
	__le32 magic;
	u8 version;
	u8 vendor;
	__le16 hdr_len;
	__le32 payload_len;
	__le32 crc32;
} __packed;

struct airoha_bosa_tlv {
	__le16 type;
	__le16 len;
} __packed;

enum airoha_bosa_tlv_type {
	AIROHA_BOSA_TLV_CAL_TEMP_OFFSET_MC	= 1,	/* s32 */
	AIROHA_BOSA_TLV_CAL_VCC_GAIN_Q16	= 2,	/* s32 */
	AIROHA_BOSA_TLV_CAL_VCC_OFFSET_MV	= 3,	/* s32 */
	AIROHA_BOSA_TLV_CAL_BIAS_GAIN_Q16	= 4,	/* s32 */
	AIROHA_BOSA_TLV_CAL_BIAS_OFFSET_UA	= 5,	/* s32 */
	AIROHA_BOSA_TLV_CAL_TX_GAIN_Q16		= 6,	/* s32 */
	AIROHA_BOSA_TLV_CAL_TX_OFFSET_UW	= 7,	/* s32 */
	AIROHA_BOSA_TLV_CAL_RX_GAIN_Q16		= 8,	/* s32 */
	AIROHA_BOSA_TLV_CAL_RX_OFFSET_UW	= 9,	/* s32 */
	AIROHA_BOSA_TLV_CAL_CODE		= 10,	/* u32, vendor-specific */
	AIROHA_BOSA_TLV_END			= 0xffff,
};

/* Bit positions in struct airoha_bosa_cal_table.required_mask. */
#define AIROHA_BOSA_REQ_TEMP	BIT(0)
#define AIROHA_BOSA_REQ_VCC	BIT(1)
#define AIROHA_BOSA_REQ_BIAS	BIT(2)
#define AIROHA_BOSA_REQ_TX	BIT(3)
#define AIROHA_BOSA_REQ_RX	BIT(4)

struct airoha_bosa_cal_coeff {
	s32 gain_q16;
	s32 offset_phys;
};

struct airoha_bosa_cal_table {
	enum airoha_bosa_vendor_id vendor;
	char vendor_name[16];
	bool valid;
	bool calibrated[AIROHA_BOSA_CH_MAX];
	u32 cal_code;
	u32 tlv_mask;
	u32 required_mask;
	u32 table_crc;
	struct airoha_bosa_cal_coeff ch[AIROHA_BOSA_CH_MAX];
};

int airoha_bosa_cal_parse(const void *data, size_t len,
			  struct airoha_bosa_cal_table *out);
void airoha_bosa_cal_defaults(enum airoha_bosa_vendor_id vendor,
			      struct airoha_bosa_cal_table *out);
s32 airoha_bosa_cal_apply(const struct airoha_bosa_cal_coeff *coeff, s32 raw);

#endif /* AIROHA_BOSA_NVMEM_H */
