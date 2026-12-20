// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host C11 unit test suite for Airoha EN7581 / Si32192 FXS driver ABI,
 * hardware register/RAM codecs, 2 GiB DMA address preservation, fixed-point
 * dB gain math, 8192-sample ring FIFO wrap-around, and pure-integer tone
 * synthesizer verification.
 */

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airoha_en7581_pcm_hw.h"
#include "si3219x_hw.h"
#include "uapi/linux/airoha_fxs.h"
#include "airoha_fxs_dsp.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* =========================================================================
 * Compile-Time ABI Static Assertions
 * ========================================================================= */

_Static_assert(sizeof(struct en7581_pcm_desc) == 12, "Gen2 desc must be 12 bytes");
_Static_assert(offsetof(struct en7581_pcm_desc, status) == 0, "status @ 0");
_Static_assert(offsetof(struct en7581_pcm_desc, ch_valid) == 4, "ch_valid @ 4");
_Static_assert(offsetof(struct en7581_pcm_desc, buf_addr) == 8, "buf_addr @ 8");
_Static_assert(EN7581_PCM_RING_COUNT == 15u, "ring count must be 15");
_Static_assert(EN7581_PCM_RING_CFG_GEN2 == 0x3fu, "PCM_RING_CFG must be 0x3f");
_Static_assert(EN7581_PCM_FRAME_SAMPLES == 80u, "10ms @ 8kHz = 80 samples");
_Static_assert(EN7581_PCM_DESC_BUF_STRIDE == 1280u, "buffer stride must be 1280B");
_Static_assert((EN7581_PCM_IFACE_CTRL_DEFAULT & EN7581_PCM_IFACE_BIT17_SILENCE_BUG) == 0,
	       "PCM_IFACE_CTRL default must keep BIT(17) clear");

_Static_assert(sizeof(struct airoha_fxs_info) == 136,
	       "struct airoha_fxs_info must be 136 bytes with zero hole padding");
_Static_assert(offsetof(struct airoha_fxs_info, chip_name) == 16, "chip_name @ 16");
_Static_assert(offsetof(struct airoha_fxs_info, bus_name) == 32, "bus_name @ 32");
_Static_assert(offsetof(struct airoha_fxs_info, vbat_mv) == 48, "vbat_mv @ 48");
_Static_assert(offsetof(struct airoha_fxs_info, rx_frames) == 88, "rx_frames @ 88");
_Static_assert(offsetof(struct airoha_fxs_info, irq_count) == 128, "irq_count @ 128");

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		exit(1); \
	} \
} while (0)

/* =========================================================================
 * Test 1: 2 GiB DMA Address Preservation & PCM Timeslot / Descriptor Packing
 * ========================================================================= */

static void test_pcm_dma_and_slots(void)
{
	/* 1 GiB low DRAM (0x80000000..0xbfffffff) and 2 GiB high DRAM (0xc0000000..0xffffffff) */
	const uint64_t addrs[] = {
		0x80000000ULL,
		0x9abcdef0ULL,
		0xbffff000ULL,
		0xc0001000ULL, /* Critical 2 GiB test address (bit 30 set!) */
		0xdeadbeefULL,
		0xfffff000ULL,
	};
	size_t i;

	for (i = 0; i < sizeof(addrs) / sizeof(addrs[0]); i++) {
		CHECK(en7581_pcm_dma_addr_valid(addrs[i]));
		CHECK(en7581_pcm_dma_addr_to_reg(addrs[i]) == (uint32_t)addrs[i]);
	}

	/* Explicitly ensure bit 30 is preserved on 0xc0001000 (not stripped!) */
	CHECK(en7581_pcm_dma_addr_to_reg(0xc0001000ULL) == 0xc0001000u);
	CHECK((en7581_pcm_dma_addr_to_reg(0xc0001000ULL) & (1u << 30)) != 0u);

	/* >32-bit addresses must fail validation */
	CHECK(!en7581_pcm_dma_addr_valid(0x100000000ULL));
	CHECK(!en7581_pcm_dma_addr_valid(0x1c0001000ULL));

	/* Verify default XG2010G 16-bit linear timeslot packing */
	CHECK(en7581_pcm_pack_slot_pair(0, true, 16, true) == 0x10101000u);
	CHECK(en7581_pcm_pack_slot_pair(32, true, 48, true) == 0x10301020u);
	CHECK(en7581_pcm_pack_slot_pair(64, true, 80, true) == 0x10501040u);
	CHECK(en7581_pcm_pack_slot_pair(96, true, 112, true) == 0x10701060u);

	/* Verify 8-bit mode encoding */
	CHECK(en7581_pcm_pack_slot_pair(0, false, 8, false) == 0x00080000u);

	/* Verify descriptor status word */
	CHECK(en7581_pcm_desc_status(80, true) == (0x80000000u | 80u));
	CHECK(en7581_pcm_desc_status(80, false) == 80u);

	/* Verify BIT(17) silence-bug sanitization */
	CHECK(en7581_pcm_iface_sanitize(0xf5071306u) == 0xf5051306u);
	CHECK(en7581_pcm_iface_sanitize(0xf5051306u) == 0xf5051306u);

	printf("[PASS] test_pcm_dma_and_slots\n");
}

/* =========================================================================
 * Test 2: Si32192 29-bit RAM Pack/Unpack/Sign-Extend, VBAT, SPI & ID Helpers
 * ========================================================================= */

static void test_si3219x_codecs(void)
{
	const uint32_t vectors[] = {
		0x00000000u,
		0x00000001u,
		0x0051eb82u,
		0x03d70a20u,
		0x0fffffffu,
		0x10000000u,
		0x12345678u,
		0x1d7fa500u,
		0x1ffdacd7u,
		0x1fffffffu,
	};
	size_t i;

	for (i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
		uint8_t packed[4];
		uint32_t unpacked;

		si3219x_ram_pack_bytes(vectors[i], packed);
		CHECK((packed[0] & 0x07u) == 0u);
		unpacked = si3219x_ram_unpack_bytes(packed);
		CHECK(unpacked == (vectors[i] & SI3219X_RAM_MASK29));
	}

	/* Sign-extension boundaries */
	CHECK(si3219x_ram_sext29(0x00000000u) == 0);
	CHECK(si3219x_ram_sext29(0x0fffffffu) == 268435455);
	CHECK(si3219x_ram_sext29(0x10000000u) == -268435456);
	CHECK(si3219x_ram_sext29(0x1fffffffu) == -1);
	CHECK(si3219x_ram_sext29(0x1ffffffeu) == -2);

	/* 11-bit RAM address hi/lo split */
	CHECK(si3219x_ram_addr_hi(0x0003u) == 0x00u);
	CHECK(si3219x_ram_addr_lo(0x0003u) == 0x03u);
	CHECK(si3219x_ram_addr_hi(0x0604u) == 0xc0u);
	CHECK(si3219x_ram_addr_lo(0x0604u) == 0x04u);
	CHECK(si3219x_ram_addr_hi(0x07ffu) == 0xe0u);
	CHECK(si3219x_ram_addr_lo(0x07ffu) == 0xffu);

	/* VBAT conversion (~5.0 V and ~60.0 V) */
	CHECK(abs(si3219x_vbat_raw_to_mv(SI3219X_VBAT_5V_COUNTS) - 5000) <= 5);
	CHECK(abs(si3219x_vbat_raw_to_mv(0x03d70a20u) - 60000) <= 50);
	CHECK(si3219x_vbat_raw_to_mv(0x00000000u) == 0);
	CHECK(si3219x_vbat_raw_to_mv(0x1fae147eu) < -4900); /* approx -5 V */

	/* SPI control framing */
	CHECK(si3219x_spi_ctrl_byte(0, false, false) == 0x20u);
	CHECK(si3219x_spi_ctrl_byte(1, false, false) == 0x30u);
	CHECK(si3219x_spi_ctrl_byte(0, true, false)  == 0x60u);
	CHECK(si3219x_spi_ctrl_byte(1, true, false)  == 0x70u);
	CHECK(si3219x_spi_ctrl_byte(0, false, true)  == 0xa0u);

	/* Chip ID decoding (XG2010G observed values 0xaa and 0x2a) */
	CHECK(si3219x_id_valid(0xaa));
	CHECK(si3219x_id_part(0xaa) == SI3219X_PART_32192);
	CHECK(si3219x_id_rev(0xaa) == 2);
	CHECK(si3219x_id_valid(0x2a));
	CHECK(si3219x_id_part(0x2a) == SI3219X_PART_32192);
	CHECK(si3219x_id_rev(0x2a) == 2);
	CHECK(!si3219x_id_valid(0x00));
	CHECK(!si3219x_id_valid(0xff));
	CHECK(strcmp(si3219x_part_name(SI3219X_PART_32192), "Si32192") == 0);

	printf("[PASS] test_si3219x_codecs\n");
}

/* =========================================================================
 * Test 3: Fixed-Point dB Gain Scaling Math
 * ========================================================================= */

static void test_db_gain_math(void)
{
	const uint32_t tx_nom = SI3219X_TXACGAIN_600R; /* 0x0121f3f5 */
	const uint32_t rx_nom = SI3219X_RXACGAIN_600R; /* 0x088e0c58 */
	int db;

	/* 0 dB must be exact unity */
	CHECK(si3219x_scale_gain_db(tx_nom, 0) == tx_nom);
	CHECK(si3219x_scale_gain_db(rx_nom, 0) == rx_nom);

	/* Verify every dB step from -24 to +12 on tx_nom within 0.05% of 10^(db/20) */
	for (db = SI3219X_GAIN_DB_MIN; db <= SI3219X_GAIN_DB_MAX; db++) {
		double expected = (double)tx_nom * pow(10.0, (double)db / 20.0);
		uint32_t got = si3219x_scale_gain_db(tx_nom, db);
		double rel_err = fabs((double)got - expected) / expected;

		CHECK(rel_err < 0.0005);
	}

	/* Verify clamping of out-of-range dB inputs */
	CHECK(si3219x_scale_gain_db(tx_nom, -40) == si3219x_scale_gain_db(tx_nom, -24));
	CHECK(si3219x_scale_gain_db(tx_nom, +30) == si3219x_scale_gain_db(tx_nom, +12));

	/* Verify positive 29-bit saturation protection (must NOT sign-flip!) */
	CHECK(si3219x_scale_gain_db(rx_nom, +6) == SI3219X_RAM_MAX_POS29);
	CHECK(si3219x_scale_gain_db(rx_nom, +12) == SI3219X_RAM_MAX_POS29);

	printf("[PASS] test_db_gain_math\n");
}

/* =========================================================================
 * Test 4: 8192-Sample Ring FIFO Wrap-Around Integrity
 * ========================================================================= */

static void test_ring_fifo_wrap(void)
{
	struct airoha_fxs_fifo fifo;
	int16_t in_blk[333];
	int16_t out_blk[333];
	uint32_t seq_in = 0, seq_out = 0;
	int round;

	airoha_fxs_fifo_reset(&fifo);
	CHECK(airoha_fxs_fifo_count(&fifo) == 0);
	CHECK(airoha_fxs_fifo_space(&fifo) == AIROHA_FXS_FIFO_SAMPLES);

	/* Push and pop prime-sized blocks across >10 full 8192-sample wraps */
	for (round = 0; round < 300; round++) {
		uint32_t i, pushed, popped;

		for (i = 0; i < 333u; i++)
			in_blk[i] = (int16_t)((seq_in + i) * 37u - 16000u);

		pushed = airoha_fxs_fifo_push(&fifo, in_blk, 333u);
		CHECK(pushed == 333u);
		seq_in += pushed;

		/* Pop 250 samples on even rounds, 416 on odd rounds (except first) */
		if (round > 0 && (round & 1) == 0) {
			popped = airoha_fxs_fifo_pop(&fifo, out_blk, 333u);
			CHECK(popped == 333u);
			for (i = 0; i < popped; i++)
				CHECK(out_blk[i] == (int16_t)((seq_out + i) * 37u - 16000u));
			seq_out += popped;
		} else if ((round & 1) == 1) {
			popped = airoha_fxs_fifo_pop(&fifo, out_blk, 333u);
			CHECK(popped == 333u);
			for (i = 0; i < popped; i++)
				CHECK(out_blk[i] == (int16_t)((seq_out + i) * 37u - 16000u));
			seq_out += popped;
		}
	}

	/* Drain remaining and verify full boundary */
	while (airoha_fxs_fifo_count(&fifo) > 0) {
		uint32_t i, popped = airoha_fxs_fifo_pop(&fifo, out_blk, 333u);

		for (i = 0; i < popped; i++)
			CHECK(out_blk[i] == (int16_t)((seq_out + i) * 37u - 16000u));
		seq_out += popped;
	}
	CHECK(seq_in == seq_out);
	CHECK(airoha_fxs_fifo_count(&fifo) == 0);

	/* Overflow protection: filling past 8192 stops cleanly at 8192 */
	{
		uint32_t total = 0;
		for (round = 0; round < 40; round++)
			total += airoha_fxs_fifo_push(&fifo, in_blk, 333u);
		CHECK(total == AIROHA_FXS_FIFO_SAMPLES);
		CHECK(airoha_fxs_fifo_space(&fifo) == 0);
	}

	printf("[PASS] test_ring_fifo_wrap\n");
}

/* =========================================================================
 * Test 5: Pure-Integer Tone Synthesizer Frequency & Cadence Accuracy
 * ========================================================================= */

static double dft_mag_at_hz(const int16_t *samples, size_t n, double freq_hz)
{
	double re = 0.0, im = 0.0;
	size_t i;

	for (i = 0; i < n; i++) {
		double angle = 2.0 * M_PI * freq_hz * (double)i / 8000.0;
		re += (double)samples[i] * cos(angle);
		im -= (double)samples[i] * sin(angle);
	}
	return 2.0 * hypot(re, im) / (double)n;
}

static int64_t energy_window(const int16_t *samples, size_t start, size_t len)
{
	int64_t sum = 0;
	size_t i;

	for (i = start; i < start + len; i++)
		sum += (int64_t)samples[i] * (int64_t)samples[i];
	return sum;
}

static void test_tone_synthesizer(void)
{
	struct airoha_fxs_tone_gen tg;
	int16_t buf[1600]; /* 200 ms @ 8 kHz */
	size_t i;

	/* OFF -> exact zeros */
	airoha_fxs_tone_set(&tg, FXS_TONE_OFF);
	airoha_fxs_tone_render(&tg, buf, 1600);
	for (i = 0; i < 1600; i++)
		CHECK(buf[i] == 0);

	/* Single-tone frequency tests */
	{
		const struct {
			uint32_t mode;
			double target_hz;
			double reject_hz;
		} cases[] = {
			{ FXS_TONE_DIAL,    450.0,  1000.0 },
			{ FXS_TONE_JP_DIAL, 400.0,   450.0 },
			{ FXS_TONE_CED,    2100.0,  1000.0 },
			{ FXS_TONE_1KHZ,   1000.0,   450.0 },
		};

		for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
			double m_sig, m_rej;

			airoha_fxs_tone_set(&tg, cases[i].mode);
			airoha_fxs_tone_render(&tg, buf, 1600);
			m_sig = dft_mag_at_hz(buf, 1600, cases[i].target_hz);
			m_rej = dft_mag_at_hz(buf, 1600, cases[i].reject_hz);
			CHECK(m_sig > 6000.0 && m_sig < 7000.0);
			CHECK(m_rej < 50.0);
		}
	}

	/* Dual-tone US_DIAL (350 Hz + 440 Hz) */
	airoha_fxs_tone_set(&tg, FXS_TONE_US_DIAL);
	airoha_fxs_tone_render(&tg, buf, 1600);
	CHECK(dft_mag_at_hz(buf, 1600, 350.0) > 4200.0);
	CHECK(dft_mag_at_hz(buf, 1600, 440.0) > 4200.0);
	CHECK(dft_mag_at_hz(buf, 1600, 1000.0) < 50.0);

	/* BUSY cadence: 350 ms ON (2800 samples) / 350 ms OFF (2800 samples) */
	{
		int16_t *busy = malloc(8400 * sizeof(int16_t));
		CHECK(busy != NULL);
		airoha_fxs_tone_set(&tg, FXS_TONE_BUSY);
		airoha_fxs_tone_render(&tg, busy, 8400);
		CHECK(energy_window(busy, 0, 2800) > 1000000000LL);
		CHECK(energy_window(busy, 2800, 2800) == 0LL);
		CHECK(energy_window(busy, 5600, 2800) > 1000000000LL);
		CHECK(dft_mag_at_hz(busy, 1600, 450.0) > 6000.0);
		free(busy);
	}

	/* RINGBACK cadence: 1000 ms ON (8000 samples) / 4000 ms OFF (32000 samples) */
	{
		int16_t *rb = malloc(48000 * sizeof(int16_t));
		CHECK(rb != NULL);
		airoha_fxs_tone_set(&tg, FXS_TONE_RINGBACK);
		airoha_fxs_tone_render(&tg, rb, 48000);
		CHECK(energy_window(rb, 0, 8000) > 1000000000LL);
		CHECK(energy_window(rb, 8000, 32000) == 0LL);
		CHECK(energy_window(rb, 40000, 8000) > 1000000000LL);
		free(rb);
	}

	printf("[PASS] test_tone_synthesizer\n");
}

int main(void)
{
	test_pcm_dma_and_slots();
	test_si3219x_codecs();
	test_db_gain_math();
	test_ring_fifo_wrap();
	test_tone_synthesizer();
	printf("ALL HOST C11 ABI & DSP UNIT TESTS PASSED!\n");
	return 0;
}
