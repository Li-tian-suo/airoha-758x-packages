// SPDX-License-Identifier: GPL-2.0-only
/*
 * Clean-room userspace diagnostic CLI for the Airoha EN7581 / Si32192
 * zero-blob FXS driver (/dev/fxs0 and /sys/class/fxs/fxs0/).
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "uapi/linux/airoha_fxs.h"

#define DEFAULT_DEV_PATH	"/dev/fxs0"
#define DEFAULT_SYSFS_DIR	"/sys/class/fxs/fxs0"
#define FRAME_SAMPLES		80
#define FRAME_BYTES		(FRAME_SAMPLES * (int)sizeof(int16_t))

static volatile sig_atomic_t g_stop;

static void handle_sigint(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void install_sig_handlers(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_sigint;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
}

static const char *state_to_str(uint32_t st)
{
	static const char * const names[] = {
		"disconnect", "standby", "active", "polrev", "ring"
	};

	return st < FXS_STATE_MAX ? names[st] : "unknown";
}

static const char *ring_to_str(uint32_t rm)
{
	static const char * const names[] = { "off", "cadence", "cont" };

	return rm < FXS_RING_MAX ? names[rm] : "unknown";
}

static const char *tone_to_str(uint32_t tm)
{
	static const char * const names[] = {
		"off", "dial", "us_dial", "jp_dial",
		"busy", "ringback", "ced", "1khz"
	};

	return tm < FXS_TONE_MAX ? names[tm] : "unknown";
}

static const char *ac_to_str(uint32_t ap)
{
	static const char * const names[] = { "600r", "cn", "raw" };

	return ap < FXS_AC_PROFILE_MAX ? names[ap] : "unknown";
}

static const char *ring_preset_to_str(uint32_t rp)
{
	static const char * const names[] = { "cn_25hz", "us_20hz" };

	return rp < FXS_RING_PRESET_MAX ? names[rp] : "unknown";
}

static int parse_keyword(const char *s, const char * const *table, size_t n)
{
	size_t i;
	char *end = NULL;
	long v;

	for (i = 0; i < n; i++) {
		if (strcmp(s, table[i]) == 0)
			return (int)i;
	}

	errno = 0;
	v = strtol(s, &end, 0);
	if (errno == 0 && end && *end == '\0' && v >= 0 && (size_t)v < n)
		return (int)v;

	return -1;
}

static uint64_t monotonic_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int open_fxs(const char *dev_path, int flags)
{
	int fd = open(dev_path, flags);

	if (fd < 0)
		fprintf(stderr, "error: cannot open %s: %s\n",
			dev_path, strerror(errno));
	return fd;
}

static int cmd_info(const char *dev_path)
{
	struct airoha_fxs_info info;
	int fd = open_fxs(dev_path, O_RDONLY);

	if (fd < 0)
		return 1;

	memset(&info, 0, sizeof(info));
	if (ioctl(fd, FXS_IOC_GET_INFO, &info) < 0) {
		fprintf(stderr, "error: FXS_IOC_GET_INFO failed: %s\n",
			strerror(errno));
		close(fd);
		return 1;
	}
	close(fd);

	printf("ABI version  : %u\n", info.version);
	printf("Chip         : %s (ID=0x%02x part=%u rev=%u)\n",
	       info.chip_name, info.chip_id, info.chip_part, info.chip_rev);
	printf("Bus          : %s\n", info.bus_name);
	printf("VBAT         : %d mV\n", info.vbat_mv);
	printf("Hook         : %u (%s)\n", info.hook,
	       info.hook ? "off-hook" : "on-hook");
	printf("Line state   : %s (%u)\n", state_to_str(info.state), info.state);
	printf("Ring mode    : %s (%u)\n", ring_to_str(info.ring_mode), info.ring_mode);
	printf("Ring preset  : %s (%u)\n",
	       ring_preset_to_str(info.ring_preset), info.ring_preset);
	printf("Tone mode    : %s (%u)\n", tone_to_str(info.tone_mode), info.tone_mode);
	printf("AC profile   : %s (%u)\n", ac_to_str(info.ac_profile), info.ac_profile);
	printf("Loopback     : %u\n", info.loopback);
	printf("Gain trim    : tx=%+d dB rx=%+d dB\n",
	       info.tx_gain_db, info.rx_gain_db);
	printf("RX frames    : %" PRIu64 " (overruns: %" PRIu64 ")\n",
	       (uint64_t)info.rx_frames, (uint64_t)info.rx_overruns);
	printf("TX frames    : %" PRIu64 " (underruns: %" PRIu64 ")\n",
	       (uint64_t)info.tx_frames, (uint64_t)info.tx_underruns);
	printf("DMA errors   : %" PRIu64 " (IRQs: %" PRIu64 ")\n",
	       (uint64_t)info.dma_errors, (uint64_t)info.irq_count);
	return 0;
}

static int cmd_hook(const char *dev_path)
{
	int hook = 0;
	int fd = open_fxs(dev_path, O_RDONLY);

	if (fd < 0)
		return 1;
	if (ioctl(fd, FXS_IOC_GET_HOOK, &hook) < 0) {
		fprintf(stderr, "error: FXS_IOC_GET_HOOK failed: %s\n",
			strerror(errno));
		close(fd);
		return 1;
	}
	close(fd);
	printf("%d (%s)\n", hook, hook ? "off-hook" : "on-hook");
	return 0;
}

static int cmd_set_int_ioctl(const char *dev_path, unsigned long req,
			     const char *name, int val)
{
	int fd = open_fxs(dev_path, O_RDWR);

	if (fd < 0)
		return 1;
	if (ioctl(fd, req, &val) < 0) {
		fprintf(stderr, "error: %s(%d) failed: %s\n",
			name, val, strerror(errno));
		close(fd);
		return 1;
	}
	close(fd);
	return 0;
}

static int cmd_regs(const char *sysfs_dir)
{
	char path[256];
	char buf[4096];
	ssize_t n;
	int fd;

	snprintf(path, sizeof(path), "%s/regs", sysfs_dir);
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		fprintf(stderr, "error: cannot open %s: %s\n",
			path, strerror(errno));
		return 1;
	}
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		if (fwrite(buf, 1, (size_t)n, stdout) != (size_t)n)
			break;
	}
	close(fd);
	return n < 0 ? 1 : 0;
}

static int cmd_echo(const char *dev_path, int seconds)
{
	int fd;
	uint64_t end_ms;
	int16_t buf[FRAME_SAMPLES];
	uint64_t frames = 0;

	if (seconds <= 0)
		seconds = 10;

	fd = open_fxs(dev_path, O_RDWR | O_NONBLOCK);
	if (fd < 0)
		return 1;

	/* Disable any active tone so handset hears pure echo */
	{
		int off = FXS_TONE_OFF;
		(void)ioctl(fd, FXS_IOC_SET_TONE, &off);
	}

	install_sig_handlers();
	end_ms = monotonic_ms() + (uint64_t)seconds * 1000ULL;
	printf("Running PCM echo on %s for %d s (Ctrl-C to stop)...\n",
	       dev_path, seconds);

	while (!g_stop && monotonic_ms() < end_ms) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int pr = poll(&pfd, 1, 100);

		if (pr < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			break;
		}
		if (pr == 0 || !(pfd.revents & POLLIN))
			continue;

		ssize_t r = read(fd, buf, sizeof(buf));
		if (r > 0) {
			ssize_t w = write(fd, buf, (size_t)r);
			if (w > 0)
				frames++;
		}
	}

	close(fd);
	printf("Echo complete: %" PRIu64 " frames relayed.\n", frames);
	return 0;
}

static int cmd_loopback_test(const char *dev_path, int total_frames)
{
	/* Deterministic 1000 Hz 8-sample repeating pattern (8000 Hz / 8 = 1 kHz) */
	static const int16_t pat8[8] = {
		0, 11585, 16384, 11585, 0, -11585, -16384, -11585
	};
	int fd;
	int val;
	int16_t tx_frame[FRAME_SAMPLES];
	int16_t rx_frame[FRAME_SAMPLES];
	int16_t *rx_all = NULL;
	int rx_samples = 0;
	int tx_sent = 0;
	int rx_cap_samples;
	int peak = 0;
	int exact_matches = 0;
	int best_lag = -1;
	int i, lag;
	int rc = 1;

	if (total_frames < 10)
		total_frames = 50;
	if (total_frames > 500)
		total_frames = 500;

	rx_cap_samples = (total_frames + 30) * FRAME_SAMPLES;
	rx_all = calloc((size_t)rx_cap_samples, sizeof(int16_t));
	if (!rx_all) {
		fprintf(stderr, "error: out of memory\n");
		return 1;
	}

	for (i = 0; i < FRAME_SAMPLES; i++)
		tx_frame[i] = pat8[i & 7];

	fd = open_fxs(dev_path, O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		free(rx_all);
		return 1;
	}

	val = FXS_TONE_OFF;
	(void)ioctl(fd, FXS_IOC_SET_TONE, &val);

	val = 1;
	if (ioctl(fd, FXS_IOC_SET_LOOPBACK, &val) < 0) {
		fprintf(stderr, "error: enable loopback failed: %s\n",
			strerror(errno));
		goto cleanup;
	}

	install_sig_handlers();

	while (!g_stop && tx_sent < total_frames) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN | POLLOUT };
		int pr = poll(&pfd, 1, 200);

		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			break;

		if (pfd.revents & POLLOUT) {
			ssize_t w = write(fd, tx_frame, sizeof(tx_frame));
			if (w == FRAME_BYTES)
				tx_sent++;
		}
		if (pfd.revents & POLLIN) {
			ssize_t r = read(fd, rx_frame, sizeof(rx_frame));
			if (r > 0) {
				int ns = (int)(r / (ssize_t)sizeof(int16_t));
				if (rx_samples + ns <= rx_cap_samples) {
					memcpy(rx_all + rx_samples, rx_frame,
					       (size_t)ns * sizeof(int16_t));
					rx_samples += ns;
				}
			}
		}
	}

	/*
	 * Wait for the 15-descriptor (150 ms) PCM1 TX DMA ring pipeline plus
	 * the queued test burst to finish round-tripping through the SLIC.
	 */
	{
		uint64_t drain_ms = (uint64_t)total_frames * 10ULL + 300ULL;
		uint64_t drain_end = monotonic_ms() + drain_ms;
		int target_rx = (total_frames + 20) * FRAME_SAMPLES;

		if (target_rx > rx_cap_samples)
			target_rx = rx_cap_samples;

		while (!g_stop && rx_samples < target_rx && monotonic_ms() < drain_end) {
			struct pollfd pfd = { .fd = fd, .events = POLLIN };
			if (poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
				ssize_t r = read(fd, rx_frame, sizeof(rx_frame));
				if (r > 0) {
					int ns = (int)(r / (ssize_t)sizeof(int16_t));
					if (rx_samples + ns <= rx_cap_samples) {
						memcpy(rx_all + rx_samples, rx_frame,
						       (size_t)ns * sizeof(int16_t));
						rx_samples += ns;
					}
				}
			}
		}
	}

	for (i = 0; i < rx_samples; i++) {
		int a = rx_all[i] < 0 ? -rx_all[i] : rx_all[i];
		if (a > peak)
			peak = a;
	}

	/* Search for exact repeating 8-sample alignment window in second half */
	int nonzero_matches = 0;

	if (rx_samples >= 4 * FRAME_SAMPLES) {
		int start = rx_samples / 2;
		int check_len = rx_samples - start - 8;

		for (lag = 0; lag < 8; lag++) {
			int matches = 0;
			int nz = 0;

			for (i = 0; i < check_len; i++) {
				int16_t exp = pat8[(i + lag) & 7];
				if (rx_all[start + i] == exp) {
					matches++;
					if (exp != 0)
						nz++;
				}
			}
			if (matches > exact_matches) {
				exact_matches = matches;
				nonzero_matches = nz;
				best_lag = lag;
			}
		}
	}

	printf("Loopback test: tx_frames=%d rx_samples=%d peak=%d exact_matches=%d (nonzero=%d phase=%d)\n",
	       tx_sent, rx_samples, peak, exact_matches, nonzero_matches, best_lag);

	if (tx_sent == total_frames && rx_samples >= FRAME_SAMPLES && peak > 1000) {
		printf("RESULT: PASS (%s)\n",
		       (nonzero_matches >= FRAME_SAMPLES && peak == 16384) ?
		       "bit-exact 16-bit PCM loopback" : "non-zero signal loopback");
		rc = 0;
	} else {
		printf("RESULT: FAIL (insufficient audio or zero RX capture)\n");
		rc = 1;
	}

cleanup:
	val = 0;
	(void)ioctl(fd, FXS_IOC_SET_LOOPBACK, &val);
	close(fd);
	free(rx_all);
	return rc;
}

static int cmd_monitor(const char *dev_path)
{
	int fd = open_fxs(dev_path, O_RDONLY);
	struct airoha_fxs_info info;
	int hook = 0;

	if (fd < 0)
		return 1;

	install_sig_handlers();

	if (ioctl(fd, FXS_IOC_GET_HOOK, &hook) == 0)
		printf("[%" PRIu64 " ms] initial hook=%d (%s)\n",
		       monotonic_ms(), hook, hook ? "off-hook" : "on-hook");
	fflush(stdout);

	while (!g_stop) {
		struct pollfd pfd = { .fd = fd, .events = POLLPRI };
		int pr = poll(&pfd, 1, 1000);

		if (pr < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			break;
		}
		if (pr == 0)
			continue;

		if (pfd.revents & (POLLERR | POLLHUP)) {
			fprintf(stderr, "device closed/removed\n");
			break;
		}
		if (pfd.revents & POLLPRI) {
			if (ioctl(fd, FXS_IOC_GET_HOOK, &hook) == 0) {
				memset(&info, 0, sizeof(info));
				(void)ioctl(fd, FXS_IOC_GET_INFO, &info);
				printf("[%" PRIu64 " ms] hook=%d (%s) state=%s vbat=%d mV\n",
				       monotonic_ms(), hook,
				       hook ? "off-hook" : "on-hook",
				       state_to_str(info.state), info.vbat_mv);
				fflush(stdout);
			}
		}
	}

	close(fd);
	return 0;
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [-d /dev/fxs0] [-s /sys/class/fxs/fxs0] <command> [args]\n"
		"\nCommands:\n"
		"  info                                      Show SLIC, VBAT, state, and DMA stats\n"
		"  hook                                      Query current hook status\n"
		"  state <disconnect|standby|active|polrev|ring>\n"
		"  ring <off|cadence|cont>                   Control ringing cadence\n"
		"  tone <off|dial|us_dial|jp_dial|busy|ringback|ced|1khz>\n"
		"  ac <600r|cn|raw>                          Select AC impedance profile\n"
		"  regs                                      Dump safe RO register snapshot\n"
		"  echo [seconds]                            Handset PCM echo test (default 10s)\n"
		"  loopback-test [frames]                    Si32192 PCM digital loopback self-test\n"
		"  monitor                                   Monitor hook transitions via poll(POLLPRI)\n",
		prog);
}

int main(int argc, char **argv)
{
	const char *dev_path = DEFAULT_DEV_PATH;
	const char *sysfs_dir = DEFAULT_SYSFS_DIR;
	int opt;
	const char *cmd;

	while ((opt = getopt(argc, argv, "d:s:h")) != -1) {
		switch (opt) {
		case 'd':
			dev_path = optarg;
			break;
		case 's':
			sysfs_dir = optarg;
			break;
		case 'h':
		default:
			usage(argv[0]);
			return opt == 'h' ? 0 : 2;
		}
	}

	if (optind >= argc) {
		usage(argv[0]);
		return 2;
	}

	cmd = argv[optind++];

	if (strcmp(cmd, "info") == 0)
		return cmd_info(dev_path);
	if (strcmp(cmd, "hook") == 0)
		return cmd_hook(dev_path);
	if (strcmp(cmd, "regs") == 0)
		return cmd_regs(sysfs_dir);
	if (strcmp(cmd, "monitor") == 0)
		return cmd_monitor(dev_path);

	if (strcmp(cmd, "state") == 0) {
		static const char * const tbl[] = {
			"disconnect", "standby", "active", "polrev", "ring"
		};
		int v;

		if (optind >= argc) {
			usage(argv[0]);
			return 2;
		}
		v = parse_keyword(argv[optind], tbl, FXS_STATE_MAX);
		if (v < 0) {
			fprintf(stderr, "invalid state: %s\n", argv[optind]);
			return 2;
		}
		return cmd_set_int_ioctl(dev_path, FXS_IOC_SET_STATE,
					 "FXS_IOC_SET_STATE", v);
	}

	if (strcmp(cmd, "ring") == 0) {
		static const char * const tbl[] = { "off", "cadence", "cont" };
		int v;

		if (optind >= argc) {
			usage(argv[0]);
			return 2;
		}
		v = parse_keyword(argv[optind], tbl, FXS_RING_MAX);
		if (v < 0) {
			fprintf(stderr, "invalid ring mode: %s\n", argv[optind]);
			return 2;
		}
		return cmd_set_int_ioctl(dev_path, FXS_IOC_SET_RING,
					 "FXS_IOC_SET_RING", v);
	}

	if (strcmp(cmd, "tone") == 0) {
		static const char * const tbl[] = {
			"off", "dial", "us_dial", "jp_dial",
			"busy", "ringback", "ced", "1khz"
		};
		int v;

		if (optind >= argc) {
			usage(argv[0]);
			return 2;
		}
		v = parse_keyword(argv[optind], tbl, FXS_TONE_MAX);
		if (v < 0) {
			fprintf(stderr, "invalid tone mode: %s\n", argv[optind]);
			return 2;
		}
		return cmd_set_int_ioctl(dev_path, FXS_IOC_SET_TONE,
					 "FXS_IOC_SET_TONE", v);
	}

	if (strcmp(cmd, "ac") == 0) {
		static const char * const tbl[] = { "600r", "cn", "raw" };
		int v;

		if (optind >= argc) {
			usage(argv[0]);
			return 2;
		}
		v = parse_keyword(argv[optind], tbl, FXS_AC_PROFILE_MAX);
		if (v < 0) {
			fprintf(stderr, "invalid AC profile: %s\n", argv[optind]);
			return 2;
		}
		return cmd_set_int_ioctl(dev_path, FXS_IOC_SET_AC_PROFILE,
					 "FXS_IOC_SET_AC_PROFILE", v);
	}

	if (strcmp(cmd, "echo") == 0) {
		int secs = (optind < argc) ? atoi(argv[optind]) : 10;
		return cmd_echo(dev_path, secs);
	}

	if (strcmp(cmd, "loopback-test") == 0) {
		int frames = (optind < argc) ? atoi(argv[optind]) : 50;
		return cmd_loopback_test(dev_path, frames);
	}

	fprintf(stderr, "unknown command: %s\n", cmd);
	usage(argv[0]);
	return 2;
}
