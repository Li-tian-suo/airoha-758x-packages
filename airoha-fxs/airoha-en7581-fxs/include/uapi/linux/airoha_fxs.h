/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * Userspace ABI for the Airoha EN7581 / Si32192 FXS character device
 * (/dev/fxs0).
 *
 * Audio format: 8000 Hz, mono, 16-bit signed little-endian linear PCM (S16_LE).
 */

#ifndef _UAPI_LINUX_AIROHA_FXS_H_
#define _UAPI_LINUX_AIROHA_FXS_H_

#include <linux/ioctl.h>
#include <linux/types.h>

#define AIROHA_FXS_ABI_VERSION		1u

#define FXS_IOC_MAGIC			'F'

enum airoha_fxs_state {
	FXS_STATE_DISCONNECT = 0,	/* OPEN */
	FXS_STATE_STANDBY    = 1,	/* FWD_OHT */
	FXS_STATE_ACTIVE     = 2,	/* FWD_ACTIVE */
	FXS_STATE_POLREV     = 3,	/* REV_ACTIVE */
	FXS_STATE_RING       = 4,	/* RINGING */
	FXS_STATE_MAX
};

enum airoha_fxs_ring_mode {
	FXS_RING_OFF     = 0,
	FXS_RING_CADENCE = 1,		/* 1s ON / 4s OFF with auto ring-trip */
	FXS_RING_CONT    = 2,		/* Continuous with auto ring-trip */
	FXS_RING_MAX
};

enum airoha_fxs_tone_mode {
	FXS_TONE_OFF      = 0,
	FXS_TONE_DIAL     = 1,		/* 450 Hz CN dial tone */
	FXS_TONE_US_DIAL  = 2,		/* 350 + 440 Hz US dial tone */
	FXS_TONE_JP_DIAL  = 3,		/* 400 Hz JP dial tone */
	FXS_TONE_BUSY     = 4,		/* 450 Hz 350 ms ON / 350 ms OFF */
	FXS_TONE_RINGBACK = 5,		/* 450 Hz 1000 ms ON / 4000 ms OFF */
	FXS_TONE_CED      = 6,		/* 2100 Hz fax/modem CED tone */
	FXS_TONE_1KHZ     = 7,		/* 1000 Hz continuous test tone */
	FXS_TONE_MAX
};

enum airoha_fxs_ac_profile {
	FXS_AC_PROFILE_600R = 0,	/* 600-ohm flat resistive */
	FXS_AC_PROFILE_CN   = 1,	/* China PSTN 200 + 680 || 100 nF */
	FXS_AC_PROFILE_RAW  = 2,	/* Bypass / raw gain */
	FXS_AC_PROFILE_MAX
};

enum airoha_fxs_ring_preset {
	FXS_RING_PRESET_CN_25HZ = 0,	/* 25 Hz ~55 Vrms (default) */
	FXS_RING_PRESET_US_20HZ = 1,	/* 20 Hz ~50 Vrms */
	FXS_RING_PRESET_MAX
};

struct airoha_fxs_info {
	__u32 version;			/* AIROHA_FXS_ABI_VERSION */
	__u32 chip_id;			/* Raw Si32192 ID register (0x00) */
	__u32 chip_part;		/* Decoded part number (5 = Si32192) */
	__u32 chip_rev;			/* Decoded silicon revision */
	char  chip_name[16];		/* NUL-terminated part name */
	char  bus_name[16];		/* NUL-terminated bus name ("ISI") */
	__s32 vbat_mv;			/* Measured VBAT in millivolts */
	__u32 hook;			/* 0 = on-hook, 1 = off-hook */
	__u32 state;			/* enum airoha_fxs_state */
	__u32 ring_mode;		/* enum airoha_fxs_ring_mode */
	__u32 tone_mode;		/* enum airoha_fxs_tone_mode */
	__u32 ac_profile;		/* enum airoha_fxs_ac_profile */
	__u32 ring_preset;		/* enum airoha_fxs_ring_preset */
	__u32 loopback;			/* 0 = normal, 1 = SLIC PCM loopback */
	__s32 tx_gain_db;		/* Capture gain trim in dB (-24..+12) */
	__s32 rx_gain_db;		/* Playback gain trim in dB (-24..+12) */
	__u64 rx_frames;		/* Total 10 ms RX frames processed */
	__u64 tx_frames;		/* Total 10 ms TX frames processed */
	__u64 rx_overruns;		/* RX FIFO / DMA overrun count */
	__u64 tx_underruns;		/* TX FIFO / DMA underrun count */
	__u64 dma_errors;		/* PCM DMA hardware error count */
	__u64 irq_count;		/* PCM IRQ service count */
};

#define FXS_IOC_GET_HOOK	_IOR(FXS_IOC_MAGIC, 1, int)
#define FXS_IOC_SET_STATE	_IOW(FXS_IOC_MAGIC, 2, int)
#define FXS_IOC_SET_RING	_IOW(FXS_IOC_MAGIC, 3, int)
#define FXS_IOC_SET_TONE	_IOW(FXS_IOC_MAGIC, 4, int)
#define FXS_IOC_SET_LOOPBACK	_IOW(FXS_IOC_MAGIC, 5, int)
#define FXS_IOC_SET_AC_PROFILE	_IOW(FXS_IOC_MAGIC, 6, int)
#define FXS_IOC_GET_INFO	_IOR(FXS_IOC_MAGIC, 7, struct airoha_fxs_info)

#endif /* _UAPI_LINUX_AIROHA_FXS_H_ */
