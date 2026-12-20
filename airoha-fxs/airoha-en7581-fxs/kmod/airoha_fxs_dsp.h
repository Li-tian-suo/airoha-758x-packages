/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Pure-integer 8192-sample PCM Ring FIFO and Phase-Accumulator Tone
 * Synthesizer for Airoha EN7581 FXS Driver.
 *
 * Designed for direct compilation in both Linux kernel space and host C11
 * unit tests.
 */

#ifndef _AIROHA_FXS_DSP_H_
#define _AIROHA_FXS_DSP_H_

#ifdef __KERNEL__
#include <linux/string.h>
#include <linux/types.h>
#include <uapi/linux/airoha_fxs.h>
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <linux/types.h>
#include "uapi/linux/airoha_fxs.h"
#endif

/* =========================================================================
 * 8192-Sample (1024 ms @ 8 kHz) Power-of-2 S16_LE Ring FIFO
 * ========================================================================= */

#define AIROHA_FXS_FIFO_SAMPLES		8192u
#define AIROHA_FXS_FIFO_MASK		(AIROHA_FXS_FIFO_SAMPLES - 1u)

struct airoha_fxs_fifo {
	__u32 head;	/* Monotonic write index (samples) */
	__u32 tail;	/* Monotonic read index (samples) */
	__s16 buf[AIROHA_FXS_FIFO_SAMPLES];
};

static inline void airoha_fxs_fifo_reset(struct airoha_fxs_fifo *f)
{
	f->head = 0;
	f->tail = 0;
}

static inline __u32 airoha_fxs_fifo_count(const struct airoha_fxs_fifo *f)
{
	return f->head - f->tail;
}

static inline __u32 airoha_fxs_fifo_space(const struct airoha_fxs_fifo *f)
{
	return AIROHA_FXS_FIFO_SAMPLES - airoha_fxs_fifo_count(f);
}

static inline __u32 airoha_fxs_fifo_push(struct airoha_fxs_fifo *f,
					 const __s16 *src, __u32 n)
{
	__u32 avail = airoha_fxs_fifo_space(f);
	__u32 to_write = n < avail ? n : avail;
	__u32 pos, first;

	if (!to_write)
		return 0;

	pos = f->head & AIROHA_FXS_FIFO_MASK;
	first = AIROHA_FXS_FIFO_SAMPLES - pos;
	if (first > to_write)
		first = to_write;

	memcpy(&f->buf[pos], src, first * sizeof(__s16));
	if (to_write > first)
		memcpy(&f->buf[0], src + first, (to_write - first) * sizeof(__s16));

	f->head += to_write;
	return to_write;
}

static inline __u32 airoha_fxs_fifo_pop(struct airoha_fxs_fifo *f,
					__s16 *dst, __u32 n)
{
	__u32 used = airoha_fxs_fifo_count(f);
	__u32 to_read = n < used ? n : used;
	__u32 pos, first;

	if (!to_read)
		return 0;

	pos = f->tail & AIROHA_FXS_FIFO_MASK;
	first = AIROHA_FXS_FIFO_SAMPLES - pos;
	if (first > to_read)
		first = to_read;

	memcpy(dst, &f->buf[pos], first * sizeof(__s16));
	if (to_read > first)
		memcpy(dst + first, &f->buf[0], (to_read - first) * sizeof(__s16));

	f->tail += to_read;
	return to_read;
}

/* =========================================================================
 * Pure-Integer Phase-Accumulator PSTN Tone Synthesizer (8000 Hz)
 * ========================================================================= */

/* Phase increment = round(freq_hz * 2^32 / 8000) */
#define AIROHA_TONE_INC_350HZ		187904819u
#define AIROHA_TONE_INC_400HZ		214748365u
#define AIROHA_TONE_INC_440HZ		236223201u
#define AIROHA_TONE_INC_450HZ		241591910u
#define AIROHA_TONE_INC_1000HZ		536870912u
#define AIROHA_TONE_INC_2100HZ		1127428915u

/* Comfortable PSTN levels (~-14 dBFS single tone, ~-17 dBFS each dual tone) */
#define AIROHA_TONE_AMP_SINGLE		6554
#define AIROHA_TONE_AMP_DUAL		4634

struct airoha_fxs_tone_gen {
	__u32 mode;
	__u32 phase1;
	__u32 phase2;
	__u32 inc1;
	__u32 inc2;
	__u32 cad_on_samples;
	__u32 cad_period_samples;
	__u32 cad_pos;
	__s32 amp1;
	__s32 amp2;
};

static inline __s32 airoha_fxs_sin_q15(__u32 phase)
{
	static const __s16 qsin_lut[257] = {
		    0,   201,   402,   603,   804,  1005,  1206,  1407,
		 1608,  1809,  2009,  2210,  2410,  2611,  2811,  3012,
		 3212,  3412,  3612,  3811,  4011,  4210,  4410,  4609,
		 4808,  5007,  5205,  5404,  5602,  5800,  5998,  6195,
		 6393,  6590,  6786,  6983,  7179,  7375,  7571,  7767,
		 7962,  8157,  8351,  8545,  8739,  8933,  9126,  9319,
		 9512,  9704,  9896, 10087, 10278, 10469, 10659, 10849,
		11039, 11228, 11417, 11605, 11793, 11980, 12167, 12353,
		12539, 12725, 12910, 13094, 13279, 13462, 13645, 13828,
		14010, 14191, 14372, 14553, 14732, 14912, 15090, 15269,
		15446, 15623, 15800, 15976, 16151, 16325, 16499, 16673,
		16846, 17018, 17189, 17360, 17530, 17700, 17869, 18037,
		18204, 18371, 18537, 18703, 18868, 19032, 19195, 19357,
		19519, 19680, 19841, 20000, 20159, 20317, 20475, 20631,
		20787, 20942, 21096, 21250, 21403, 21554, 21705, 21856,
		22005, 22154, 22301, 22448, 22594, 22739, 22884, 23027,
		23170, 23311, 23452, 23592, 23731, 23870, 24007, 24143,
		24279, 24413, 24547, 24680, 24811, 24942, 25072, 25201,
		25329, 25456, 25582, 25708, 25832, 25955, 26077, 26198,
		26319, 26438, 26556, 26674, 26790, 26905, 27019, 27133,
		27245, 27356, 27466, 27575, 27683, 27790, 27896, 28001,
		28105, 28208, 28310, 28411, 28510, 28609, 28706, 28803,
		28898, 28992, 29085, 29177, 29268, 29358, 29447, 29534,
		29621, 29706, 29791, 29874, 29956, 30037, 30117, 30195,
		30273, 30349, 30424, 30498, 30571, 30643, 30714, 30783,
		30852, 30919, 30985, 31050, 31113, 31176, 31237, 31297,
		31356, 31414, 31470, 31526, 31580, 31633, 31685, 31736,
		31785, 31833, 31880, 31926, 31971, 32014, 32057, 32098,
		32137, 32176, 32213, 32250, 32285, 32318, 32351, 32382,
		32412, 32441, 32469, 32495, 32521, 32545, 32567, 32589,
		32609, 32628, 32646, 32663, 32678, 32692, 32705, 32717,
		32728, 32737, 32745, 32752, 32757, 32761, 32765, 32766,
		32767,
	};
	__u32 quad = phase >> 30;
	__u32 idx = (phase >> 22) & 0xffu;
	__s32 frac = (__s32)((phase >> 8) & 0x3fffu);
	__s32 y0, y1, val;

	if ((quad & 1u) == 0u) {
		y0 = qsin_lut[idx];
		y1 = qsin_lut[idx + 1u];
	} else {
		__u32 rev = 256u - idx;

		y0 = qsin_lut[rev];
		y1 = qsin_lut[rev - 1u];
	}

	val = y0 + (((y1 - y0) * frac) >> 14);
	return (quad & 2u) ? -val : val;
}

static inline void airoha_fxs_tone_set(struct airoha_fxs_tone_gen *tg, __u32 mode)
{
	memset(tg, 0, sizeof(*tg));
	tg->mode = mode;

	switch (mode) {
	case FXS_TONE_DIAL:
		tg->inc1 = AIROHA_TONE_INC_450HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		break;
	case FXS_TONE_US_DIAL:
		tg->inc1 = AIROHA_TONE_INC_350HZ;
		tg->inc2 = AIROHA_TONE_INC_440HZ;
		tg->amp1 = AIROHA_TONE_AMP_DUAL;
		tg->amp2 = AIROHA_TONE_AMP_DUAL;
		break;
	case FXS_TONE_JP_DIAL:
		tg->inc1 = AIROHA_TONE_INC_400HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		break;
	case FXS_TONE_BUSY:
		tg->inc1 = AIROHA_TONE_INC_450HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		tg->cad_on_samples = 2800u;	/* 350 ms ON */
		tg->cad_period_samples = 5600u;	/* 350 ms OFF */
		break;
	case FXS_TONE_RINGBACK:
		tg->inc1 = AIROHA_TONE_INC_450HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		tg->cad_on_samples = 8000u;	/* 1000 ms ON */
		tg->cad_period_samples = 40000u;/* 4000 ms OFF */
		break;
	case FXS_TONE_CED:
		tg->inc1 = AIROHA_TONE_INC_2100HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		break;
	case FXS_TONE_1KHZ:
		tg->inc1 = AIROHA_TONE_INC_1000HZ;
		tg->amp1 = AIROHA_TONE_AMP_SINGLE;
		break;
	case FXS_TONE_OFF:
	default:
		tg->mode = FXS_TONE_OFF;
		break;
	}
}

static inline void airoha_fxs_tone_render(struct airoha_fxs_tone_gen *tg,
					  __s16 *out, __u32 n)
{
	__u32 i;

	if (tg->mode == FXS_TONE_OFF) {
		memset(out, 0, n * sizeof(__s16));
		return;
	}

	for (i = 0; i < n; i++) {
		bool active = true;
		__s32 sample = 0;

		if (tg->cad_period_samples > 0u) {
			active = tg->cad_pos < tg->cad_on_samples;
			tg->cad_pos++;
			if (tg->cad_pos >= tg->cad_period_samples)
				tg->cad_pos = 0;
		}

		if (active) {
			if (tg->amp1)
				sample += (airoha_fxs_sin_q15(tg->phase1) * tg->amp1) >> 15;
			if (tg->amp2)
				sample += (airoha_fxs_sin_q15(tg->phase2) * tg->amp2) >> 15;
			if (sample > 32767)
				sample = 32767;
			else if (sample < -32768)
				sample = -32768;
		}

		tg->phase1 += tg->inc1;
		tg->phase2 += tg->inc2;
		out[i] = (__s16)sample;
	}
}

#endif /* _AIROHA_FXS_DSP_H_ */
