/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * airoha-fault-logd — Zero-dependency persistent hardware/PON anomaly blackbox
 * for Airoha AN7581/AN7583 targets.
 *
 * Watches /dev/kmsg (event-driven poll), xPON/GDM2 recovery_status counter
 * deltas, PBUS/RBUS bus monitor faults, active PON link drops, thermal trips,
 * and /sys/fs/pstore crash dumps.  Persists bounded, crash-safe JSONL incident
 * snapshots to flash (/etc/airoha/fault-history.jsonl) with burst coalescing,
 * per-category cooldowns, and a hard daily write budget to protect NAND wear.
 */

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_LOG_PATH        "/etc/airoha/fault-history.jsonl"
#define DEFAULT_STATUS_PATH     "/var/run/airoha-fault-logd.status"
#define DEFAULT_CURSOR_PATH     "/var/run/airoha-fault-logd.cursor"
#define DEFAULT_LOCK_PATH       "/var/lock/airoha-fault-logd.lock"
#define DEFAULT_POLL_SEC        5
#define DEFAULT_COOLDOWN_SEC    30
#define DEFAULT_MAX_ENTRIES     100
#define DEFAULT_MAX_BYTES       262144
#define DEFAULT_MAX_DAILY       100
#define DEFAULT_THERMAL_WARN_MC 95000
#define DEFAULT_COALESCE_MS     2000

#define KMSG_RING_CAP           48
#define KMSG_SNAP_LINES         20
#define KMSG_LINE_MAX           320
#define MAX_KV_PAIRS            48

enum fault_cat {
	CAT_NONE = 0,
	CAT_XPON_MBI,
	CAT_XPON_EPON,
	CAT_XPON_TX_TIMEOUT,
	CAT_XPON_LINK_DROP,
	CAT_FE_GDM2,
	CAT_BUS_FAULT,
	CAT_NPU_CRYPTO,
	CAT_THERMAL,
	CAT_KERNEL_FAULT,
	CAT_PSTORE_CRASH,
	CAT_MANUAL,
	CAT_MAX
};

enum fault_sev {
	SEV_INFO = 0,
	SEV_WARN = 1,
	SEV_ERR  = 2,
	SEV_CRIT = 3
};

static const char *cat_name(enum fault_cat c)
{
	switch (c) {
	case CAT_XPON_MBI:        return "xpon_mbi";
	case CAT_XPON_EPON:       return "xpon_epon";
	case CAT_XPON_TX_TIMEOUT: return "xpon_tx_timeout";
	case CAT_XPON_LINK_DROP:  return "xpon_link_drop";
	case CAT_FE_GDM2:         return "fe_gdm2";
	case CAT_BUS_FAULT:       return "bus_fault";
	case CAT_NPU_CRYPTO:      return "npu_crypto";
	case CAT_THERMAL:         return "thermal";
	case CAT_KERNEL_FAULT:    return "kernel_fault";
	case CAT_PSTORE_CRASH:    return "pstore_crash";
	case CAT_MANUAL:          return "manual";
	default:                  return "unknown";
	}
}

static const char *sev_name(enum fault_sev s)
{
	switch (s) {
	case SEV_CRIT: return "crit";
	case SEV_ERR:  return "err";
	case SEV_WARN: return "warn";
	default:       return "info";
	}
}

struct kv_pair {
	char key[40];
	char val[40];
	bool is_num;
	uint64_t uval;
};

struct recovery_snap {
	bool valid;
	char sysfs_path[PATH_MAX];
	int count;
	struct kv_pair pairs[MAX_KV_PAIRS];
};

struct pon_net_snap {
	bool present;
	char operstate[32];
	uint64_t carrier_changes;
	uint64_t rx_packets;
	uint64_t tx_packets;
	uint64_t rx_errors;
	uint64_t tx_errors;
	uint64_t rx_dropped;
	uint64_t tx_dropped;
};

struct bus_snap {
	bool present;
	uint64_t fault_count;
	char last_fault_addr[32];
	char last_pratir[32];
	char cur_fault_addr[32];
	char cur_pratir[32];
};

struct thermal_snap {
	bool present;
	int peak_mc;
	char peak_zone[64];
};

struct delta_entry {
	char key[40];
	uint64_t delta;
	char note[32];
};

struct kmsg_entry {
	uint64_t seq;
	uint64_t ts_us;
	int level;
	char text[KMSG_LINE_MAX];
};

struct pending_incident {
	bool active;
	uint64_t first_mono_ms;
	enum fault_cat cat;
	enum fault_sev sev;
	char trigger[512];
	char message[KMSG_LINE_MAX];
	int ndeltas;
	struct delta_entry deltas[24];
};

struct config {
	const char *log_path;
	const char *status_path;
	const char *cursor_path;
	int poll_sec;
	int cooldown_sec;
	int max_entries;
	size_t max_bytes;
	int max_daily;
	int thermal_warn_mc;
	int coalesce_ms;
	bool quiet;
};

struct daemon_state {
	struct config cfg;
	char boot_id_full[64];
	char boot_id_short[16];
	char kernel_rel[96];
	time_t started_epoch;
	uint64_t last_kmsg_seq;
	uint64_t cursor_kmsg_seq;

	struct kmsg_entry ring[KMSG_RING_CAP];
	int ring_head;
	int ring_count;

	struct recovery_snap prev_rec;
	struct bus_snap prev_bus;
	bool thermal_latched;

	struct pending_incident pend;

	uint64_t last_write_mono_ms[CAT_MAX];
	uint32_t cat_suppressed[CAT_MAX];
	uint64_t suppressed_total;

	int writes_day_index;
	int writes_today;
	time_t last_event_epoch;
	enum fault_cat last_event_cat;
	uint64_t total_entries;
	size_t file_bytes;
};

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_snap_req = 0;
static volatile sig_atomic_t g_reload_req = 0;

static void handle_sigterm(int sig)
{
	(void)sig;
	g_stop = 1;
}

static void handle_sigusr1(int sig)
{
	(void)sig;
	g_snap_req = 1;
}

static void handle_sighup(int sig)
{
	(void)sig;
	g_reload_req = 1;
}

static uint64_t mono_ms(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t read_uptime_sec(void)
{
	FILE *fp = fopen("/proc/uptime", "r");
	double up = 0.0;

	if (!fp)
		return 0;
	if (fscanf(fp, "%lf", &up) != 1 || up < 0.0)
		up = 0.0;
	fclose(fp);
	return (uint64_t)up;
}

static uint64_t read_mem_avail_kb(void)
{
	FILE *fp = fopen("/proc/meminfo", "r");
	char line[128];
	uint64_t avail = 0, memfree = 0;

	if (!fp)
		return 0;
	while (fgets(line, sizeof(line), fp)) {
		unsigned long long v = 0;

		if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) {
			avail = (uint64_t)v;
			break;
		}
		if (sscanf(line, "MemFree: %llu kB", &v) == 1)
			memfree = (uint64_t)v;
	}
	fclose(fp);
	return avail ? avail : memfree;
}

static void read_loadavg_str(char *buf, size_t sz)
{
	FILE *fp = fopen("/proc/loadavg", "r");
	char a[24] = "", b[24] = "", c[24] = "";

	buf[0] = '\0';
	if (!fp)
		return;
	if (fscanf(fp, "%23s %23s %23s", a, b, c) == 3)
		snprintf(buf, sz, "%s %s %s", a, b, c);
	fclose(fp);
}

static bool read_file_trimmed(const char *path, char *buf, size_t sz)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n;

	if (fd < 0)
		return false;
	n = read(fd, buf, sz - 1);
	close(fd);
	if (n < 0)
		return false;
	buf[n] = '\0';
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
			 buf[n - 1] == ' ' || buf[n - 1] == '\t'))
		buf[--n] = '\0';
	return true;
}

static bool read_u64_file(const char *path, uint64_t *out)
{
	char buf[64];
	char *end = NULL;
	unsigned long long v;

	if (!read_file_trimmed(path, buf, sizeof(buf)) || buf[0] == '\0')
		return false;
	errno = 0;
	v = strtoull(buf, &end, 10);
	if (errno != 0 || end == buf || *end != '\0')
		return false;
	*out = (uint64_t)v;
	return true;
}

static int ensure_parent_dir(const char *filepath)
{
	char tmp[PATH_MAX];
	char *slash;

	snprintf(tmp, sizeof(tmp), "%s", filepath);
	slash = strrchr(tmp, '/');
	if (!slash || slash == tmp)
		return 0;
	*slash = '\0';

	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
				return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
		return -1;
	return 0;
}

static void fsync_parent_dir(const char *filepath)
{
	char dir[PATH_MAX];
	char *slash;
	int dfd;

	snprintf(dir, sizeof(dir), "%s", filepath);
	slash = strrchr(dir, '/');
	if (!slash)
		return;
	if (slash == dir)
		dir[1] = '\0';
	else
		*slash = '\0';
	dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd >= 0) {
		(void)fsync(dfd);
		close(dfd);
	}
}

static int acquire_lock(void)
{
	int fd;

	(void)ensure_parent_dir(DEFAULT_LOCK_PATH);
	fd = open(DEFAULT_LOCK_PATH, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (fd < 0)
		return -1;
	while (flock(fd, LOCK_EX) != 0) {
		if (errno != EINTR) {
			close(fd);
			return -1;
		}
	}
	return fd;
}

static void release_lock(int fd)
{
	if (fd >= 0) {
		(void)flock(fd, LOCK_UN);
		close(fd);
	}
}

static void json_write_escaped(FILE *fp, const char *s)
{
	fputc('"', fp);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			unsigned char c = *p;

			switch (c) {
			case '"':  fputs("\\\"", fp); break;
			case '\\': fputs("\\\\", fp); break;
			case '\b': fputs("\\b", fp);  break;
			case '\f': fputs("\\f", fp);  break;
			case '\n': fputs("\\n", fp);  break;
			case '\r': fputs("\\r", fp);  break;
			case '\t': fputs("\\t", fp);  break;
			default:
				if (c < 0x20 || c == 0x7f)
					fprintf(fp, "\\u%04x", c);
				else
					fputc((int)c, fp);
				break;
			}
		}
	}
	fputc('"', fp);
}

static void format_iso8601(time_t t, char *buf, size_t sz)
{
	struct tm tm_utc;

	if (!gmtime_r(&t, &tm_utc)) {
		snprintf(buf, sz, "1970-01-01T00:00:00Z");
		return;
	}
	strftime(buf, sz, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

static void init_system_identity(struct daemon_state *st)
{
	struct utsname u;
	char buf[64];

	if (read_file_trimmed("/proc/sys/kernel/random/boot_id", buf, sizeof(buf))) {
		snprintf(st->boot_id_full, sizeof(st->boot_id_full), "%s", buf);
		snprintf(st->boot_id_short, sizeof(st->boot_id_short), "%.8s", buf);
	} else {
		snprintf(st->boot_id_full, sizeof(st->boot_id_full), "unknown");
		snprintf(st->boot_id_short, sizeof(st->boot_id_short), "unknown");
	}
	if (uname(&u) == 0)
		snprintf(st->kernel_rel, sizeof(st->kernel_rel), "%s", u.release);
	else
		snprintf(st->kernel_rel, sizeof(st->kernel_rel), "unknown");
	st->started_epoch = time(NULL);
	st->writes_day_index = (int)(st->started_epoch / 86400);
}

static void load_cursor(struct daemon_state *st)
{
	FILE *fp = fopen(st->cfg.cursor_path, "r");
	char bid[64] = "";
	unsigned long long seq = 0;

	st->cursor_kmsg_seq = 0;
	if (!fp)
		return;
	if (fscanf(fp, "%63s %llu", bid, &seq) == 2 &&
	    strcmp(bid, st->boot_id_full) == 0)
		st->cursor_kmsg_seq = (uint64_t)seq;
	fclose(fp);
}

static void save_cursor(const struct daemon_state *st)
{
	char tmp[PATH_MAX];
	FILE *fp;

	(void)ensure_parent_dir(st->cfg.cursor_path);
	snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", st->cfg.cursor_path, (long)getpid());
	fp = fopen(tmp, "w");
	if (!fp)
		return;
	fprintf(fp, "%s %" PRIu64 "\n", st->boot_id_full, st->last_kmsg_seq);
	fclose(fp);
	if (rename(tmp, st->cfg.cursor_path) != 0)
		unlink(tmp);
}

static const struct kv_pair *find_kv(const struct recovery_snap *r, const char *key)
{
	if (!r || !r->valid)
		return NULL;
	for (int i = 0; i < r->count; i++) {
		if (strcmp(r->pairs[i].key, key) == 0)
			return &r->pairs[i];
	}
	return NULL;
}

static bool read_recovery_snap(struct recovery_snap *out, const char *cached_path)
{
	char buf[2048];
	char path[PATH_MAX] = "";
	bool ok = false;

	memset(out, 0, sizeof(*out));

	if (cached_path && cached_path[0] != '\0' &&
	    read_file_trimmed(cached_path, buf, sizeof(buf))) {
		snprintf(path, sizeof(path), "%s", cached_path);
		ok = true;
	} else {
		glob_t gl;

		memset(&gl, 0, sizeof(gl));
		if (glob("/sys/bus/platform/devices/*/recovery_status", 0, NULL, &gl) == 0) {
			for (size_t i = 0; i < gl.gl_pathc; i++) {
				if (read_file_trimmed(gl.gl_pathv[i], buf, sizeof(buf)) &&
				    buf[0] != '\0') {
					snprintf(path, sizeof(path), "%s", gl.gl_pathv[i]);
					ok = true;
					break;
				}
			}
			globfree(&gl);
		}
	}

	if (!ok || buf[0] == '\0')
		return false;

	snprintf(out->sysfs_path, sizeof(out->sysfs_path), "%s", path);
	char *save = NULL;
	for (char *tok = strtok_r(buf, " \t\r\n", &save);
	     tok && out->count < MAX_KV_PAIRS;
	     tok = strtok_r(NULL, " \t\r\n", &save)) {
		char *eq = strchr(tok, '=');
		struct kv_pair *kv;
		char *end = NULL;
		unsigned long long v;

		if (!eq || eq == tok)
			continue;
		*eq = '\0';
		kv = &out->pairs[out->count++];
		snprintf(kv->key, sizeof(kv->key), "%s", tok);
		snprintf(kv->val, sizeof(kv->val), "%s", eq + 1);
		if (kv->val[0] >= '0' && kv->val[0] <= '9' &&
		    !(kv->val[0] == '0' && (kv->val[1] == 'x' || kv->val[1] == 'X'))) {
			errno = 0;
			v = strtoull(kv->val, &end, 10);
			if (errno == 0 && end && *end == '\0') {
				kv->is_num = true;
				kv->uval = (uint64_t)v;
			}
		}
	}
	out->valid = (out->count > 0);
	return out->valid;
}

static void read_pon_net_snap(struct pon_net_snap *out)
{
	memset(out, 0, sizeof(*out));
	if (!read_file_trimmed("/sys/class/net/pon0/operstate",
			       out->operstate, sizeof(out->operstate)))
		return;
	out->present = true;
	(void)read_u64_file("/sys/class/net/pon0/carrier_changes", &out->carrier_changes);
	(void)read_u64_file("/sys/class/net/pon0/statistics/rx_packets", &out->rx_packets);
	(void)read_u64_file("/sys/class/net/pon0/statistics/tx_packets", &out->tx_packets);
	(void)read_u64_file("/sys/class/net/pon0/statistics/rx_errors", &out->rx_errors);
	(void)read_u64_file("/sys/class/net/pon0/statistics/tx_errors", &out->tx_errors);
	(void)read_u64_file("/sys/class/net/pon0/statistics/rx_dropped", &out->rx_dropped);
	(void)read_u64_file("/sys/class/net/pon0/statistics/tx_dropped", &out->tx_dropped);
}

static void read_bus_snap(struct bus_snap *out)
{
	FILE *fp = fopen("/sys/kernel/debug/airoha-bus-mon/pbus_fault", "r");
	char line[128];

	memset(out, 0, sizeof(*out));
	if (!fp)
		return;
	out->present = true;
	while (fgets(line, sizeof(line), fp)) {
		char *colon = strchr(line, ':');
		char *val;

		if (!colon)
			continue;
		*colon = '\0';
		val = colon + 1;
		while (*val == ' ' || *val == '\t')
			val++;
		size_t len = strlen(val);
		while (len > 0 && (val[len - 1] == '\n' || val[len - 1] == '\r' ||
				   val[len - 1] == ' '))
			val[--len] = '\0';

		if (strcmp(line, "fault_count") == 0)
			out->fault_count = strtoull(val, NULL, 0);
		else if (strcmp(line, "last_fault_addr") == 0)
			snprintf(out->last_fault_addr, sizeof(out->last_fault_addr), "%s", val);
		else if (strcmp(line, "last_pratir") == 0)
			snprintf(out->last_pratir, sizeof(out->last_pratir), "%s", val);
		else if (strcmp(line, "cur_fault_addr") == 0)
			snprintf(out->cur_fault_addr, sizeof(out->cur_fault_addr), "%s", val);
		else if (strcmp(line, "cur_pratir") == 0)
			snprintf(out->cur_pratir, sizeof(out->cur_pratir), "%s", val);
	}
	fclose(fp);
}

static void read_thermal_snap(struct thermal_snap *out)
{
	glob_t gl;

	memset(out, 0, sizeof(*out));
	out->peak_mc = INT_MIN;
	memset(&gl, 0, sizeof(gl));
	if (glob("/sys/class/thermal/thermal_zone*", 0, NULL, &gl) != 0)
		return;

	for (size_t i = 0; i < gl.gl_pathc; i++) {
		char tpath[PATH_MAX], zpath[PATH_MAX], tbuf[32], zbuf[64];
		int mc;

		snprintf(tpath, sizeof(tpath), "%s/temp", gl.gl_pathv[i]);
		if (!read_file_trimmed(tpath, tbuf, sizeof(tbuf)))
			continue;
		mc = atoi(tbuf);
		if (!out->present || mc > out->peak_mc) {
			out->present = true;
			out->peak_mc = mc;
			snprintf(zpath, sizeof(zpath), "%s/type", gl.gl_pathv[i]);
			if (!read_file_trimmed(zpath, zbuf, sizeof(zbuf))) {
				const char *base = strrchr(gl.gl_pathv[i], '/');
				snprintf(zbuf, sizeof(zbuf), "%s", base ? base + 1 : gl.gl_pathv[i]);
			}
			snprintf(out->peak_zone, sizeof(out->peak_zone), "%s", zbuf);
		}
	}
	globfree(&gl);
}

static void kmsg_ring_push(struct daemon_state *st, uint64_t seq, uint64_t ts_us,
			   int level, const char *msg)
{
	struct kmsg_entry *e = &st->ring[st->ring_head];

	e->seq = seq;
	e->ts_us = ts_us;
	e->level = level;
	snprintf(e->text, sizeof(e->text), "%s", msg);
	st->ring_head = (st->ring_head + 1) % KMSG_RING_CAP;
	if (st->ring_count < KMSG_RING_CAP)
		st->ring_count++;
	if (seq > st->last_kmsg_seq)
		st->last_kmsg_seq = seq;
}

static void unescape_kmsg(const char *src, char *dst, size_t dst_sz)
{
	size_t o = 0;

	for (size_t i = 0; src[i] != '\0' && o + 1 < dst_sz; ) {
		if (src[i] == '\\' && src[i + 1] == 'x' &&
		    isxdigit((unsigned char)src[i + 2]) &&
		    isxdigit((unsigned char)src[i + 3])) {
			char hx[3] = { src[i + 2], src[i + 3], '\0' };
			unsigned int ch = (unsigned int)strtoul(hx, NULL, 16);

			dst[o++] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : ' ';
			i += 4;
		} else {
			unsigned char c = (unsigned char)src[i++];

			if (c == '\n' || c == '\r')
				break;
			dst[o++] = (c >= 0x20 && c != 0x7f) ? (char)c : ' ';
		}
	}
	dst[o] = '\0';
}

static bool has_ci(const char *hay, const char *needle)
{
	return strcasestr(hay, needle) != NULL;
}

static bool classify_kmsg(int level, const char *msg,
			  enum fault_cat *out_cat, enum fault_sev *out_sev)
{
	/* Ignore benign informational chatter from normal boot / link-up. */
	if (has_ci(msg, "xPON MAC ready") ||
	    has_ci(msg, "airoha-pon-phy provider not loaded") ||
	    has_ci(msg, "entered promiscuous mode") ||
	    has_ci(msg, "left promiscuous mode") ||
	    has_ci(msg, "entered allmulticast mode") ||
	    has_ci(msg, "left allmulticast mode") ||
	    has_ci(msg, "configuring for ") ||
	    has_ci(msg, "Link is Up"))
		return false;

	/* Hard kernel faults (any subsystem). */
	if (has_ci(msg, "Kernel panic") ||
	    has_ci(msg, "Oops:") ||
	    has_ci(msg, "BUG:") ||
	    has_ci(msg, "Internal error:") ||
	    has_ci(msg, "Unable to handle kernel") ||
	    has_ci(msg, "soft lockup") ||
	    has_ci(msg, "hard LOCKUP") ||
	    has_ci(msg, "self-detected stall") ||
	    has_ci(msg, "blocked for more than") ||
	    has_ci(msg, "Out of memory") ||
	    has_ci(msg, "oom-killer") ||
	    has_ci(msg, "NETDEV WATCHDOG")) {
		*out_cat = CAT_KERNEL_FAULT;
		*out_sev = SEV_CRIT;
		return true;
	}

	/* FE / GDM2 / QDMA / airoha_eth anomalies. */
	if (has_ci(msg, "airoha_eth") || has_ci(msg, "1fb50000.ethernet") ||
	    has_ci(msg, "gdm2")) {
		if (has_ci(msg, "pse soft-reset") || has_ci(msg, "soft-reset") ||
		    has_ci(msg, "iq stall") || has_ci(msg, "tx timeout") ||
		    has_ci(msg, "watchdog") || level <= 3) {
			*out_cat = CAT_FE_GDM2;
			*out_sev = SEV_ERR;
			return true;
		}
		if (has_ci(msg, "mbi") || has_ci(msg, "retire") ||
		    has_ci(msg, "reset") || has_ci(msg, "fail") ||
		    has_ci(msg, "stall") || has_ci(msg, "busy")) {
			*out_cat = CAT_FE_GDM2;
			*out_sev = SEV_WARN;
			return true;
		}
	}

	/* xPON MAC / pon0 anomalies. */
	if (has_ci(msg, "airoha-xpon") || has_ci(msg, "1fb60000.ethernet") ||
	    has_ci(msg, "pon0:")) {
		if (has_ci(msg, "tx timeout")) {
			*out_cat = CAT_XPON_TX_TIMEOUT;
			*out_sev = SEV_ERR;
			return true;
		}
		if (has_ci(msg, "xg") || has_ci(msg, "mbi") ||
		    has_ci(msg, "tx_late") || has_ci(msg, "resync") ||
		    has_ci(msg, "rerange") || has_ci(msg, "re-range")) {
			*out_cat = CAT_XPON_MBI;
			*out_sev = (has_ci(msg, "re-range") || has_ci(msg, "rerange") ||
				    has_ci(msg, "failed") || level <= 3) ? SEV_ERR : SEV_WARN;
			return true;
		}
		if (has_ci(msg, "epon") || has_ci(msg, "strike") ||
		    has_ci(msg, "re-open") || has_ci(msg, "reopen") ||
		    has_ci(msg, "fifo") || has_ci(msg, "mac err") ||
		    has_ci(msg, "pon mac") || has_ci(msg, "force_reinit") ||
		    has_ci(msg, "drain") || has_ci(msg, "failed") || level <= 3) {
			*out_cat = CAT_XPON_EPON;
			*out_sev = (has_ci(msg, "re-open") || has_ci(msg, "reopen") ||
				    has_ci(msg, "fe reset") || has_ci(msg, "force_reinit") ||
				    has_ci(msg, "failed") || level <= 3) ? SEV_ERR : SEV_WARN;
			return true;
		}
	}

	/* PBUS / RBUS bus monitor faults. */
	if (has_ci(msg, "airoha-bus-mon") || has_ci(msg, "pbus") || has_ci(msg, "rbus")) {
		if (has_ci(msg, "fault") || has_ci(msg, "timeout") ||
		    has_ci(msg, "pratir") || level <= 3) {
			*out_cat = CAT_BUS_FAULT;
			*out_sev = SEV_ERR;
			return true;
		}
	}

	/* NPU / PPE / EIP-93 crypto anomalies. */
	if (has_ci(msg, "airoha-npu") || has_ci(msg, "airoha_npu") ||
	    has_ci(msg, "1fb70000.crypto") || has_ci(msg, "eip93")) {
		if (has_ci(msg, "timeout") || has_ci(msg, "hang") ||
		    has_ci(msg, "stall") || has_ci(msg, "crash") ||
		    has_ci(msg, "kat fail") || has_ci(msg, "failed") ||
		    level <= 3) {
			*out_cat = CAT_NPU_CRYPTO;
			*out_sev = SEV_ERR;
			return true;
		}
	}

	return false;
}

static void pending_append_trigger(struct pending_incident *p, const char *trig)
{
	if (!trig || trig[0] == '\0')
		return;
	if (p->trigger[0] == '\0') {
		snprintf(p->trigger, sizeof(p->trigger), "%s", trig);
		return;
	}
	if (strstr(p->trigger, trig) != NULL)
		return;
	size_t cur = strlen(p->trigger);
	if (cur + strlen(trig) + 3 < sizeof(p->trigger))
		snprintf(p->trigger + cur, sizeof(p->trigger) - cur, "; %s", trig);
}

static void pending_add_delta(struct pending_incident *p, const char *key,
			      uint64_t delta, const char *note)
{
	for (int i = 0; i < p->ndeltas; i++) {
		if (strcmp(p->deltas[i].key, key) == 0) {
			p->deltas[i].delta += delta;
			if (note && note[0])
				snprintf(p->deltas[i].note, sizeof(p->deltas[i].note), "%s", note);
			return;
		}
	}
	if (p->ndeltas >= 24)
		return;
	struct delta_entry *d = &p->deltas[p->ndeltas++];
	snprintf(d->key, sizeof(d->key), "%s", key);
	d->delta = delta;
	snprintf(d->note, sizeof(d->note), "%s", note ? note : "");
}

static void pending_raise(struct daemon_state *st, enum fault_cat cat,
			  enum fault_sev sev, const char *trig, const char *msg)
{
	struct pending_incident *p = &st->pend;

	if (!p->active) {
		memset(p, 0, sizeof(*p));
		p->active = true;
		p->first_mono_ms = mono_ms();
		p->cat = cat;
		p->sev = sev;
		if (msg && msg[0])
			snprintf(p->message, sizeof(p->message), "%s", msg);
	} else {
		if (sev > p->sev) {
			p->sev = sev;
			p->cat = cat;
		}
		if (p->message[0] == '\0' && msg && msg[0])
			snprintf(p->message, sizeof(p->message), "%s", msg);
	}
	pending_append_trigger(p, trig);
}

static void scan_existing_file_stats(const char *log_path, uint64_t *out_entries,
				     size_t *out_bytes, uint64_t *out_max_id)
{
	struct stat sb;
	FILE *fp;
	char line[8192];
	uint64_t count = 0, max_id = 0;

	if (stat(log_path, &sb) == 0 && sb.st_size > 0)
		*out_bytes = (size_t)sb.st_size;
	else
		*out_bytes = 0;

	fp = fopen(log_path, "r");
	if (!fp) {
		*out_entries = 0;
		if (out_max_id)
			*out_max_id = 0;
		return;
	}
	while (fgets(line, sizeof(line), fp)) {
		if (line[0] != '{')
			continue;
		count++;
		const char *idp = strstr(line, "\"id\":");
		if (idp) {
			unsigned long long idv = strtoull(idp + 5, NULL, 10);
			if ((uint64_t)idv > max_id)
				max_id = (uint64_t)idv;
		}
	}
	fclose(fp);
	*out_entries = count;
	if (out_max_id)
		*out_max_id = max_id;
}

static void write_status_file(struct daemon_state *st, bool running)
{
	char tmp[PATH_MAX];
	char started_iso[32], last_iso[32];
	FILE *fp;

	(void)ensure_parent_dir(st->cfg.status_path);
	snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", st->cfg.status_path, (long)getpid());
	fp = fopen(tmp, "w");
	if (!fp)
		return;

	format_iso8601(st->started_epoch, started_iso, sizeof(started_iso));
	if (st->last_event_epoch > 0)
		format_iso8601(st->last_event_epoch, last_iso, sizeof(last_iso));
	else
		last_iso[0] = '\0';

	fprintf(fp, "{");
	fprintf(fp, "\"running\":%s,", running ? "true" : "false");
	fprintf(fp, "\"pid\":%ld,", (long)getpid());
	fprintf(fp, "\"boot_id\":"); json_write_escaped(fp, st->boot_id_short);
	fprintf(fp, ",\"kernel\":"); json_write_escaped(fp, st->kernel_rel);
	fprintf(fp, ",\"started_ts\":"); json_write_escaped(fp, started_iso);
	fprintf(fp, ",\"log_path\":"); json_write_escaped(fp, st->cfg.log_path);
	fprintf(fp, ",\"entries\":%" PRIu64 ",", st->total_entries);
	fprintf(fp, "\"file_bytes\":%zu,", st->file_bytes);
	fprintf(fp, "\"max_entries\":%d,", st->cfg.max_entries);
	fprintf(fp, "\"max_bytes\":%zu,", st->cfg.max_bytes);
	fprintf(fp, "\"cooldown_sec\":%d,", st->cfg.cooldown_sec);
	fprintf(fp, "\"poll_sec\":%d,", st->cfg.poll_sec);
	fprintf(fp, "\"thermal_warn_mc\":%d,", st->cfg.thermal_warn_mc);
	fprintf(fp, "\"writes_today\":%d,", st->writes_today);
	fprintf(fp, "\"max_writes_per_day\":%d,", st->cfg.max_daily);
	fprintf(fp, "\"suppressed_total\":%" PRIu64 ",", st->suppressed_total);
	fprintf(fp, "\"last_event_epoch\":%lld,", (long long)st->last_event_epoch);
	fprintf(fp, "\"last_event_ts\":");
	if (last_iso[0])
		json_write_escaped(fp, last_iso);
	else
		fputs("null", fp);
	fprintf(fp, ",\"last_event_category\":");
	if (st->last_event_cat != CAT_NONE)
		json_write_escaped(fp, cat_name(st->last_event_cat));
	else
		fputs("null", fp);
	fprintf(fp, "}\n");
	fclose(fp);

	if (rename(tmp, st->cfg.status_path) != 0)
		unlink(tmp);
}

static char *build_incident_json(struct daemon_state *st, uint64_t id,
				 enum fault_cat cat, enum fault_sev sev,
				 const char *trigger, const char *message,
				 const struct delta_entry *deltas, int ndeltas,
				 uint32_t suppressed_since_last,
				 const char *extra_lines[], int n_extra_lines)
{
	struct recovery_snap rec;
	struct pon_net_snap pon;
	struct bus_snap bus;
	struct thermal_snap th;
	char iso[32], loadavg[80];
	time_t now = time(NULL);
	uint64_t up = read_uptime_sec();
	uint64_t mem_kb = read_mem_avail_kb();
	char *mem = NULL;
	size_t mem_sz = 0;
	FILE *fp;

	(void)read_recovery_snap(&rec, st->prev_rec.sysfs_path);
	read_pon_net_snap(&pon);
	read_bus_snap(&bus);
	read_thermal_snap(&th);
	read_loadavg_str(loadavg, sizeof(loadavg));
	format_iso8601(now, iso, sizeof(iso));

	fp = open_memstream(&mem, &mem_sz);
	if (!fp)
		return NULL;

	fprintf(fp, "{\"id\":%" PRIu64 ",", id);
	fprintf(fp, "\"ts\":"); json_write_escaped(fp, iso);
	fprintf(fp, ",\"epoch\":%lld,", (long long)now);
	fprintf(fp, "\"uptime_s\":%" PRIu64 ",", up);
	fprintf(fp, "\"boot_id\":"); json_write_escaped(fp, st->boot_id_short);
	fprintf(fp, ",\"kernel\":"); json_write_escaped(fp, st->kernel_rel);
	fprintf(fp, ",\"severity\":"); json_write_escaped(fp, sev_name(sev));
	fprintf(fp, ",\"category\":"); json_write_escaped(fp, cat_name(cat));
	fprintf(fp, ",\"trigger\":"); json_write_escaped(fp, trigger ? trigger : "");
	fprintf(fp, ",\"message\":"); json_write_escaped(fp, message ? message : "");
	if (suppressed_since_last > 0)
		fprintf(fp, ",\"suppressed\":%" PRIu32, suppressed_since_last);

	/* Deltas */
	fprintf(fp, ",\"deltas\":{");
	for (int i = 0; i < ndeltas; i++) {
		if (i > 0)
			fputc(',', fp);
		json_write_escaped(fp, deltas[i].key);
		fputc(':', fp);
		if (deltas[i].note[0] != '\0')
			json_write_escaped(fp, deltas[i].note);
		else
			fprintf(fp, "%" PRIu64, deltas[i].delta);
	}
	fputc('}', fp);

	/* PON summary */
	fprintf(fp, ",\"pon\":{");
	const struct kv_pair *kv;
	int first = 1;
	if (rec.valid) {
		const char *pon_keys[] = { "mode", "line_state", "ploam_state", "tx_disable", "parked" };
		for (size_t i = 0; i < sizeof(pon_keys) / sizeof(pon_keys[0]); i++) {
			kv = find_kv(&rec, pon_keys[i]);
			if (!kv)
				continue;
			if (!first) fputc(',', fp);
			first = 0;
			json_write_escaped(fp, kv->key);
			fputc(':', fp);
			if (kv->is_num)
				fprintf(fp, "%" PRIu64, kv->uval);
			else
				json_write_escaped(fp, kv->val);
		}
	}
	if (pon.present) {
		if (!first) fputc(',', fp);
		fprintf(fp, "\"operstate\":"); json_write_escaped(fp, pon.operstate);
		fprintf(fp, ",\"carrier_changes\":%" PRIu64, pon.carrier_changes);
		fprintf(fp, ",\"rx_packets\":%" PRIu64 ",\"tx_packets\":%" PRIu64,
			pon.rx_packets, pon.tx_packets);
		fprintf(fp, ",\"rx_errors\":%" PRIu64 ",\"tx_errors\":%" PRIu64,
			pon.rx_errors, pon.tx_errors);
		fprintf(fp, ",\"rx_dropped\":%" PRIu64 ",\"tx_dropped\":%" PRIu64,
			pon.rx_dropped, pon.tx_dropped);
	}
	fputc('}', fp);

	/* Full recovery_status map */
	fprintf(fp, ",\"recovery\":{");
	if (rec.valid) {
		for (int i = 0; i < rec.count; i++) {
			if (i > 0)
				fputc(',', fp);
			json_write_escaped(fp, rec.pairs[i].key);
			fputc(':', fp);
			if (rec.pairs[i].is_num)
				fprintf(fp, "%" PRIu64, rec.pairs[i].uval);
			else
				json_write_escaped(fp, rec.pairs[i].val);
		}
	}
	fputc('}', fp);

	/* Bus monitor */
	fprintf(fp, ",\"bus\":{");
	if (bus.present) {
		fprintf(fp, "\"fault_count\":%" PRIu64, bus.fault_count);
		if (bus.last_fault_addr[0]) {
			fprintf(fp, ",\"last_fault_addr\":");
			json_write_escaped(fp, bus.last_fault_addr);
		}
		if (bus.last_pratir[0]) {
			fprintf(fp, ",\"last_pratir\":");
			json_write_escaped(fp, bus.last_pratir);
		}
	}
	fputc('}', fp);

	/* Thermal / memory / load */
	if (th.present) {
		fprintf(fp, ",\"peak_temp_c\":%.1f,\"peak_zone\":", (double)th.peak_mc / 1000.0);
		json_write_escaped(fp, th.peak_zone);
	}
	fprintf(fp, ",\"mem_avail_kb\":%" PRIu64, mem_kb);
	if (loadavg[0]) {
		fprintf(fp, ",\"loadavg\":");
		json_write_escaped(fp, loadavg);
	}

	/* Kernel ring snippet or pstore lines */
	fprintf(fp, ",\"kmsg\":[");
	if (st->ring_count > 0 && !(extra_lines && n_extra_lines > 0)) {
		int take = st->ring_count < KMSG_SNAP_LINES ? st->ring_count : KMSG_SNAP_LINES;
		int start = (st->ring_head - take + KMSG_RING_CAP) % KMSG_RING_CAP;

		for (int i = 0; i < take; i++) {
			const struct kmsg_entry *e = &st->ring[(start + i) % KMSG_RING_CAP];
			char fmt[KMSG_LINE_MAX + 64];

			if (i > 0)
				fputc(',', fp);
			snprintf(fmt, sizeof(fmt), "[%" PRIu64 ".%06" PRIu64 "] <%d> %s",
				 (uint64_t)(e->ts_us / UINT64_C(1000000)),
				 (uint64_t)(e->ts_us % UINT64_C(1000000)),
				 e->level, e->text);
			json_write_escaped(fp, fmt);
		}
	} else if (extra_lines && n_extra_lines > 0) {
		for (int i = 0; i < n_extra_lines; i++) {
			if (i > 0)
				fputc(',', fp);
			json_write_escaped(fp, extra_lines[i]);
		}
	}
	fputs("]}", fp);
	fclose(fp);
	return mem;
}

static int append_record_to_flash(struct daemon_state *st,
				  enum fault_cat cat, enum fault_sev sev,
				  const char *trigger, const char *message,
				  const struct delta_entry *deltas, int ndeltas,
				  uint32_t suppressed_since_last,
				  const char *extra_lines[], int n_extra_lines,
				  char **out_json_line)
{
	int lock_fd = acquire_lock();
	char **lines = NULL;
	size_t cap = 0, cnt = 0, total_bytes = 0;
	uint64_t max_id = 0;
	FILE *fp = NULL;
	char *new_json = NULL;
	char tmp_path[PATH_MAX];
	int ret = -1;

	if (ensure_parent_dir(st->cfg.log_path) != 0)
		goto out_unlock;

	fp = fopen(st->cfg.log_path, "r");
	if (fp) {
		char *lbuf = NULL;
		size_t lcap = 0;
		ssize_t llen;

		while ((llen = getline(&lbuf, &lcap, fp)) > 0) {
			while (llen > 0 && (lbuf[llen - 1] == '\n' || lbuf[llen - 1] == '\r'))
				lbuf[--llen] = '\0';
			if (llen == 0 || lbuf[0] != '{')
				continue;
			if (cnt == cap) {
				size_t ncap = cap ? cap * 2 : 64;
				char **nl = realloc(lines, ncap * sizeof(*nl));
				if (!nl) {
					free(lbuf);
					fclose(fp);
					goto out_free;
				}
				lines = nl;
				cap = ncap;
			}
			lines[cnt] = strdup(lbuf);
			if (!lines[cnt]) {
				free(lbuf);
				fclose(fp);
				goto out_free;
			}
			const char *idp = strstr(lines[cnt], "\"id\":");
			if (idp) {
				unsigned long long idv = strtoull(idp + 5, NULL, 10);
				if ((uint64_t)idv > max_id)
					max_id = (uint64_t)idv;
			}
			total_bytes += (size_t)llen + 1;
			cnt++;
		}
		free(lbuf);
		fclose(fp);
		fp = NULL;
	}

	new_json = build_incident_json(st, max_id + 1, cat, sev, trigger, message,
				       deltas, ndeltas, suppressed_since_last,
				       extra_lines, n_extra_lines);
	if (!new_json)
		goto out_free;

	if (cnt == cap) {
		size_t ncap = cap ? cap * 2 : 64;
		char **nl = realloc(lines, ncap * sizeof(*nl));
		if (!nl)
			goto out_free;
		lines = nl;
		cap = ncap;
	}
	lines[cnt++] = new_json;
	total_bytes += strlen(new_json) + 1;

	/* Trim oldest entries to stay within both entry count and flash byte cap. */
	size_t start_idx = 0;
	while (cnt - start_idx > 1 &&
	       ((int)(cnt - start_idx) > st->cfg.max_entries ||
		total_bytes > st->cfg.max_bytes)) {
		total_bytes -= strlen(lines[start_idx]) + 1;
		start_idx++;
	}

	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld",
		 st->cfg.log_path, (long)getpid());
	int tfd = open(tmp_path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0640);
	if (tfd < 0)
		goto out_free;
	fp = fdopen(tfd, "w");
	if (!fp) {
		close(tfd);
		unlink(tmp_path);
		goto out_free;
	}

	size_t written_bytes = 0;
	for (size_t i = start_idx; i < cnt; i++) {
		size_t l = strlen(lines[i]);
		if (fwrite(lines[i], 1, l, fp) != l || fputc('\n', fp) == EOF) {
			fclose(fp);
			unlink(tmp_path);
			goto out_free;
		}
		written_bytes += l + 1;
	}
	if (fflush(fp) != 0 || fsync(fileno(fp)) != 0) {
		fclose(fp);
		unlink(tmp_path);
		goto out_free;
	}
	fclose(fp);
	fp = NULL;

	if (rename(tmp_path, st->cfg.log_path) != 0) {
		unlink(tmp_path);
		goto out_free;
	}
	fsync_parent_dir(st->cfg.log_path);

	st->total_entries = (uint64_t)(cnt - start_idx);
	st->file_bytes = written_bytes;
	st->last_event_epoch = time(NULL);
	st->last_event_cat = cat;
	if (out_json_line)
		*out_json_line = strdup(new_json);
	ret = 0;

out_free:
	for (size_t i = 0; i < cnt; i++)
		free(lines[i]);
	free(lines);
out_unlock:
	release_lock(lock_fd);
	return ret;
}

static void flush_pending_incident(struct daemon_state *st, bool force_write)
{
	struct pending_incident *p = &st->pend;
	uint64_t now_ms;
	int cur_day;

	if (!p->active)
		return;

	now_ms = mono_ms();
	cur_day = (int)(time(NULL) / 86400);
	if (cur_day != st->writes_day_index) {
		st->writes_day_index = cur_day;
		st->writes_today = 0;
	}

	bool bypass = force_write || (p->cat == CAT_MANUAL) || (p->cat == CAT_PSTORE_CRASH);
	if (!bypass) {
		uint64_t last_ms = st->last_write_mono_ms[p->cat];
		if (last_ms != 0 &&
		    now_ms >= last_ms &&
		    (now_ms - last_ms) < (uint64_t)st->cfg.cooldown_sec * 1000ULL) {
			st->cat_suppressed[p->cat]++;
			st->suppressed_total++;
			p->active = false;
			write_status_file(st, true);
			return;
		}
		if (st->writes_today >= st->cfg.max_daily) {
			st->cat_suppressed[p->cat]++;
			st->suppressed_total++;
			p->active = false;
			write_status_file(st, true);
			return;
		}
	}

	uint32_t sup = st->cat_suppressed[p->cat];
	if (append_record_to_flash(st, p->cat, p->sev, p->trigger, p->message,
				   p->deltas, p->ndeltas, sup, NULL, 0, NULL) == 0) {
		st->cat_suppressed[p->cat] = 0;
		st->last_write_mono_ms[p->cat] = now_ms;
		if (p->cat != CAT_MANUAL && p->cat != CAT_PSTORE_CRASH)
			st->writes_today++;
		save_cursor(st);
		if (!st->cfg.quiet) {
			fprintf(stderr, "airoha-fault-logd: persisted [%s/%s] %s\n",
				sev_name(p->sev), cat_name(p->cat), p->trigger);
		}
	}

	p->active = false;
	write_status_file(st, true);
}

static void drain_kmsg(struct daemon_state *st, int kfd, bool initial_replay)
{
	char raw[1024];

	for (;;) {
		ssize_t n = read(kfd, raw, sizeof(raw) - 1);
		if (n < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			if (errno == EPIPE)
				continue; /* ring wrapped; kernel advances to oldest */
			break;
		}
		if (n == 0)
			break;
		raw[n] = '\0';

		char *semi = strchr(raw, ';');
		if (!semi)
			continue;
		*semi = '\0';

		unsigned int prio = 6;
		unsigned long long seq = 0, ts_us = 0;
		if (sscanf(raw, "%u,%llu,%llu", &prio, &seq, &ts_us) < 3)
			continue;

		char clean[KMSG_LINE_MAX];
		unescape_kmsg(semi + 1, clean, sizeof(clean));
		if (clean[0] == '\0')
			continue;

		int level = (int)(prio & 7U);
		kmsg_ring_push(st, (uint64_t)seq, (uint64_t)ts_us, level, clean);

		/* Skip already-processed boot lines if daemon restarted in same boot. */
		if (initial_replay && st->cursor_kmsg_seq > 0 && (uint64_t)seq <= st->cursor_kmsg_seq)
			continue;

		enum fault_cat cat = CAT_NONE;
		enum fault_sev sev = SEV_INFO;
		if (classify_kmsg(level, clean, &cat, &sev)) {
			char trig[96];
			snprintf(trig, sizeof(trig), "kmsg:%s", cat_name(cat));
			pending_raise(st, cat, sev, trig, clean);
		}
	}
}

static void poll_sysfs_anomalies(struct daemon_state *st, bool baseline_only)
{
	struct recovery_snap rec;
	struct bus_snap bus;
	struct thermal_snap th;

	/* 1. xPON / FE / GDM2 recovery_status counter deltas */
	if (read_recovery_snap(&rec, st->prev_rec.sysfs_path)) {
		if (!baseline_only && st->prev_rec.valid) {
			static const struct {
				const char *key;
				enum fault_cat cat;
				enum fault_sev sev;
			} watched[] = {
				{ "epon_reopens",    CAT_XPON_EPON,       SEV_ERR  },
				{ "epon_strikes",    CAT_XPON_EPON,       SEV_WARN },
				{ "epon_fe_resets",  CAT_XPON_EPON,       SEV_ERR  },
				{ "epon_mac_errs",   CAT_XPON_EPON,       SEV_WARN },
				{ "epon_fifo_ovrn",  CAT_XPON_EPON,       SEV_WARN },
				{ "epon_mac_resets", CAT_XPON_EPON,       SEV_ERR  },
				{ "xg_mbi_overruns", CAT_XPON_MBI,        SEV_WARN },
				{ "xg_mbi_resets",   CAT_XPON_MBI,        SEV_ERR  },
				{ "xg_mbi_reranges", CAT_XPON_MBI,        SEV_ERR  },
				{ "xg_tx_resyncs",   CAT_XPON_MBI,        SEV_WARN },
				{ "xg_mac_errs",     CAT_XPON_MBI,        SEV_WARN },
				{ "tx_timeouts",     CAT_XPON_TX_TIMEOUT, SEV_ERR  },
				{ "gdm2_mbi_terms",  CAT_FE_GDM2,         SEV_WARN },
				{ "gdm2_retires",    CAT_FE_GDM2,         SEV_WARN },
				{ "gdm2_iq_stalls",  CAT_FE_GDM2,         SEV_ERR  },
				{ "gdm2_pse_resets", CAT_FE_GDM2,         SEV_CRIT }
			};

			for (size_t i = 0; i < sizeof(watched) / sizeof(watched[0]); i++) {
				const struct kv_pair *cur = find_kv(&rec, watched[i].key);
				const struct kv_pair *prv = find_kv(&st->prev_rec, watched[i].key);
				if (!cur || !prv || !cur->is_num || !prv->is_num)
					continue;
				if (cur->uval > prv->uval) {
					uint64_t d = cur->uval - prv->uval;
					char trig[96];
					snprintf(trig, sizeof(trig), "%s +%" PRIu64, watched[i].key, d);
					pending_raise(st, watched[i].cat, watched[i].sev, trig, NULL);
					pending_add_delta(&st->pend, watched[i].key, d, NULL);
				}
			}

			/* Check latched fault masks changing to a new non-zero mask */
			static const struct {
				const char *key;
				enum fault_cat cat;
			} masks[] = {
				{ "epon_int2_latched", CAT_XPON_EPON },
				{ "xg_fifo_latched",   CAT_XPON_MBI  }
			};
			for (size_t i = 0; i < sizeof(masks) / sizeof(masks[0]); i++) {
				const struct kv_pair *cur = find_kv(&rec, masks[i].key);
				const struct kv_pair *prv = find_kv(&st->prev_rec, masks[i].key);
				if (!cur || !prv)
					continue;
				if (strcmp(cur->val, prv->val) != 0 &&
				    strcmp(cur->val, "0x00000000") != 0 &&
				    strcmp(cur->val, "0") != 0) {
					char trig[96];
					snprintf(trig, sizeof(trig), "%s=%s", masks[i].key, cur->val);
					pending_raise(st, masks[i].cat, SEV_WARN, trig, NULL);
					pending_add_delta(&st->pend, masks[i].key, 0, cur->val);
				}
			}

			/* Detect unexpected drop of an active PON link (online -> down/ranging) */
			const struct kv_pair *pm = find_kv(&st->prev_rec, "mode");
			const struct kv_pair *cm = find_kv(&rec, "mode");
			const struct kv_pair *pt = find_kv(&st->prev_rec, "tx_disable");
			const struct kv_pair *ct = find_kv(&rec, "tx_disable");
			const struct kv_pair *pl = find_kv(&st->prev_rec, "line_state");
			const struct kv_pair *cl = find_kv(&rec, "line_state");
			if (pm && cm && pt && ct && pl && cl &&
			    pm->uval != 0 && cm->uval == pm->uval &&
			    pt->uval == 0 && ct->uval == 0 &&
			    pl->uval == 2 && cl->uval < 2) {
				char trig[96], msg[128];
				snprintf(trig, sizeof(trig), "line_state %" PRIu64 "->%" PRIu64,
					 pl->uval, cl->uval);
				snprintf(msg, sizeof(msg),
					 "Active PON link dropped (mode=%" PRIu64 ", line_state %" PRIu64 "->%" PRIu64 ")",
					 cm->uval, pl->uval, cl->uval);
				pending_raise(st, CAT_XPON_LINK_DROP, SEV_ERR, trig, msg);
				pending_add_delta(&st->pend, "line_state_drop", 1, NULL);
			}
		}
		st->prev_rec = rec;
	}

	/* 2. PBUS / RBUS bus monitor faults */
	read_bus_snap(&bus);
	if (bus.present) {
		if (!baseline_only && st->prev_bus.present &&
		    bus.fault_count > st->prev_bus.fault_count) {
			uint64_t d = bus.fault_count - st->prev_bus.fault_count;
			char trig[96], msg[160];
			snprintf(trig, sizeof(trig), "pbus_fault +%" PRIu64, d);
			snprintf(msg, sizeof(msg),
				 "PBUS/RBUS bus fault count +%" PRIu64 " (addr=%s pratir=%s)",
				 d, bus.last_fault_addr, bus.last_pratir);
			pending_raise(st, CAT_BUS_FAULT, SEV_ERR, trig, msg);
			pending_add_delta(&st->pend, "pbus_faults", d, NULL);
		}
		st->prev_bus = bus;
	}

	/* 3. Thermal trip guard (with 5 C hysteresis) */
	if (st->cfg.thermal_warn_mc > 0) {
		read_thermal_snap(&th);
		if (th.present) {
			if (!st->thermal_latched && th.peak_mc >= st->cfg.thermal_warn_mc) {
				st->thermal_latched = true;
				if (!baseline_only) {
					char trig[96], msg[160];
					enum fault_sev sev = (th.peak_mc >= 100000) ? SEV_CRIT : SEV_WARN;
					snprintf(trig, sizeof(trig), "thermal %s %.1fC",
						 th.peak_zone, (double)th.peak_mc / 1000.0);
					snprintf(msg, sizeof(msg),
						 "Thermal threshold exceeded on %s: %.1f C (limit %.1f C)",
						 th.peak_zone,
						 (double)th.peak_mc / 1000.0,
						 (double)st->cfg.thermal_warn_mc / 1000.0);
					pending_raise(st, CAT_THERMAL, sev, trig, msg);
				}
			} else if (st->thermal_latched &&
				   th.peak_mc < st->cfg.thermal_warn_mc - 5000) {
				st->thermal_latched = false;
			}
		}
	}
}

static bool log_contains_substring(const char *log_path, const char *needle)
{
	FILE *fp = fopen(log_path, "r");
	char buf[4096];
	bool found = false;

	if (!fp)
		return false;
	while (fgets(buf, sizeof(buf), fp)) {
		if (strstr(buf, needle)) {
			found = true;
			break;
		}
	}
	fclose(fp);
	return found;
}

static void harvest_pstore(struct daemon_state *st)
{
	DIR *dir = opendir("/sys/fs/pstore");
	struct dirent *de;

	if (!dir)
		return;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		if (strncmp(de->d_name, "dmesg-", 6) != 0 &&
		    strncmp(de->d_name, "console-", 8) != 0)
			continue;

		char marker[300];
		snprintf(marker, sizeof(marker), "pstore:%s", de->d_name);
		if (log_contains_substring(st->cfg.log_path, marker))
			continue;

		char full[PATH_MAX];
		snprintf(full, sizeof(full), "/sys/fs/pstore/%s", de->d_name);
		FILE *fp = fopen(full, "r");
		if (!fp)
			continue;

		char ring[20][KMSG_LINE_MAX];
		int head = 0, cnt = 0;
		char line[512];
		while (fgets(line, sizeof(line), fp)) {
			unescape_kmsg(line, ring[head], KMSG_LINE_MAX);
			if (ring[head][0] == '\0')
				continue;
			head = (head + 1) % 20;
			if (cnt < 20)
				cnt++;
		}
		fclose(fp);

		if (cnt > 0) {
			const char *ordered[20];
			int start = (head - cnt + 20) % 20;
			for (int i = 0; i < cnt; i++)
				ordered[i] = ring[(start + i) % 20];
			char msg[200];
			snprintf(msg, sizeof(msg), "Harvested crash dump from /sys/fs/pstore/%.120s", de->d_name);
			(void)append_record_to_flash(st, CAT_PSTORE_CRASH, SEV_CRIT,
						     marker, msg, NULL, 0, 0,
						     ordered, cnt, NULL);
		}
	}
	closedir(dir);
}

static void notify_daemon_sighup(const char *status_path)
{
	char buf[1024];
	const char *p;
	long pid;

	if (!read_file_trimmed(status_path, buf, sizeof(buf)))
		return;
	if (!strstr(buf, "\"running\":true"))
		return;
	p = strstr(buf, "\"pid\":");
	if (!p)
		return;
	pid = strtol(p + 6, NULL, 10);
	if (pid > 1 && pid != (long)getpid())
		(void)kill((pid_t)pid, SIGHUP);
}

static int cmd_snapshot(struct daemon_state *st, const char *note)
{
	int kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (kfd >= 0) {
		/* Fill in-RAM kmsg ring with recent boot lines for context. */
		char raw[1024];
		for (;;) {
			ssize_t n = read(kfd, raw, sizeof(raw) - 1);
			if (n <= 0) {
				if (n < 0 && errno == EPIPE)
					continue;
				break;
			}
			raw[n] = '\0';
			char *semi = strchr(raw, ';');
			if (!semi)
				continue;
			*semi = '\0';
			unsigned int prio = 6;
			unsigned long long seq = 0, ts_us = 0;
			if (sscanf(raw, "%u,%llu,%llu", &prio, &seq, &ts_us) < 3)
				continue;
			char clean[KMSG_LINE_MAX];
			unescape_kmsg(semi + 1, clean, sizeof(clean));
			if (clean[0])
				kmsg_ring_push(st, (uint64_t)seq, (uint64_t)ts_us,
					       (int)(prio & 7U), clean);
		}
		close(kfd);
	}

	const char *msg = (note && note[0]) ? note : "Manual diagnostic snapshot";
	char *json_line = NULL;
	if (append_record_to_flash(st, CAT_MANUAL, SEV_INFO, "manual_snapshot",
				   msg, NULL, 0, 0, NULL, 0, &json_line) != 0) {
		fprintf(stderr, "airoha-fault-logd: failed to persist snapshot to %s: %s\n",
			st->cfg.log_path, strerror(errno));
		return 1;
	}
	if (json_line) {
		puts(json_line);
		free(json_line);
	}
	notify_daemon_sighup(st->cfg.status_path);
	return 0;
}

static int cmd_clear(struct daemon_state *st)
{
	int lock_fd = acquire_lock();
	char tmp_path[PATH_MAX];
	int ret = 1;

	if (ensure_parent_dir(st->cfg.log_path) == 0) {
		snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld",
			 st->cfg.log_path, (long)getpid());
		int tfd = open(tmp_path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0640);
		if (tfd >= 0) {
			(void)fsync(tfd);
			close(tfd);
			if (rename(tmp_path, st->cfg.log_path) == 0) {
				fsync_parent_dir(st->cfg.log_path);
				ret = 0;
			} else {
				unlink(tmp_path);
			}
		}
	}
	release_lock(lock_fd);
	if (ret == 0)
		notify_daemon_sighup(st->cfg.status_path);
	return ret;
}

static int cmd_dump(struct daemon_state *st)
{
	FILE *fp = fopen(st->cfg.log_path, "r");
	char buf[4096];

	if (!fp)
		return 0;
	while (fgets(buf, sizeof(buf), fp))
		fputs(buf, stdout);
	fclose(fp);
	return 0;
}

static int run_daemon(struct daemon_state *st)
{
	struct sigaction sa;
	int kfd;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_sigterm;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sa.sa_handler = handle_sigusr1;
	sigaction(SIGUSR1, &sa, NULL);
	sa.sa_handler = handle_sighup;
	sigaction(SIGHUP, &sa, NULL);

	load_cursor(st);
	scan_existing_file_stats(st->cfg.log_path, &st->total_entries,
				 &st->file_bytes, NULL);
	harvest_pstore(st);
	poll_sysfs_anomalies(st, true);

	kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (kfd >= 0) {
		drain_kmsg(st, kfd, true);
		save_cursor(st);
	}
	write_status_file(st, true);

	uint64_t last_poll_ms = mono_ms();

	while (!g_stop) {
		int timeout_ms = st->cfg.poll_sec * 1000;
		uint64_t now = mono_ms();

		if (st->pend.active) {
			uint64_t elapsed = (now >= st->pend.first_mono_ms)
				? (now - st->pend.first_mono_ms) : 0;
			if (elapsed >= (uint64_t)st->cfg.coalesce_ms) {
				flush_pending_incident(st, false);
				continue;
			}
			int rem = (int)((uint64_t)st->cfg.coalesce_ms - elapsed);
			if (rem < timeout_ms)
				timeout_ms = rem;
		} else {
			uint64_t since_poll = (now >= last_poll_ms) ? (now - last_poll_ms) : 0;
			uint64_t poll_ms = (uint64_t)st->cfg.poll_sec * 1000ULL;
			if (since_poll < poll_ms) {
				int rem = (int)(poll_ms - since_poll);
				if (rem < timeout_ms)
					timeout_ms = rem;
			} else {
				timeout_ms = 50;
			}
		}

		if (kfd >= 0) {
			struct pollfd pfd = { .fd = kfd, .events = POLLIN };
			int prc = poll(&pfd, 1, timeout_ms);
			if (prc > 0 && (pfd.revents & POLLIN))
				drain_kmsg(st, kfd, false);
		} else {
			struct timespec ts = {
				.tv_sec = timeout_ms / 1000,
				.tv_nsec = (timeout_ms % 1000) * 1000000L
			};
			nanosleep(&ts, NULL);
		}

		if (g_snap_req) {
			g_snap_req = 0;
			(void)append_record_to_flash(st, CAT_MANUAL, SEV_INFO,
						     "sigusr1_snapshot",
						     "On-demand snapshot (SIGUSR1)",
						     NULL, 0, 0, NULL, 0, NULL);
			write_status_file(st, true);
		}

		if (g_reload_req) {
			g_reload_req = 0;
			scan_existing_file_stats(st->cfg.log_path, &st->total_entries,
						 &st->file_bytes, NULL);
			write_status_file(st, true);
		}

		now = mono_ms();
		if (now >= last_poll_ms &&
		    (now - last_poll_ms) >= (uint64_t)st->cfg.poll_sec * 1000ULL) {
			last_poll_ms = now;
			poll_sysfs_anomalies(st, false);
		}

		if (st->pend.active &&
		    now >= st->pend.first_mono_ms &&
		    (now - st->pend.first_mono_ms) >= (uint64_t)st->cfg.coalesce_ms) {
			flush_pending_incident(st, false);
		}
	}

	if (st->pend.active)
		flush_pending_incident(st, true);
	if (kfd >= 0) {
		save_cursor(st);
		close(kfd);
	}
	write_status_file(st, false);
	return 0;
}

static int clamp_int(int v, int lo, int hi)
{
	if (v < lo) return lo;
	if (v > hi) return hi;
	return v;
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [-d | -s [note] | -p | -c] [options]\n"
		"  -d               Run persistent anomaly blackbox daemon\n"
		"  -s [note]        Capture one manual snapshot to flash now\n"
		"  -p               Dump stored JSONL entries to stdout\n"
		"  -c               Clear stored JSONL history atomically\n"
		"  -f <path>        Flash log path (default %s)\n"
		"  -r <path>        Runtime status path (default %s)\n"
		"  -i <sec>         Sysfs poll interval (2..60, default %d)\n"
		"  -C <sec>         Per-category cooldown (5..3600, default %d)\n"
		"  -N <entries>     Max ring entries (10..500, default %d)\n"
		"  -B <bytes>       Max flash bytes (16384..1048576, default %d)\n"
		"  -D <writes>      Max auto flash writes/day (5..1000, default %d)\n"
		"  -T <mc>          Thermal warn threshold mC (0=off, default %d)\n"
		"  -W <ms>          Burst coalescing window ms (0..10000, default %d)\n"
		"  -q               Quiet stderr output\n",
		prog, DEFAULT_LOG_PATH, DEFAULT_STATUS_PATH,
		DEFAULT_POLL_SEC, DEFAULT_COOLDOWN_SEC, DEFAULT_MAX_ENTRIES,
		DEFAULT_MAX_BYTES, DEFAULT_MAX_DAILY, DEFAULT_THERMAL_WARN_MC,
		DEFAULT_COALESCE_MS);
}

int main(int argc, char **argv)
{
	struct daemon_state st;
	int mode = 0; /* 1=daemon, 2=snapshot, 3=dump, 4=clear */
	const char *snap_note = NULL;
	int opt;

	memset(&st, 0, sizeof(st));
	st.cfg.log_path = DEFAULT_LOG_PATH;
	st.cfg.status_path = DEFAULT_STATUS_PATH;
	st.cfg.cursor_path = DEFAULT_CURSOR_PATH;
	st.cfg.poll_sec = DEFAULT_POLL_SEC;
	st.cfg.cooldown_sec = DEFAULT_COOLDOWN_SEC;
	st.cfg.max_entries = DEFAULT_MAX_ENTRIES;
	st.cfg.max_bytes = DEFAULT_MAX_BYTES;
	st.cfg.max_daily = DEFAULT_MAX_DAILY;
	st.cfg.thermal_warn_mc = DEFAULT_THERMAL_WARN_MC;
	st.cfg.coalesce_ms = DEFAULT_COALESCE_MS;

	while ((opt = getopt(argc, argv, "ds::pcf:r:i:C:N:B:D:T:W:qh")) != -1) {
		switch (opt) {
		case 'd': mode = 1; break;
		case 's': mode = 2; snap_note = optarg; break;
		case 'p': mode = 3; break;
		case 'c': mode = 4; break;
		case 'f': st.cfg.log_path = optarg; break;
		case 'r': st.cfg.status_path = optarg; break;
		case 'i': st.cfg.poll_sec = clamp_int(atoi(optarg), 2, 60); break;
		case 'C': st.cfg.cooldown_sec = clamp_int(atoi(optarg), 5, 3600); break;
		case 'N': st.cfg.max_entries = clamp_int(atoi(optarg), 10, 500); break;
		case 'B': st.cfg.max_bytes = (size_t)clamp_int(atoi(optarg), 16384, 1048576); break;
		case 'D': st.cfg.max_daily = clamp_int(atoi(optarg), 5, 1000); break;
		case 'T': st.cfg.thermal_warn_mc = (atoi(optarg) <= 0) ? 0 : clamp_int(atoi(optarg), 60000, 125000); break;
		case 'W': st.cfg.coalesce_ms = clamp_int(atoi(optarg), 0, 10000); break;
		case 'q': st.cfg.quiet = true; break;
		default:
			usage(argv[0]);
			return 2;
		}
	}

	if (mode == 2 && !snap_note && optind < argc)
		snap_note = argv[optind];
	if (mode == 0)
		mode = 1;

	init_system_identity(&st);

	switch (mode) {
	case 1: return run_daemon(&st);
	case 2: return cmd_snapshot(&st, snap_note);
	case 3: return cmd_dump(&st);
	case 4: return cmd_clear(&st);
	default:
		usage(argv[0]);
		return 2;
	}
}
