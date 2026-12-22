// SPDX-License-Identifier: GPL-2.0-only
/*
 * airoha-oamd - clean-room 10G-EPON IEEE 802.3av MPCP and CTC OAM daemon.
 *
 * The daemon owns the IEEE 802.3 slow-protocol channels (0x8808 MPCP and
 * 0x8809 OAM) on the xPON netdev and uses Generic Netlink for line-state
 * notifications, authentication credentials and post-authentication service
 * provisioning.  MPCP registration, OAM discovery, CTC LOID authentication,
 * event notification, remote loopback and keep-alive state machines are real
 * wire-protocol implementations; no hardware register is touched directly.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#endif

#include "airoha_nl.h"
#include "airoha_netlink_uapi.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <linux/filter.h>
#include <linux/netlink.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MPCP_OP_GATE 0x0002U
#define MPCP_OP_REPORT 0x0003U
#define MPCP_OP_REGISTER_REQ 0x0004U
#define MPCP_OP_REGISTER 0x0005U
#define MPCP_OP_REGISTER_ACK 0x0006U

#define MPCP_FLAG_REGISTER 0x01U
#define MPCP_REG_FLAG_REREGISTER 0x01U
#define MPCP_REG_FLAG_DEREGISTER 0x02U
#define MPCP_REG_FLAG_ACK 0x03U
#define MPCP_REG_FLAG_NACK 0x04U

#define OAM_CODE_INFO 0x00U
#define OAM_CODE_EVENT 0x01U
#define OAM_CODE_VARIABLE_REQUEST 0x02U
#define OAM_CODE_VARIABLE_RESPONSE 0x03U
#define OAM_CODE_LOOPBACK 0x04U
#define OAM_CODE_ORG_SPECIFIC 0xFEU

#define OAM_FLAG_LINK_FAULT 0x0001U
#define OAM_FLAG_DYING_GASP 0x0002U
#define OAM_FLAG_CRITICAL_EVENT 0x0004U
#define OAM_FLAG_LOCAL_EVALUATING 0x0008U
#define OAM_FLAG_LOCAL_STABLE 0x0010U
#define OAM_FLAG_REMOTE_EVALUATING 0x0020U
#define OAM_FLAG_REMOTE_STABLE 0x0040U

#define OAM_LOOPBACK_DISABLE 0x02U
#define OAM_LOOPBACK_ENABLE 0x01U

#define OAM_VAR_EXT_REQ_OPCODE 0x01U
#define OAM_VAR_EXT_RESP_OPCODE 0x02U
#define OAM_SET_EXT_REQ_OPCODE 0x03U
#define OAM_SET_EXT_RESP_OPCODE 0x04U
#define OAM_CTRL_EXT_OPCODE 0x05U
#define OAM_DBA_EXT_OPCODE 0x0AU
#define OAM_DBA_GET_REQ 0x00U
#define OAM_DBA_GET_RESP 0x01U
#define OAM_DBA_SET_REQ 0x02U
#define OAM_DBA_SET_RESP 0x03U
#define OAM_AUTH_REQUEST 0x01U
#define OAM_AUTH_RESPONSE 0x02U
#define OAM_AUTH_SUCCESS 0x03U
#define OAM_AUTH_FAILURE 0x04U
#define OAM_AUTH_TYPE_LOID_PASSWORD 0x01U
#define OAM_AUTH_TYPE_NAK 0x02U
#define OAM_LOID_LEN 24U
#define OAM_PASSWORD_LEN 12U

/* CTC 2.1 / 3.0 extended OAM branch and leaf identifiers. */
#define CTC_BRANCH_STD_ATTR 0x07U
#define CTC_BRANCH_OBJ_INST_21 0x36U
#define CTC_BRANCH_OBJ_INST_30 0x37U
#define CTC_BRANCH_EXT_ATTR 0xC7U
#define CTC_BRANCH_EXT_ACTION 0xC9U
#define CTC_LEAF_ONU_SN 0x0001U
#define CTC_LEAF_FIRMWARE_VER 0x0002U
#define CTC_LEAF_CHIPSET_ID 0x0003U
#define CTC_LEAF_CAPABILITIES 0x0004U
#define CTC_LEAF_OPTICAL_DIAG 0x0005U
#define CTC_LEAF_CAPABILITIES2 0x0007U
#define CTC_LEAF_HOLDOVER 0x0008U
#define CTC_LEAF_CAPABILITIES3 0x000CU
#define CTC_LEAF_ETH_LINK_STATE 0x0011U
#define CTC_LEAF_ETH_PORT_PAUSE 0x0012U
#define CTC_LEAF_ETH_PORT_POLICING 0x0013U
#define CTC_LEAF_VLAN_LEGACY 0x0017U
#define CTC_LEAF_VLAN 0x0021U
#define CTC_LEAF_MC_SWITCH 0x0043U
#define CTC_LEAF_FEC_ABILITY 0x00A1U
#define CTC_LEAF_FEC_MODE 0x00A2U
#define IEEE_LEAF_PHY_ADMIN_STATE 0x0019U
#define IEEE_LEAF_AUTONEG_ADMIN 0x004FU
#define IEEE_LEAF_FEC_ABILITY 0x0139U
#define IEEE_LEAF_FEC_MODE 0x013AU

#define CTC_SET_OK 0x80U
#define CTC_SET_BAD_PARAM 0x81U
#define CTC_SET_NO_RESOURCE 0x86U
#define CTC_VAR_BAD_LEAF 0x86U

#define MAX_VLAN_OBJECTS 32U
#define CTC_VLAN_MAX_DATA 64U
#define CTC_EQUIPMENT_ID_LEN 20U
#define CTC_MODEL_LEN 20U
#define CTC_VER_STR_LEN 16U
#define CTC_MAX_VERSIONS 8U
#define OAM_STATUS_PATH "/var/run/airoha-oam.json"
#define OAM_STATUS_TMP_PATH "/var/run/airoha-oam.json.tmp"

struct ctc_vlan_entry {
	bool valid;
	uint32_t object_id;
	uint8_t mode;
	uint8_t data[CTC_VLAN_MAX_DATA];
	uint8_t data_len;
};

#define ETH_HDR_LEN 14U
#define ETH_DST_MPCP "\x01\x80\xc2\x00\x00\x01"
#define ETH_DST_OAM "\x01\x80\xc2\x00\x00\x02"

enum mpcp_state {
	MPCP_DISCOVERY = 0,
	MPCP_WAIT_REGISTER = 1,
	MPCP_REGISTERED = 2,
};

enum oam_auth_state {
	OAM_AUTH_NONE = 0,
	OAM_AUTH_REQUESTED = 1,
	OAM_AUTH_OK = 2,
	OAM_AUTH_FAILED = 3,
};

struct oamd;

struct auth_config {
	char loid[AIROHA_NL_MAX_LOID_LEN + 1];
	bool loid_set;
	char password[AIROHA_NL_MAX_PASSWORD_LEN + 1];
	bool password_set;
	uint8_t serial[AIROHA_NL_SERIAL_NUMBER_LEN];
	bool serial_set;
	uint32_t reg_id;
	bool reg_id_set;
	char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1];
	bool vendor_set;
	bool auth_valid;
};

struct oamd {
	struct airoha_nl ctrl;
	struct airoha_nl evt;
	bool have_ctrl;
	bool have_evt;
	uint16_t xpon_family;

	int raw_fd;
	char netdev[IFNAMSIZ + 1];
	int ifindex;
	uint8_t mac[6];
	int mode;
	bool mode_forced;
	bool loid_left_pad;
	bool ieee_only;
	bool huawei_compat;
	bool force_service_ready;
	uint8_t ctc_oui[3];
	uint8_t ctc_versions[CTC_MAX_VERSIONS];
	size_t ctc_version_count;
	uint8_t active_ctc_version;
	char equipment_id[CTC_EQUIPMENT_ID_LEN + 1];
	char region_code[17];
	uint8_t auth_info[10];
	bool auth_info_set;
	uint8_t identity_block[54];
	bool identity_block_set;
	char model[CTC_MODEL_LEN + 1];
	char hardware_version[CTC_VER_STR_LEN + 1];
	char software_version[CTC_VER_STR_LEN + 1];
	char firmware_version[CTC_VER_STR_LEN + 1];
	uint8_t chipset_id[8];
	bool chipset_id_set;
	uint8_t ge_ports;
	uint8_t llid_count;
	struct ctc_vlan_entry vlan_table[MAX_VLAN_OBJECTS];
	uint32_t active_ctc_obj;
	uint8_t dba_qsets;
	uint8_t dba_qmask[4];
	uint16_t dba_thresholds[4][8];

	struct auth_config auth;
	int poll_ms;
	int oam_interval_ms;
	int report_interval_ms;

	enum mpcp_state mpcp;
	uint16_t llid;
	bool mpcp_synced;
	uint64_t sync_ns;
	uint32_t sync_quanta;
	bool reg_req_pending;
	uint64_t reg_req_due_ns;
	uint64_t wait_register_since_ns;
	uint16_t echoed_sync_time;
	uint64_t last_report_ns;
	uint64_t last_gate_ns;
	uint64_t last_register_req_ns;

	bool oam_started;
	bool local_stable;
	bool peer_stable;
	bool peer_info_valid;
	bool peer_sent_remote_tlv;
	bool standard_complete;
	bool extended_complete;
	bool peer_ext_supported;
	bool peer_ext_is_list;
	uint8_t peer_ext_version;
	uint16_t last_peer_flags;
	uint8_t peer_info[14];
	uint64_t last_oam_rx_ns;
	uint64_t last_info_ns;
	uint64_t extended_complete_ns;
	uint32_t ctc_set_count;
	bool peer_auth_requested;
	enum oam_auth_state auth_state;
	bool provisioned;
	bool loopback;
	uint64_t loopback_frames;
	uint32_t event_count;
	uint16_t last_event_sequence;
	uint32_t last_carrier_changes;
	bool have_carrier_changes;

	int line_state;
	uint64_t last_state_poll_ns;
	uint64_t rx_mpcp_frames;
	uint64_t rx_oam_frames;
	uint64_t tx_oam_frames;
};

static volatile sig_atomic_t g_stop;

static void on_signal(int signo)
{
	(void)signo;
	g_stop = 1;
}

static uint64_t now_ns(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t now_ms(void)
{
	return now_ns() / 1000000ULL;
}

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fputs("[airoha-oamd] ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

static uint16_t get_be16(const uint8_t *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static void put_be16(uint8_t *p, uint16_t value)
{
	p[0] = (uint8_t)(value >> 8);
	p[1] = (uint8_t)(value & 0xffU);
}

static void put_be32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)(value >> 24);
	p[1] = (uint8_t)(value >> 16);
	p[2] = (uint8_t)(value >> 8);
	p[3] = (uint8_t)value;
}

static bool hex_nibble(char c, uint8_t *value)
{
	if (c >= '0' && c <= '9') {
		*value = (uint8_t)(c - '0');
		return true;
	}
	if (c >= 'a' && c <= 'f') {
		*value = (uint8_t)(c - 'a' + 10);
		return true;
	}
	if (c >= 'A' && c <= 'F') {
		*value = (uint8_t)(c - 'A' + 10);
		return true;
	}
	return false;
}

static bool parse_hex_serial(const char *text, uint8_t out[AIROHA_NL_SERIAL_NUMBER_LEN])
{
	size_t i;

	if (text == NULL || strlen(text) != AIROHA_NL_SERIAL_NUMBER_LEN * 2)
		return false;
	for (i = 0; i < AIROHA_NL_SERIAL_NUMBER_LEN; i++) {
		uint8_t hi, lo;

		if (!hex_nibble(text[i * 2], &hi) || !hex_nibble(text[i * 2 + 1], &lo))
			return false;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return true;
}

static bool parse_hex_bytes(const char *text, uint8_t *out, size_t out_len)
{
	char compact[128];
	size_t i, n = 0;

	if (text == NULL || out_len * 2 > sizeof(compact))
		return false;
	if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
		text += 2;
	for (i = 0; text[i] != '\0'; i++) {
		if (text[i] == ':' || text[i] == '-' || text[i] == ' ')
			continue;
		if (n >= out_len * 2)
			return false;
		compact[n++] = text[i];
	}
	if (n != out_len * 2)
		return false;
	for (i = 0; i < out_len; i++) {
		uint8_t hi, lo;

		if (!hex_nibble(compact[i * 2], &hi) || !hex_nibble(compact[i * 2 + 1], &lo))
			return false;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return true;
}

static bool parse_ctc_oui(const char *text, uint8_t out[3])
{
	return parse_hex_bytes(text, out, 3);
}

static bool parse_ctc_versions(const char *text, uint8_t out[CTC_MAX_VERSIONS], size_t *count)
{
	const char *p = text;
	size_t n = 0;

	if (text == NULL)
		return false;
	while (*p != '\0') {
		char tok[8];
		size_t tlen = 0;
		unsigned long val;
		char *end = NULL;

		while (*p == ' ' || *p == '\t' || *p == ',')
			p++;
		if (*p == '\0')
			break;
		while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',') {
			if (tlen + 1 >= sizeof(tok))
				return false;
			tok[tlen++] = *p++;
		}
		tok[tlen] = '\0';
		if (n >= CTC_MAX_VERSIONS)
			break;
		errno = 0;
		val = strtoul(tok, &end, 16);
		if (errno != 0 || end == tok || *end != '\0' || val == 0 || val > 0xffUL)
			return false;
		out[n++] = (uint8_t)val;
	}
	if (n == 0)
		return false;
	*count = n;
	return true;
}

static bool parse_range_u8(const char *text, uint8_t min_v, uint8_t max_v, uint8_t *out)
{
	unsigned long val;
	char *end = NULL;

	if (text == NULL || *text == '\0')
		return false;
	errno = 0;
	val = strtoul(text, &end, 0);
	if (errno != 0 || end == text || *end != '\0' || val < min_v || val > max_v)
		return false;
	*out = (uint8_t)val;
	return true;
}

static uint8_t highest_ctc_version(const struct oamd *o, uint8_t peer_max)
{
	uint8_t best = 0;
	size_t i;

	for (i = 0; i < o->ctc_version_count; i++) {
		uint8_t v = o->ctc_versions[i];

		if (peer_max != 0 && v > peer_max)
			continue;
		if (v > best)
			best = v;
	}
	if (best != 0)
		return best;
	if (o->ctc_version_count > 0)
		return o->ctc_versions[0];
	return 0x30U;
}

static void json_write_escaped(FILE *fp, const char *s)
{
	const unsigned char *p = (const unsigned char *)(s ? s : "");

	fputc('"', fp);
	for (; *p != '\0'; p++) {
		switch (*p) {
		case '"':
			fputs("\\\"", fp);
			break;
		case '\\':
			fputs("\\\\", fp);
			break;
		case '\n':
			fputs("\\n", fp);
			break;
		case '\r':
			fputs("\\r", fp);
			break;
		case '\t':
			fputs("\\t", fp);
			break;
		default:
			if (*p < 0x20U)
				fprintf(fp, "\\u%04x", *p);
			else
				fputc((int)*p, fp);
			break;
		}
	}
	fputc('"', fp);
}

static const char *oam_state_str(const struct oamd *o)
{
	if (!o->oam_started)
		return "idle";
	if (o->extended_complete)
		return "extended";
	if (o->standard_complete)
		return "standard";
	return "discovery";
}

static const char *auth_state_str(const struct oamd *o)
{
	switch (o->auth_state) {
	case OAM_AUTH_REQUESTED:
		return "requested";
	case OAM_AUTH_OK:
		return "ok";
	case OAM_AUTH_FAILED:
		return "failed";
	default:
		return "none";
	}
}

static void build_ctc_onu_sn(const struct oamd *o, uint8_t out[54], size_t *out_len);
static size_t fill_loid_password(uint8_t *dst, size_t dst_len, const char *src,
				 bool left_pad);

static void bytes_to_hex(const uint8_t *src, size_t len, char *dst, size_t cap)
{
	size_t i, pos = 0;

	if (cap == 0)
		return;
	dst[0] = '\0';
	for (i = 0; i < len && pos + 3 <= cap; i++) {
		int w = snprintf(dst + pos, cap - pos, "%02x", src[i]);

		if (w <= 0)
			break;
		pos += (size_t)w;
	}
}

static void write_status_json(const struct oamd *o)
{
	FILE *fp;
	char versions_buf[64];
	char oui_buf[16];
	char mac_buf[24];
	uint8_t onu_sn_raw[54];
	size_t onu_sn_len = 0;
	char onu_sn_hex[112];
	uint8_t loid_raw[OAM_LOID_LEN];
	char loid_hex[OAM_LOID_LEN * 2 + 2];
	size_t i, vpos = 0;

	versions_buf[0] = '\0';
	for (i = 0; i < o->ctc_version_count; i++) {
		int wrote = snprintf(versions_buf + vpos, sizeof(versions_buf) - vpos,
				     "%s%02x", i == 0 ? "" : " ", o->ctc_versions[i]);
		if (wrote <= 0 || (size_t)wrote >= sizeof(versions_buf) - vpos)
			break;
		vpos += (size_t)wrote;
	}
	snprintf(oui_buf, sizeof(oui_buf), "%02x%02x%02x",
		 o->ctc_oui[0], o->ctc_oui[1], o->ctc_oui[2]);
	snprintf(mac_buf, sizeof(mac_buf), "%02x:%02x:%02x:%02x:%02x:%02x",
		 o->mac[0], o->mac[1], o->mac[2], o->mac[3], o->mac[4], o->mac[5]);
	build_ctc_onu_sn(o, onu_sn_raw, &onu_sn_len);
	bytes_to_hex(onu_sn_raw, onu_sn_len, onu_sn_hex, sizeof(onu_sn_hex));
	fill_loid_password(loid_raw, sizeof(loid_raw), o->auth.loid, o->loid_left_pad);
	bytes_to_hex(loid_raw, sizeof(loid_raw), loid_hex, sizeof(loid_hex));

	fp = fopen(OAM_STATUS_TMP_PATH, "w");
	if (fp == NULL)
		return;
	fputs("{\"running\":true", fp);
	fprintf(fp, ",\"pid\":%ld", (long)getpid());
	fputs(",\"operator\":", fp);
	json_write_escaped(fp, o->ieee_only ? "ieee" : "ctc");
	fputs(",\"ctc_oui\":", fp);
	json_write_escaped(fp, oui_buf);
	fputs(",\"ctc_versions\":", fp);
	json_write_escaped(fp, versions_buf);
	fprintf(fp, ",\"active_ctc_version\":\"0x%02x\"", o->active_ctc_version);
	fprintf(fp, ",\"huawei_compat\":%s", o->huawei_compat ? "true" : "false");
	fprintf(fp, ",\"service_ready\":%s", o->provisioned ? "true" : "false");
	fputs(",\"oam_state\":", fp);
	json_write_escaped(fp, oam_state_str(o));
	fputs(",\"auth_state\":", fp);
	json_write_escaped(fp, auth_state_str(o));
	fprintf(fp, ",\"llid\":%u", o->llid);
	fputs(",\"pon_mac\":", fp);
	json_write_escaped(fp, mac_buf);
	fputs(",\"vendor_id\":", fp);
	json_write_escaped(fp, o->auth.vendor);
	fputs(",\"model\":", fp);
	json_write_escaped(fp, o->model);
	fputs(",\"hardware_version\":", fp);
	json_write_escaped(fp, o->hardware_version);
	fputs(",\"software_version\":", fp);
	json_write_escaped(fp, o->software_version);
	fputs(",\"firmware_version\":", fp);
	json_write_escaped(fp, o->firmware_version);
	fputs(",\"onu_sn_hex\":", fp);
	json_write_escaped(fp, onu_sn_hex);
	fputs(",\"loid_sent_hex\":", fp);
	json_write_escaped(fp, loid_hex);
	fprintf(fp, ",\"ge_ports\":%u", o->ge_ports);
	fprintf(fp, ",\"oam_rx\":%" PRIu64, o->rx_oam_frames);
	fprintf(fp, ",\"oam_tx\":%" PRIu64, o->tx_oam_frames);
	fprintf(fp, ",\"updated_at\":%" PRIu64 "}\n", (uint64_t)time(NULL));
	fflush(fp);
	fsync(fileno(fp));
	fclose(fp);
	chmod(OAM_STATUS_TMP_PATH, 0644);
	if (rename(OAM_STATUS_TMP_PATH, OAM_STATUS_PATH) != 0)
		unlink(OAM_STATUS_TMP_PATH);
}

static bool refresh_mac(struct oamd *o)
{
	struct ifreq ifr;

	if (o->raw_fd < 0 || o->netdev[0] == '\0' || strlen(o->netdev) >= IFNAMSIZ)
		return false;
	memset(&ifr, 0, sizeof(ifr));
	memcpy(ifr.ifr_name, o->netdev, strlen(o->netdev) + 1);
	if (ioctl(o->raw_fd, SIOCGIFHWADDR, &ifr) < 0)
		return false;
	if (memcmp(o->mac, ifr.ifr_hwaddr.sa_data, sizeof(o->mac)) != 0) {
		memcpy(o->mac, ifr.ifr_hwaddr.sa_data, sizeof(o->mac));
		log_msg("updated live MAC on %s to %02x:%02x:%02x:%02x:%02x:%02x",
			o->netdev, o->mac[0], o->mac[1], o->mac[2],
			o->mac[3], o->mac[4], o->mac[5]);
		return true;
	}
	return false;
}

static const char *mode_name(int mode)
{
	switch (mode) {
	case 4:
		return "epon-1g";
	case 5:
		return "10gepon-asym (10G/1G)";
	case 6:
		return "10gepon-sym (10G/10G)";
	default:
		return "unknown";
	}
}

static bool parse_mode(const char *text, int *mode)
{
	uint32_t value;
	char *end = NULL;

	if (strcmp(text, "epon-1g") == 0 || strcmp(text, "1g-epon") == 0) {
		*mode = 4;
		return true;
	}
	if (strcmp(text, "10gepon-asym") == 0 || strcmp(text, "10g-1g") == 0) {
		*mode = 5;
		return true;
	}
	if (strcmp(text, "10gepon-sym") == 0 || strcmp(text, "10g-10g") == 0) {
		*mode = 6;
		return true;
	}
	errno = 0;
	value = strtoul(text, &end, 0);
	if (errno == 0 && end != text && *end == '\0' &&
	    (value == 4 || value == 5 || value == 6)) {
		*mode = (int)value;
		return true;
	}
	return false;
}

static int open_raw_socket(struct oamd *o)
{
	struct ifreq ifr;
	struct sockaddr_ll sll;
	socklen_t slen = sizeof(sll);
	int fd;

	fd = socket(AF_PACKET, SOCK_RAW | SOCK_CLOEXEC, htons(ETH_P_ALL));
	if (fd < 0) {
		log_msg("socket(AF_PACKET): %s", strerror(errno));
		return -1;
	}
	memset(&ifr, 0, sizeof(ifr));
	if (strlen(o->netdev) >= IFNAMSIZ) {
		log_msg("netdev name too long: %s", o->netdev);
		close(fd);
		return -1;
	}
	memcpy(ifr.ifr_name, o->netdev, strlen(o->netdev) + 1);
	if (ioctl(fd, SIOCGIFHWADDR, &ifr) < 0) {
		log_msg("SIOCGIFHWADDR(%s): %s", o->netdev, strerror(errno));
		close(fd);
		return -1;
	}
	memcpy(o->mac, ifr.ifr_hwaddr.sa_data, sizeof(o->mac));
	o->ifindex = (int)if_nametoindex(o->netdev);
	if (o->ifindex == 0) {
		log_msg("if_nametoindex(%s): %s", o->netdev, strerror(errno));
		close(fd);
		return -1;
	}
	memset(&sll, 0, sizeof(sll));
	sll.sll_family = AF_PACKET;
	sll.sll_protocol = htons(ETH_P_ALL);
	sll.sll_ifindex = o->ifindex;
	if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
		log_msg("bind(%s): %s", o->netdev, strerror(errno));
		close(fd);
		return -1;
	}
	{
		/* Accept only MPCP (0x8808) and OAM (0x8809) EtherTypes in kernel. */
		struct sock_filter bpf_insns[] = {
			BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 12),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x8808U, 2, 0),
			BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x8809U, 1, 0),
			BPF_STMT(BPF_RET | BPF_K, 0),
			BPF_STMT(BPF_RET | BPF_K, 0xffffffffU),
		};
		struct sock_fprog bpf = {
			.len = (unsigned short)(sizeof(bpf_insns) / sizeof(bpf_insns[0])),
			.filter = bpf_insns,
		};

		if (setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &bpf, sizeof(bpf)) < 0)
			log_msg("warning: SO_ATTACH_FILTER failed on %s: %s",
				o->netdev, strerror(errno));
	}
	if (getsockname(fd, (struct sockaddr *)&sll, &slen) < 0)
		log_msg("warning: getsockname(%s) failed", o->netdev);
	o->raw_fd = fd;
	return 0;
}

static int raw_send(struct oamd *o, const uint8_t *frame, size_t len)
{
	struct sockaddr_ll sll;
	ssize_t sent;

	memset(&sll, 0, sizeof(sll));
	sll.sll_family = AF_PACKET;
	sll.sll_ifindex = o->ifindex;
	sll.sll_halen = 6;
	memcpy(sll.sll_addr, frame, 6);
	sent = sendto(o->raw_fd, frame, len, 0, (struct sockaddr *)&sll, sizeof(sll));
	if (sent < 0) {
		log_msg("sendto(%s): %s", o->netdev, strerror(errno));
		return -1;
	}
	if ((size_t)sent != len) {
		log_msg("short raw send on %s", o->netdev);
		return -1;
	}
	return 0;
}

static void mpcp_sync_clock(struct oamd *o, uint32_t timestamp)
{
	o->mpcp_synced = true;
	o->sync_quanta = timestamp;
	o->sync_ns = now_ns();
}

static uint32_t mpcp_timestamp(struct oamd *o)
{
	uint64_t ns;

	if (!o->mpcp_synced)
		return (uint32_t)(now_ns() / 16ULL);
	ns = now_ns();
	if (ns < o->sync_ns)
		ns = o->sync_ns;
	return o->sync_quanta + (uint32_t)((ns - o->sync_ns) / 16ULL);
}

static size_t build_mpcp_frame(uint8_t *frame, size_t cap, const uint8_t src[6],
			       uint16_t opcode, uint32_t timestamp, const uint8_t data[40])
{
	if (cap < 60)
		return 0;
	memcpy(frame, ETH_DST_MPCP, 6);
	memcpy(frame + 6, src, 6);
	put_be16(frame + 12, 0x8808);
	put_be16(frame + 14, opcode);
	put_be32(frame + 16, timestamp);
	memcpy(frame + 20, data, 40);
	return 60;
}

static void ctc_session_reset(struct oamd *o)
{
	o->extended_complete = false;
	o->extended_complete_ns = 0;
	o->peer_ext_supported = false;
	o->peer_ext_is_list = false;
	o->peer_ext_version = 0;
	o->auth_state = OAM_AUTH_NONE;
	o->peer_auth_requested = false;
	o->ctc_set_count = 0;
	o->provisioned = false;
	memset(o->vlan_table, 0, sizeof(o->vlan_table));
}

static void oam_reset(struct oamd *o)
{
	o->oam_started = false;
	o->local_stable = false;
	o->peer_stable = false;
	o->peer_info_valid = false;
	o->peer_sent_remote_tlv = false;
	o->standard_complete = false;
	o->last_peer_flags = 0xffffU;
	memset(o->peer_info, 0, sizeof(o->peer_info));
	ctc_session_reset(o);
	o->loopback = false;
	o->last_oam_rx_ns = 0;
	o->last_info_ns = 0;
}

static void mpcp_reset(struct oamd *o)
{
	o->mpcp = MPCP_DISCOVERY;
	o->llid = 0;
	o->reg_req_pending = false;
	o->wait_register_since_ns = 0;
	o->echoed_sync_time = 0;
	o->mpcp_synced = false;
	o->last_report_ns = 0;
	o->last_gate_ns = 0;
	o->last_register_req_ns = 0;
	oam_reset(o);
}

static void send_register_req(struct oamd *o)
{
	uint8_t frame[64];
	uint8_t data[40];
	uint16_t discovery = 0;
	size_t len;

	refresh_mac(o);
	memset(data, 0, sizeof(data));
	data[0] = MPCP_FLAG_REGISTER;
	data[1] = 1; /* pending grants */
	if (o->mode == 5) {
		/* 10G/1G: 1G upstream capable + 1G registration attempt. */
		discovery = 0x0011U;
	} else if (o->mode == 6) {
		/* 10G/10G: 10G upstream capable + 10G registration attempt. */
		discovery = 0x0022U;
	}
	if (o->mode != 4)
		put_be16(data + 2, discovery);
	len = build_mpcp_frame(frame, sizeof(frame), o->mac, MPCP_OP_REGISTER_REQ,
			       mpcp_timestamp(o), data);
	if (len == 0 || raw_send(o, frame, len) < 0)
		return;
	o->mpcp = MPCP_WAIT_REGISTER;
	o->reg_req_pending = false;
	o->wait_register_since_ns = now_ns();
	o->last_register_req_ns = o->wait_register_since_ns;
	log_msg("MPCP REGISTER_REQ sent (mode %s, discovery 0x%04x)",
		mode_name(o->mode), discovery);
}

static void send_register_ack(struct oamd *o)
{
	uint8_t frame[64];
	uint8_t data[40];
	size_t len;

	memset(data, 0, sizeof(data));
	data[0] = 0x01; /* Ack */
	put_be16(data + 1, o->llid);
	put_be16(data + 3, o->echoed_sync_time);
	len = build_mpcp_frame(frame, sizeof(frame), o->mac, MPCP_OP_REGISTER_ACK,
			       mpcp_timestamp(o), data);
	if (len != 0)
		raw_send(o, frame, len);
}

static void send_report(struct oamd *o)
{
	uint8_t frame[64];
	uint8_t data[40];
	size_t len;

	memset(data, 0, sizeof(data));
	data[0] = 1; /* one queue set */
	data[1] = 0xff; /* all eight queues present, each with zero backlog */
	len = build_mpcp_frame(frame, sizeof(frame), o->mac, MPCP_OP_REPORT,
			       mpcp_timestamp(o), data);
	if (len != 0 && raw_send(o, frame, len) == 0)
		o->last_report_ns = now_ns();
}

static void handle_gate(struct oamd *o, uint32_t timestamp, const uint8_t data[40])
{
	uint8_t flags = data[0];
	unsigned int grants = flags & 0x07U;
	bool discovery = (flags & 0x08U) != 0;
	size_t base;
	uint16_t grant_len;
	uint32_t grant_start;
	uint32_t delta_quanta;
	uint64_t delay_ns, window_ns, jitter_ns;
	uint64_t now;

	o->last_gate_ns = now_ns();
	if (grants == 0 || grants > 4)
		return;
	if (discovery) {
		if (o->mode != 4) {
			uint16_t info = get_be16(data + 1);

			/* Table 93-1: bit 4 low means a 1G receive window,
			 * bit 5 high means a 10G receive window. */
			if (o->mode == 5 && (info & 0x0010U) != 0)
				return;
			if (o->mode == 6 && (info & 0x0020U) == 0)
				return;
			base = 5; /* flags + discovery info + sync time */
		} else {
			base = 1; /* legacy 1G discovery GATE has no extra fields */
		}
	} else {
		base = 1;
	}
	if (base + 6 > 40)
		return;
	grant_len = get_be16(data + base);
	grant_start = get_be32(data + base + 2);
	if (grant_len == 0)
		return;
	if (o->mpcp == MPCP_REGISTERED) {
		/* Force-Report Grant bits request an immediate REPORT. */
		if ((flags & 0xf0U) != 0)
			send_report(o);
		return;
	}
	if (o->mpcp == MPCP_WAIT_REGISTER && o->last_register_req_ns != 0 &&
	    now_ns() - o->last_register_req_ns < 500000000ULL)
		return;
	now = now_ns();
	delta_quanta = grant_start - timestamp;
	if (delta_quanta > 0x7fffffffU)
		delta_quanta = 0;
	delay_ns = (uint64_t)delta_quanta * 16ULL;
	window_ns = (uint64_t)grant_len * 16ULL;
	/* The first REGISTER_REQ is placed inside the granted discovery
	 * window; a small randomized offset avoids lock-step collisions. */
	jitter_ns = (uint64_t)(rand() % 200U) * 1000ULL;
	if (delay_ns + jitter_ns + 100000ULL > window_ns)
		jitter_ns = 0;
	if (delay_ns + 100000ULL > window_ns)
		delay_ns = 0;
	if (delay_ns > 500000000ULL)
		return;
	o->reg_req_due_ns = now + delay_ns + jitter_ns;
	o->reg_req_pending = true;
}

static void handle_register(struct oamd *o, const uint8_t data[40])
{
	uint16_t assigned = get_be16(data);
	uint8_t flags = data[2];
	uint16_t sync_time = get_be16(data + 3);

	if (flags == MPCP_REG_FLAG_ACK) {
		if (o->mpcp != MPCP_REGISTERED) {
			o->llid = assigned;
			o->echoed_sync_time = sync_time;
			o->mpcp = MPCP_REGISTERED;
			o->reg_req_pending = false;
			o->last_report_ns = 0;
			o->last_oam_rx_ns = 0;
			send_register_ack(o);
			log_msg("MPCP registration ACK received, LLID %u", o->llid);
		}
	} else if (flags == MPCP_REG_FLAG_NACK) {
		log_msg("MPCP registration NACK");
		o->mpcp = MPCP_DISCOVERY;
		o->last_register_req_ns = 0;
	} else if (flags == MPCP_REG_FLAG_DEREGISTER) {
		log_msg("MPCP deregister from OLT");
		mpcp_reset(o);
	} else if (flags == MPCP_REG_FLAG_REREGISTER) {
		log_msg("MPCP re-register requested by OLT");
		mpcp_reset(o);
	}
}

static void handle_mpcp_frame(struct oamd *o, const uint8_t *frame, size_t len)
{
	const uint8_t *payload;
	const uint8_t *data;
	uint16_t opcode;
	uint32_t timestamp;

	if (len < 60)
		return;
	payload = frame + 14;
	if (get_be16(frame + 12) != 0x8808)
		return;
	opcode = get_be16(payload);
	timestamp = get_be32(payload + 2);
	data = payload + 6;
	o->rx_mpcp_frames++;
	mpcp_sync_clock(o, timestamp);
	switch (opcode) {
	case MPCP_OP_GATE:
		handle_gate(o, timestamp, data);
		break;
	case MPCP_OP_REGISTER:
		handle_register(o, data);
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------ */
/* OAM framing and discovery                                           */
/* ------------------------------------------------------------------ */

static size_t build_oam_frame(uint8_t *frame, size_t cap, const uint8_t src[6],
			      uint16_t flags, uint8_t code, const uint8_t *data,
			      size_t data_len)
{
	size_t field_len = data_len < 42 ? 42 : data_len;
	size_t total = 18 + field_len;

	if (total > cap || total > 1518)
		return 0;
	memcpy(frame, ETH_DST_OAM, 6);
	memcpy(frame + 6, src, 6);
	put_be16(frame + 12, 0x8809);
	frame[14] = 0x03; /* slow-protocol subtype OAM */
	put_be16(frame + 15, flags);
	frame[17] = code;
	memset(frame + 18, 0, field_len);
	if (data_len != 0)
		memcpy(frame + 18, data, data_len);
	return total;
}

static size_t append_tlv(uint8_t *buf, size_t cap, size_t pos, uint8_t type,
			 const uint8_t *value, size_t value_len)
{
	size_t total = value_len + 2;

	if (pos + total > cap || total > 255)
		return pos;
	buf[pos] = type;
	buf[pos + 1] = (uint8_t)total;
	memcpy(buf + pos + 2, value, value_len);
	return pos + total;
}

static void log_hex_preview(const char *tag, const uint8_t *buf, size_t len)
{
	char hex[196];
	size_t n = len > 64 ? 64 : len;
	size_t i, p = 0;

	for (i = 0; i < n && p + 3 < sizeof(hex); i++)
		p += (size_t)snprintf(hex + p, sizeof(hex) - p, "%02x", buf[i]);
	hex[p] = '\0';
	log_msg("%s (len=%zu): %s%s", tag, len, hex, len > n ? "..." : "");
}

static size_t build_local_info_tlv(struct oamd *o, uint8_t *value14)
{
	memset(value14, 0, 14);
	value14[0] = 0x01; /* OAM version 1 */
	value14[1] = 0x00;
	value14[2] = 0x00; /* revision */
	value14[3] = o->loopback ? 0x01 : 0x00; /* state: parser action */
	/* IEEE 802.3ah Passive mode (bit 0 = 0), link events supported (bit 3). */
	value14[4] = 0x08U;
	value14[5] = 0x05;
	value14[6] = 0xdc; /* OAMPDU configuration: max PDU size 1500 */
	memcpy(value14 + 7, o->mac, 3); /* ONU OUI from its own MAC */
	return 14;
}

static size_t build_org_info_tlv(struct oamd *o, uint8_t *buf, size_t cap, bool as_list)
{
	uint8_t ver = o->active_ctc_version != 0
			      ? o->active_ctc_version
			      : highest_ctc_version(o, 0);
	size_t pos = 0;
	size_t i;

	if (cap < 5)
		return 0;
	buf[pos++] = o->ctc_oui[0];
	buf[pos++] = o->ctc_oui[1];
	buf[pos++] = o->ctc_oui[2];
	buf[pos++] = 0x01; /* extended OAM supported */
	if (!as_list) {
		buf[pos++] = ver; /* confirmed CTC OAM version */
		return pos;
	}
	buf[pos++] = 0x00; /* version list indicator */
	for (i = 0; i < o->ctc_version_count; i++) {
		if (pos + 4 > cap)
			break;
		buf[pos++] = o->ctc_oui[0];
		buf[pos++] = o->ctc_oui[1];
		buf[pos++] = o->ctc_oui[2];
		buf[pos++] = o->ctc_versions[i];
	}
	if (o->ctc_version_count == 0 && pos + 4 <= cap) {
		buf[pos++] = o->ctc_oui[0];
		buf[pos++] = o->ctc_oui[1];
		buf[pos++] = o->ctc_oui[2];
		buf[pos++] = ver;
	}
	return pos;
}

static void send_oam_info_ex(struct oamd *o, bool include_org, bool org_as_list)
{
	uint8_t frame[256];
	uint8_t data[128];
	uint8_t local[14];
	uint8_t org[64];
	uint16_t flags = 0;
	size_t pos = 0;
	size_t len;

	refresh_mac(o);
	memset(data, 0, sizeof(data));
	if (o->peer_info_valid) {
		/* Passive EPON ONU declares local+remote stable once OLT Local Info is received. */
		flags = OAM_FLAG_LOCAL_STABLE | OAM_FLAG_REMOTE_STABLE;
	} else {
		flags = OAM_FLAG_LOCAL_EVALUATING;
	}
	build_local_info_tlv(o, local);
	pos = append_tlv(data, sizeof(data), pos, 0x01, local, sizeof(local));
	if (o->peer_info_valid)
		pos = append_tlv(data, sizeof(data), pos, 0x02, o->peer_info,
				 sizeof(o->peer_info));
	if (!o->ieee_only && include_org) {
		size_t org_len = build_org_info_tlv(o, org, sizeof(org), org_as_list);

		if (org_len > 0)
			pos = append_tlv(data, sizeof(data), pos, 0xFE, org, org_len);
	}
	if (pos + 1 <= sizeof(data))
		data[pos++] = 0x00; /* End of TLV marker */
	len = build_oam_frame(frame, sizeof(frame), o->mac, flags, OAM_CODE_INFO,
			      data, pos);
	if (len != 0 && raw_send(o, frame, len) == 0) {
		o->tx_oam_frames++;
		o->last_info_ns = now_ns();
	}
}

static void send_oam_info(struct oamd *o)
{
	send_oam_info_ex(o, false, false);
}

static uint16_t oam_operational_flags(const struct oamd *o)
{
	if (o->peer_info_valid)
		return OAM_FLAG_LOCAL_STABLE | OAM_FLAG_REMOTE_STABLE;
	return OAM_FLAG_LOCAL_STABLE;
}

static size_t fill_loid_password(uint8_t *dst, size_t dst_len, const char *src,
				   bool left_pad)
{
	size_t src_len = strlen(src);

	if (src_len > dst_len)
		src_len = dst_len;
	memset(dst, 0, dst_len);
	if (left_pad)
		memcpy(dst + dst_len - src_len, src, src_len);
	else
		memcpy(dst, src, src_len);
	return src_len;
}

static void send_ctc_auth_response(struct oamd *o)
{
	uint8_t frame[128];
	uint8_t data[64];
	size_t pos = 0;
	size_t len;
	size_t loid_len, password_len;
	uint16_t auth_data_len;

	memset(data, 0, sizeof(data));
	memcpy(data + pos, o->ctc_oui, 3);
	pos += 3;
	data[pos++] = OAM_CTRL_EXT_OPCODE;
	data[pos++] = OAM_AUTH_RESPONSE;
	auth_data_len = (uint16_t)(1 + OAM_LOID_LEN + OAM_PASSWORD_LEN);
	put_be16(data + pos, auth_data_len);
	pos += 2;
	data[pos++] = OAM_AUTH_TYPE_LOID_PASSWORD;
	loid_len = fill_loid_password(data + pos, OAM_LOID_LEN, o->auth.loid,
				      o->loid_left_pad);
	pos += OAM_LOID_LEN;
	password_len = fill_loid_password(data + pos, OAM_PASSWORD_LEN,
					  o->auth.password, o->loid_left_pad);
	pos += OAM_PASSWORD_LEN;
	len = build_oam_frame(frame, sizeof(frame), o->mac,
			      oam_operational_flags(o), OAM_CODE_ORG_SPECIFIC,
			      data, pos);
	if (len != 0 && raw_send(o, frame, len) == 0)
		o->tx_oam_frames++;
	if (o->auth_state != OAM_AUTH_OK)
		o->auth_state = OAM_AUTH_REQUESTED;
	write_status_json(o);
	log_msg("CTC Auth_Response sent (LOID %zu bytes, password %zu bytes)",
		loid_len, password_len);
}

static bool ctc_version_supported(const struct oamd *o, uint8_t ver)
{
	size_t i;

	for (i = 0; i < o->ctc_version_count; i++) {
		if (o->ctc_versions[i] == ver)
			return true;
	}
	return false;
}

static void parse_oam_info(struct oamd *o, uint16_t flags, const uint8_t *data,
			   size_t data_len)
{
	size_t pos = 0;
	bool peer_local_seen = o->peer_info_valid;
	bool peer_remote_seen = false;
	bool peer_ext_seen = false;
	bool peer_ext_is_list = false;
	bool peer_ext_confirmed = false;
	uint8_t peer_ext_version = 0;

	if (!o->standard_complete || flags != o->last_peer_flags) {
		log_msg("OAM Info RX: flags=0x%04x len=%zu", flags, data_len);
		log_hex_preview("OAM Info payload", data, data_len);
		o->last_peer_flags = flags;
	}

	while (pos + 2 <= data_len) {
		uint8_t type = data[pos];
		uint8_t length = data[pos + 1];

		if (type == 0x00)
			break;
		if (length < 2 || pos + length > data_len)
			break;
		if (type == 0x01 && length >= 16) {
			memcpy(o->peer_info, data + pos + 2, sizeof(o->peer_info));
			o->peer_info_valid = true;
			peer_local_seen = true;
		} else if (type == 0x02 && length >= 16) {
			peer_remote_seen = true;
			o->peer_sent_remote_tlv = true;
		} else if (type == 0xFE && length >= 5) {
			const uint8_t *value = data + pos + 2;
			size_t vlen = (size_t)length - 2;

			if (!o->extended_complete)
				log_hex_preview("OAM 0xFE TLV", data + pos, length);
			if (!o->ieee_only && vlen >= 5 &&
			    memcmp(value, o->ctc_oui, 3) == 0) {
				if ((value[3] & 0x01U) != 0) {
					peer_ext_seen = true;
					if (vlen > 5 || value[4] == 0x00U) {
						/* OLT offered a CTC version list. */
						uint8_t best = 0;
						uint8_t best_prov = 0;
						size_t off;

						peer_ext_is_list = true;
						for (off = 5; off + 4 <= vlen; off += 4) {
							if (memcmp(value + off, o->ctc_oui, 3) == 0) {
								uint8_t v = value[off + 3];

								if (ctc_version_supported(o, v) && v > best)
									best = v;
								else if (v >= 0xc1U && v <= 0xc5U && v > best_prov)
									best_prov = v;
							}
						}
						peer_ext_version = best != 0 ? best :
								   (best_prov != 0 ? best_prov :
								    highest_ctc_version(o, 0));
					} else {
						/* OLT confirmed a single CTC version (length == 7). */
						peer_ext_confirmed = true;
						peer_ext_version = value[4];
					}
				}
			} else if (!o->ieee_only && vlen >= 4 && (vlen % 4) == 0) {
				/* Alternate OLT list layout: repeated (OUI3, ver) pairs without ext/ver header. */
				uint8_t best = 0;
				size_t off;

				for (off = 0; off + 4 <= vlen; off += 4) {
					if (memcmp(value + off, o->ctc_oui, 3) == 0) {
						uint8_t v = value[off + 3];

						peer_ext_seen = true;
						peer_ext_is_list = true;
						if (ctc_version_supported(o, v) && v > best)
							best = v;
					}
				}
				if (peer_ext_seen)
					peer_ext_version = best != 0 ? best : highest_ctc_version(o, 0);
			}
		}
		pos += length;
	}

	o->peer_stable = ((flags & OAM_FLAG_LOCAL_STABLE) != 0) ||
			 ((flags & OAM_FLAG_REMOTE_STABLE) != 0 &&
			  (peer_remote_seen || o->peer_sent_remote_tlv));
	if (peer_ext_seen) {
		if (peer_ext_is_list && o->extended_complete) {
			log_msg("CTC extended discovery restarted by OLT; clearing stale auth/VLAN state");
			ctc_session_reset(o);
		}
		o->peer_ext_supported = true;
		o->peer_ext_is_list = peer_ext_is_list;
		o->peer_ext_version = peer_ext_version;
		if (peer_ext_confirmed &&
		    (ctc_version_supported(o, peer_ext_version) ||
		     (peer_ext_version >= 0x20U && peer_ext_version <= 0x30U) ||
		     (peer_ext_version >= 0xc1U && peer_ext_version <= 0xc5U)))
			o->active_ctc_version = peer_ext_version;
		else if (peer_ext_version >= 0xc1U && peer_ext_version <= 0xc5U)
			o->active_ctc_version = peer_ext_version;
		else
			o->active_ctc_version = highest_ctc_version(o, peer_ext_version);
	}
	if (peer_local_seen) {
		bool changed = false;

		if (!o->oam_started) {
			o->oam_started = true;
			changed = true;
		}
		if (!o->local_stable) {
			o->local_stable = true;
			changed = true;
			log_msg("standard OAM discovery: local DTE satisfied");
		}
		if (o->local_stable && o->peer_stable && !o->standard_complete) {
			o->standard_complete = true;
			if (o->ieee_only && o->extended_complete_ns == 0)
				o->extended_complete_ns = now_ns();
			changed = true;
			log_msg("standard OAM discovery complete (peer flags=0x%04x)", flags);
		}
		/* Allow 7-byte 0xFE version confirmation even before Remote TLV echoes. */
		if (!o->ieee_only && (o->standard_complete || o->local_stable) &&
		    peer_ext_confirmed && !o->extended_complete) {
			o->extended_complete = true;
			o->extended_complete_ns = now_ns();
			changed = true;
			log_msg("CTC extended OAM discovery complete (version 0x%02x)",
				o->active_ctc_version);
		}
		/* Passive OAM responder: reply immediately to each OLT Information PDU. */
		send_oam_info_ex(o, peer_ext_seen, peer_ext_is_list);
		if (changed)
			write_status_json(o);
	}
}

static void handle_oam_event(struct oamd *o, const uint8_t *data, size_t len)
{
	uint16_t sequence;
	size_t pos;

	if (len < 2) {
		log_msg("short OAM event notification");
		return;
	}
	sequence = get_be16(data);
	o->last_event_sequence = sequence;
	o->event_count++;
	pos = 2;
	while (pos + 2 <= len) {
		uint8_t type = data[pos];
		uint8_t length = data[pos + 1];

		if (type == 0)
			break;
		if (length < 2 || pos + length > len) {
			log_msg("malformed OAM event TLV (type 0x%02x length %u)",
				type, length);
			return;
		}
		log_msg("OAM event notification seq %u: TLV type 0x%02x length %u",
			sequence, type, length);
		pos += length;
	}
}

static struct ctc_vlan_entry *ctc_vlan_find(struct oamd *o, uint32_t object_id)
{
	size_t i;

	for (i = 0; i < MAX_VLAN_OBJECTS; i++) {
		if (o->vlan_table[i].valid && o->vlan_table[i].object_id == object_id)
			return &o->vlan_table[i];
	}
	return NULL;
}

static struct ctc_vlan_entry *ctc_vlan_alloc(struct oamd *o, uint32_t object_id)
{
	struct ctc_vlan_entry *slot = ctc_vlan_find(o, object_id);
	size_t i;

	if (slot != NULL)
		return slot;
	for (i = 0; i < MAX_VLAN_OBJECTS; i++) {
		if (!o->vlan_table[i].valid) {
			memset(&o->vlan_table[i], 0, sizeof(o->vlan_table[i]));
			o->vlan_table[i].valid = true;
			o->vlan_table[i].object_id = object_id;
			return &o->vlan_table[i];
		}
	}
	return NULL;
}

struct bosa_ddm_ctx {
	bool seen;
	bool have_tx_01uw;
	bool have_rx_01uw;
	int32_t temp_mc;
	uint32_t voltage_mv;
	uint32_t bias_ua;
	uint32_t tx_uw;
	uint32_t rx_uw;
	uint32_t tx_01uw;
	uint32_t rx_01uw;
};

static int bosa_ddm_cb(struct airoha_nl *nl, uint8_t cmd, uint8_t version,
		       const uint8_t *attrs, size_t attrs_len, void *ctx)
{
	struct bosa_ddm_ctx *b = ctx;
	struct airoha_nl_attr attr;
	uint32_t u32v = 0;

	(void)nl;
	(void)cmd;
	(void)version;
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_TEMPERATURE_MC, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->temp_mc = (int32_t)u32v;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_VOLTAGE_MV, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->voltage_mv = u32v;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_BIAS_UA, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->bias_ua = u32v;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_TX_POWER_UW, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->tx_uw = u32v;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_RX_POWER_UW, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->rx_uw = u32v;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_TX_POWER_01UW, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->tx_01uw = u32v;
		b->have_tx_01uw = true;
		b->seen = true;
	}
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_RX_POWER_01UW, &attr) > 0 &&
	    airoha_nl_attr_get_u32(&attr, &u32v) == 0) {
		b->rx_01uw = u32v;
		b->have_rx_01uw = true;
		b->seen = true;
	}
	return 0;
}

static bool fetch_bosa_ddm(struct oamd *o, uint8_t diag[10])
{
	struct airoha_nl_msg msg;
	struct bosa_ddm_ctx b;
	int32_t t_q8;
	uint32_t v100uv, b2ua, tx01uw, rx01uw;

	if (!o->have_ctrl)
		return false;
	memset(&b, 0, sizeof(b));
	airoha_nl_msg_init(&msg, o->xpon_family, AIROHA_XPON_CMD_GET_BOSA,
			   AIROHA_NL_VERSION, 0);
	if (airoha_nl_transact(&o->ctrl, &msg, bosa_ddm_cb, &b) < 0 || !b.seen)
		return false;

	/* Convert to SFF-8472 / CTC 0xC7/0x0005 wire units. */
	t_q8 = (b.temp_mc * 256) / 1000;
	if (t_q8 < -32768)
		t_q8 = -32768;
	else if (t_q8 > 32767)
		t_q8 = 32767;
	v100uv = b.voltage_mv * 10U;
	if (v100uv > 0xffffU)
		v100uv = 0xffffU;
	b2ua = b.bias_ua / 2U;
	if (b2ua > 0xffffU)
		b2ua = 0xffffU;
	tx01uw = b.have_tx_01uw ? b.tx_01uw : (b.tx_uw * 10U);
	if (tx01uw > 0xffffU)
		tx01uw = 0xffffU;
	rx01uw = b.have_rx_01uw ? b.rx_01uw : (b.rx_uw * 10U);
	if (rx01uw > 0xffffU)
		rx01uw = 0xffffU;

	put_be16(diag + 0, (uint16_t)(int16_t)t_q8);
	put_be16(diag + 2, (uint16_t)v100uv);
	put_be16(diag + 4, (uint16_t)b2ua);
	put_be16(diag + 6, (uint16_t)tx01uw);
	put_be16(diag + 8, (uint16_t)rx01uw);
	return true;
}

static void build_ctc_onu_sn(const struct oamd *o, uint8_t out[54], size_t *out_len)
{
	uint8_t sn8[8];
	bool has_sn = false;
	bool use_54b = o->huawei_compat ||
		       o->active_ctc_version >= 0x30U ||
		       (o->active_ctc_version >= 0xc1U && o->active_ctc_version <= 0xc5U);
	size_t i;

	memset(out, 0, 54);
	if (o->identity_block_set) {
		memcpy(out, o->identity_block, 54);
		*out_len = 54;
		return;
	}
	for (i = 0; i < sizeof(o->auth.serial); i++) {
		if (o->auth.serial[i] != 0)
			has_sn = true;
	}
	if (has_sn) {
		memcpy(sn8, o->auth.serial, 8);
	} else {
		/* Consistent 8B vendor+serial fallback derived from vendor/MAC. */
		memset(sn8, 0, sizeof(sn8));
		if (o->auth.vendor[0] != '\0')
			memcpy(sn8, o->auth.vendor, strnlen(o->auth.vendor, 4));
		else
			memcpy(sn8, "ARHA", 4);
		memcpy(sn8 + 4, o->mac + 2, 4);
	}
	/* Vendor ID (4B) */
	if (o->auth.vendor[0] != '\0')
		memcpy(out + 0, o->auth.vendor, strnlen(o->auth.vendor, 4));
	else
		memcpy(out + 0, sn8, 4);
	/* ONU Model (4B) */
	if (o->model[0] != '\0')
		memcpy(out + 4, o->model, strnlen(o->model, 4));
	else
		memcpy(out + 4, sn8 + 4, 4);
	/* ONU ID (6B live MAC) */
	memcpy(out + 8, o->mac, 6);
	/* Hardware version (8B) */
	if (o->hardware_version[0] != '\0')
		memcpy(out + 14, o->hardware_version,
		       strnlen(o->hardware_version, 8));
	else
		memcpy(out + 14, "AN7581  ", 8);
	/* Software version / equipment_id consistency (16B) */
	if (o->software_version[0] != '\0')
		memcpy(out + 22, o->software_version,
		       strnlen(o->software_version, 16));
	else if (o->equipment_id[0] != '\0')
		memcpy(out + 22, o->equipment_id,
		       strnlen(o->equipment_id, 16));
	else
		memcpy(out + 22, "AIROHA-OPEN-ONU", 15);
	if (use_54b) {
		/* CTC 3.0 / 0xc4 / 0xc5 / Huawei extended 16-byte equipment/region tail. */
		if (o->huawei_compat && o->region_code[0] != '\0')
			memcpy(out + 38, o->region_code, strnlen(o->region_code, 16));
		else if (o->equipment_id[0] != '\0')
			memcpy(out + 38, o->equipment_id, strnlen(o->equipment_id, 16));
		else if (o->model[0] != '\0')
			memcpy(out + 38, o->model, strnlen(o->model, 16));
		else
			memcpy(out + 38, "AN7581-ONU", 10);
		*out_len = 54;
	} else {
		*out_len = 38;
	}
}

static void handle_ctc_var_request(struct oamd *o, const uint8_t *data, size_t len)
{
	uint8_t resp[512];
	uint8_t frame[600];
	size_t rpos = 0, pos = 4;

	refresh_mac(o);
	memcpy(resp + rpos, o->ctc_oui, 3);
	rpos += 3;
	resp[rpos++] = OAM_VAR_EXT_RESP_OPCODE;

	while (pos + 3 <= len) {
		uint8_t branch = data[pos];
		uint16_t leaf = get_be16(data + pos + 1);

		if (branch == 0x00)
			break;
		pos += 3;
		if (branch == CTC_BRANCH_OBJ_INST_21 || branch == CTC_BRANCH_OBJ_INST_30) {
			size_t expected_len = (branch == CTC_BRANCH_OBJ_INST_21) ? 1U : 4U;
			size_t obj_len;

			if (pos >= len)
				break;
			/* CTC 2.1/3.0 Object Instance TLV in Variable Request carries a
			 * 1-byte width prefix (0x01 for 0x36, 0x04 for 0x37) before the
			 * object identifier, matching Set Request and Variable Response. */
			if (data[pos] == expected_len && pos + 1U + expected_len <= len) {
				obj_len = data[pos++];
			} else if (pos + expected_len <= len) {
				obj_len = expected_len;
			} else {
				break;
			}
			if (rpos + 4 + obj_len > sizeof(resp))
				break;
			if (obj_len == 1U)
				o->active_ctc_obj = data[pos];
			else
				o->active_ctc_obj = get_be32(data + pos);
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)obj_len;
			memcpy(resp + rpos, data + pos, obj_len);
			rpos += obj_len;
			pos += obj_len;
			continue;
		}
		if ((branch == CTC_BRANCH_EXT_ATTR || branch == CTC_BRANCH_STD_ATTR) &&
		    leaf == CTC_LEAF_ONU_SN) {
			uint8_t sn[54];
			size_t sn_len = 0;

			build_ctc_onu_sn(o, sn, &sn_len);
			if (rpos + 4 + sn_len > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sn_len;
			memcpy(resp + rpos, sn, sn_len);
			rpos += sn_len;
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_FIRMWARE_VER) {
			if (o->huawei_compat && o->firmware_version[0] == '\0') {
				if (rpos + 6 > sizeof(resp))
					break;
				resp[rpos++] = branch;
				put_be16(resp + rpos, leaf);
				rpos += 2;
				resp[rpos++] = 2U;
				resp[rpos++] = 0x00U;
				resp[rpos++] = 0x01U;
			} else {
				const char *fw = o->firmware_version[0] != '\0'
							 ? o->firmware_version
							 : (o->software_version[0] != '\0'
								    ? o->software_version
								    : "1.0.0");
				size_t fw_len = strnlen(fw, 16);

				if (rpos + 4 + fw_len > sizeof(resp))
					break;
				resp[rpos++] = branch;
				put_be16(resp + rpos, leaf);
				rpos += 2;
				resp[rpos++] = (uint8_t)fw_len;
				memcpy(resp + rpos, fw, fw_len);
				rpos += fw_len;
			}
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_CHIPSET_ID) {
			uint8_t chip[8] = { 0x00, 0x00, 0x75, 0x81, 0x00, 0x00, 0x00, 0x01 };
			const uint8_t *src = o->chipset_id_set ? o->chipset_id : chip;

			if (rpos + 4 + sizeof(chip) > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sizeof(chip);
			memcpy(resp + rpos, src, sizeof(chip));
			rpos += sizeof(chip);
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_CAPABILITIES) {
			uint8_t cap[26];
			uint8_t ports = o->ge_ports > 8 ? 8 : o->ge_ports;
			uint8_t bmap = ports == 8 ? 0xffU : (uint8_t)((1U << ports) - 1U);

			if (rpos + 4 + sizeof(cap) > sizeof(resp))
				break;
			memset(cap, 0, sizeof(cap));
			cap[0] = 0x02U; /* GE service supported */
			cap[1] = ports;
			cap[9] = bmap; /* 8-byte big-endian GE port bitmap */
			cap[21] = 0x08U; /* US queues */
			cap[22] = 0x08U; /* max US queues per port */
			cap[23] = 0x08U; /* DS queues */
			cap[24] = 0x08U; /* max DS queues per port */
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sizeof(cap);
			memcpy(resp + rpos, cap, sizeof(cap));
			rpos += sizeof(cap);
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_CAPABILITIES2) {
			uint8_t cap2[16];

			if (rpos + 4 + sizeof(cap2) > sizeof(resp))
				break;
			memset(cap2, 0, sizeof(cap2));
			put_be32(cap2 + 0, 0x00000001U); /* SFU */
			cap2[4] = o->llid_count > 1 ? 1U : 0U;
			cap2[5] = 0U; /* no protection */
			cap2[6] = 1U; /* 1 PON interface */
			cap2[7] = 0U; /* 0 slots */
			cap2[8] = 1U; /* 1 interface type (GE) */
			put_be32(cap2 + 9, 0x00000000U); /* GE */
			put_be16(cap2 + 13, o->ge_ports);
			cap2[15] = 0U; /* no battery backup */
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sizeof(cap2);
			memcpy(resp + rpos, cap2, sizeof(cap2));
			rpos += sizeof(cap2);
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_CAPABILITIES3) {
			/* Byte 0: IPv6 supported; Byte 1: ServiceSLA / LLID count. */
			uint8_t cap3[2] = { 0x01U, o->llid_count > 0 ? o->llid_count : 1U };

			if (rpos + 4 + sizeof(cap3) > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sizeof(cap3);
			memcpy(resp + rpos, cap3, sizeof(cap3));
			rpos += sizeof(cap3);
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_OPTICAL_DIAG) {
			uint8_t diag[10];

			if (rpos + 4 + sizeof(diag) > sizeof(resp))
				break;
			if (o->huawei_compat && o->auth_info_set) {
				memcpy(diag, o->auth_info, sizeof(diag));
			} else if (!fetch_bosa_ddm(o, diag)) {
				memset(diag, 0, sizeof(diag));
				put_be16(diag + 0, 0x2d00U); /* ~45 C */
				put_be16(diag + 2, 0x80e8U); /* 3.3 V */
				put_be16(diag + 4, 0x1770U); /* 12 mA */
				put_be16(diag + 6, 0x3e80U); /* ~2 dBm */
				put_be16(diag + 8, 0x00c8U); /* ~-17 dBm */
			}
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = (uint8_t)sizeof(diag);
			memcpy(resp + rpos, diag, sizeof(diag));
			rpos += sizeof(diag);
		} else if (branch == CTC_BRANCH_EXT_ATTR &&
			   (leaf == CTC_LEAF_VLAN || leaf == CTC_LEAF_VLAN_LEGACY)) {
			struct ctc_vlan_entry *ve = ctc_vlan_find(o, o->active_ctc_obj);
			uint8_t vlen = ve ? (uint8_t)(1U + ve->data_len) : 1U;

			if (rpos + 4 + vlen > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = vlen;
			resp[rpos++] = ve ? ve->mode : 0U;
			if (ve && ve->data_len > 0) {
				memcpy(resp + rpos, ve->data, ve->data_len);
				rpos += ve->data_len;
			}
		} else if (branch == CTC_BRANCH_EXT_ATTR && leaf == CTC_LEAF_ETH_LINK_STATE) {
			if (rpos + 5 > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = 1U;
			resp[rpos++] = 1U; /* link up */
		} else if ((branch == CTC_BRANCH_STD_ATTR &&
			    (leaf == IEEE_LEAF_PHY_ADMIN_STATE ||
			     leaf == IEEE_LEAF_AUTONEG_ADMIN ||
			     leaf == IEEE_LEAF_FEC_ABILITY ||
			     leaf == IEEE_LEAF_FEC_MODE)) ||
			   (branch == CTC_BRANCH_EXT_ATTR &&
			    (leaf == CTC_LEAF_FEC_ABILITY ||
			     leaf == CTC_LEAF_FEC_MODE))) {
			if (rpos + 8 > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = 4U;
			put_be32(resp + rpos, 2U); /* enabled / supported */
			rpos += 4;
		} else {
			log_msg("CTC GET unknown branch=0x%02x leaf=0x%04x obj=0x%08x",
				branch, leaf, o->active_ctc_obj);
			if (rpos + 4 > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = CTC_VAR_BAD_LEAF;
		}
	}

	if (rpos > 4) {
		size_t flen = build_oam_frame(frame, sizeof(frame), o->mac,
					      oam_operational_flags(o),
					      OAM_CODE_ORG_SPECIFIC, resp, rpos);
		if (flen != 0 && raw_send(o, frame, flen) == 0)
			o->tx_oam_frames++;
	}
}

static void handle_ctc_set_request(struct oamd *o, const uint8_t *data, size_t len)
{
	uint8_t resp[512];
	uint8_t frame[600];
	size_t rpos = 0, pos = 4;

	memcpy(resp + rpos, o->ctc_oui, 3);
	rpos += 3;
	resp[rpos++] = OAM_SET_EXT_RESP_OPCODE;

	while (pos + 4 <= len) {
		uint8_t branch = data[pos];
		uint16_t leaf = get_be16(data + pos + 1);
		uint8_t vlen = data[pos + 3];

		if (branch == 0x00)
			break;
		pos += 4;
		if (pos + vlen > len || rpos + 4 > sizeof(resp))
			break;
		if (branch == CTC_BRANCH_OBJ_INST_21 || branch == CTC_BRANCH_OBJ_INST_30) {
			if (vlen == 1U)
				o->active_ctc_obj = data[pos];
			else if (vlen == 4U)
				o->active_ctc_obj = get_be32(data + pos);
			if (rpos + 4 + vlen > sizeof(resp))
				break;
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = vlen;
			memcpy(resp + rpos, data + pos, vlen);
			rpos += vlen;
			pos += vlen;
			continue;
		}
		if (branch == CTC_BRANCH_EXT_ATTR &&
		    (leaf == CTC_LEAF_VLAN || leaf == CTC_LEAF_VLAN_LEGACY)) {
			uint8_t status = CTC_SET_BAD_PARAM;

			if (vlen >= 1U && (size_t)(vlen - 1U) <= CTC_VLAN_MAX_DATA) {
				struct ctc_vlan_entry *ve = ctc_vlan_alloc(o, o->active_ctc_obj);

				if (ve != NULL) {
					ve->mode = data[pos];
					ve->data_len = (uint8_t)(vlen - 1U);
					if (ve->data_len > 0)
						memcpy(ve->data, data + pos + 1, ve->data_len);
					status = CTC_SET_OK;
					log_msg("CTC SET VLAN obj=0x%08x leaf=0x%04x mode=%u len=%u",
						o->active_ctc_obj, leaf, ve->mode, ve->data_len);
				} else {
					status = CTC_SET_NO_RESOURCE;
				}
			}
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = status;
		} else {
			/* Acknowledge OLT provisioning SET leaves cleanly on Linux-managed netdev. */
			log_msg("CTC SET ack branch=0x%02x leaf=0x%04x obj=0x%08x vlen=%u",
				branch, leaf, o->active_ctc_obj, vlen);
			resp[rpos++] = branch;
			put_be16(resp + rpos, leaf);
			rpos += 2;
			resp[rpos++] = CTC_SET_OK;
		}
		o->ctc_set_count++;
		pos += vlen;
	}

	if (rpos > 4) {
		size_t flen = build_oam_frame(frame, sizeof(frame), o->mac,
					      oam_operational_flags(o),
					      OAM_CODE_ORG_SPECIFIC, resp, rpos);
		if (flen != 0 && raw_send(o, frame, flen) == 0)
			o->tx_oam_frames++;
	}
}

static void handle_ctc_dba_request(struct oamd *o, const uint8_t *data, size_t len)
{
	uint8_t resp[256];
	uint8_t frame[320];
	size_t rpos = 0;
	uint8_t dba_code;

	if (len < 5)
		return;
	dba_code = data[4];
	memcpy(resp + rpos, o->ctc_oui, 3);
	rpos += 3;
	resp[rpos++] = OAM_DBA_EXT_OPCODE;

	if (dba_code == OAM_DBA_GET_REQ) {
		uint8_t qsets = o->dba_qsets >= 2 && o->dba_qsets <= 4 ? o->dba_qsets : 2U;
		uint8_t qs;

		resp[rpos++] = OAM_DBA_GET_RESP;
		resp[rpos++] = qsets;
		for (qs = 0; qs + 1U < qsets && rpos + 17 <= sizeof(resp); qs++) {
			uint8_t mask = o->dba_qmask[qs] ? o->dba_qmask[qs] : 0xffU;
			uint8_t q;

			resp[rpos++] = mask;
			for (q = 0; q < 8 && rpos + 2 <= sizeof(resp); q++) {
				if (mask & (1U << q)) {
					uint16_t thr = o->dba_thresholds[qs][q] ?
							       o->dba_thresholds[qs][q] :
							       (uint16_t)((qs + 1U) * 0x0400U);
					put_be16(resp + rpos, thr);
					rpos += 2;
				}
			}
		}
	} else if (dba_code == OAM_DBA_SET_REQ) {
		size_t pos = 5;
		uint8_t qsets = pos < len ? data[pos++] : 2U;
		uint8_t qs;

		if (qsets >= 2 && qsets <= 4) {
			o->dba_qsets = qsets;
			for (qs = 0; qs + 1U < qsets && pos < len; qs++) {
				uint8_t mask = data[pos++];
				uint8_t q;

				o->dba_qmask[qs] = mask;
				for (q = 0; q < 8 && pos + 2 <= len; q++) {
					if (mask & (1U << q)) {
						o->dba_thresholds[qs][q] = get_be16(data + pos);
						pos += 2;
					}
				}
			}
		}
		resp[rpos++] = OAM_DBA_SET_RESP;
		resp[rpos++] = 0x01U; /* ACK */
		if (len > 5) {
			size_t copy = len - 5;

			if (rpos + copy > sizeof(resp))
				copy = sizeof(resp) - rpos;
			memcpy(resp + rpos, data + 5, copy);
			rpos += copy;
		}
		log_msg("CTC DBA SET acknowledged (qsets=%u)", o->dba_qsets);
	} else {
		return;
	}

	{
		size_t flen = build_oam_frame(frame, sizeof(frame), o->mac,
					      oam_operational_flags(o),
					      OAM_CODE_ORG_SPECIFIC, resp, rpos);
		if (flen != 0 && raw_send(o, frame, flen) == 0)
			o->tx_oam_frames++;
	}
}

static void send_ctc_auth_nak(struct oamd *o, uint8_t desired_type)
{
	uint8_t frame[128];
	uint8_t data[16];
	size_t pos = 0;
	size_t flen;

	memcpy(data + pos, o->ctc_oui, 3);
	pos += 3;
	data[pos++] = OAM_CTRL_EXT_OPCODE;
	data[pos++] = OAM_AUTH_RESPONSE;
	put_be16(data + pos, 2U);
	pos += 2;
	data[pos++] = OAM_AUTH_TYPE_NAK;
	data[pos++] = desired_type;
	flen = build_oam_frame(frame, sizeof(frame), o->mac,
			       oam_operational_flags(o), OAM_CODE_ORG_SPECIFIC,
			       data, pos);
	if (flen != 0 && raw_send(o, frame, flen) == 0)
		o->tx_oam_frames++;
}

static void parse_ctc_auth(struct oamd *o, const uint8_t *data, size_t len)
{
	uint8_t auth_code;
	uint16_t auth_len;

	if (len < 4)
		return;
	if (memcmp(data, o->ctc_oui, 3) != 0) {
		/* Huawei private OUI 00:0f:3e compatibility responder. */
		if (o->huawei_compat &&
		    data[0] == 0x00U && data[1] == 0x0fU && data[2] == 0x3eU) {
			uint8_t resp_ext = data[3] == 0x01U ? 0x02U :
					   (data[3] == 0x03U ? 0x04U : 0U);

			if (resp_ext != 0U) {
				uint8_t resp[16];
				uint8_t frame[128];
				size_t rpos = 0;
				size_t flen;

				memcpy(resp, data, 3);
				rpos = 3;
				resp[rpos++] = resp_ext;
				if (len >= 7) {
					memcpy(resp + rpos, data + 4, 3);
					rpos += 3;
				}
				flen = build_oam_frame(frame, sizeof(frame), o->mac,
						       oam_operational_flags(o),
						       OAM_CODE_ORG_SPECIFIC, resp, rpos);
				if (flen != 0 && raw_send(o, frame, flen) == 0)
					o->tx_oam_frames++;
				log_msg("Huawei private OUI 00:0f:3e ext=0x%02x answered 0x%02x",
					data[3], resp_ext);
				return;
			}
		}
		log_msg("Org-Specific OAM OUI %02x:%02x:%02x ext=0x%02x len=%zu",
			data[0], data[1], data[2], data[3], len);
		log_hex_preview("Org-Specific payload", data, len);
		return;
	}
	log_msg("CTC Org-Specific OAM ext=0x%02x len=%zu", data[3], len);
	if (data[3] == OAM_VAR_EXT_REQ_OPCODE) {
		handle_ctc_var_request(o, data, len);
		return;
	}
	if (data[3] == OAM_SET_EXT_REQ_OPCODE) {
		handle_ctc_set_request(o, data, len);
		return;
	}
	if (data[3] == OAM_DBA_EXT_OPCODE) {
		handle_ctc_dba_request(o, data, len);
		return;
	}
	if (data[3] != OAM_CTRL_EXT_OPCODE) {
		log_msg("CTC OAM extended opcode 0x%02x ignored", data[3]);
		return;
	}
	if (len < 7)
		return;
	auth_code = data[4];
	auth_len = get_be16(data + 5);
	if ((size_t)auth_len + 7 > len) {
		log_msg("truncated CTC auth payload (declared %u, available %zu)",
			auth_len, len - 7);
		return;
	}
	switch (auth_code) {
	case OAM_AUTH_REQUEST: {
		uint8_t auth_type = auth_len >= 1 ? data[7] : OAM_AUTH_TYPE_LOID_PASSWORD;

		o->peer_auth_requested = true;
		log_msg("CTC Auth_Request received (type 0x%02x)", auth_type);
		if (auth_type != OAM_AUTH_TYPE_LOID_PASSWORD)
			send_ctc_auth_nak(o, OAM_AUTH_TYPE_LOID_PASSWORD);
		else
			send_ctc_auth_response(o);
		break;
	}
	case OAM_AUTH_RESPONSE:
		log_msg("CTC Auth_Response received from OLT (ignored)");
		break;
	case OAM_AUTH_SUCCESS:
		o->auth_state = OAM_AUTH_OK;
		o->provisioned = false;
		write_status_json(o);
		log_msg("CTC authentication succeeded");
		break;
	case OAM_AUTH_FAILURE:
		o->auth_state = OAM_AUTH_FAILED;
		write_status_json(o);
		log_msg("CTC authentication failed (failure type 0x%02x)",
			auth_len >= 1 ? data[7] : 0);
		break;
	default:
		log_msg("CTC auth code 0x%02x ignored", auth_code);
		break;
	}
}

static void handle_oam_frame(struct oamd *o, const uint8_t *frame, size_t len)
{
	uint16_t flags;
	uint8_t code;
	const uint8_t *data;
	size_t data_len;

	if (len < 18 || get_be16(frame + 12) != 0x8809 || frame[14] != 0x03)
		return;
	flags = get_be16(frame + 15);
	code = frame[17];
	data = frame + 18;
	data_len = len - 18;
	o->rx_oam_frames++;
	o->last_oam_rx_ns = now_ns();
	if ((flags & (OAM_FLAG_LINK_FAULT | OAM_FLAG_DYING_GASP | OAM_FLAG_CRITICAL_EVENT)) != 0)
		log_msg("OAM critical flag received: link_fault=%u dying_gasp=%u critical=%u",
			(flags & OAM_FLAG_LINK_FAULT) != 0,
			(flags & OAM_FLAG_DYING_GASP) != 0,
			(flags & OAM_FLAG_CRITICAL_EVENT) != 0);
	switch (code) {
	case OAM_CODE_INFO:
		parse_oam_info(o, flags, data, data_len);
		break;
	case OAM_CODE_EVENT:
		handle_oam_event(o, data, data_len);
		break;
	case OAM_CODE_LOOPBACK:
		if (data_len >= 1) {
			if (data[0] == OAM_LOOPBACK_ENABLE) {
				o->loopback = true;
				log_msg("OAM remote loopback enabled");
			} else if (data[0] == OAM_LOOPBACK_DISABLE) {
				o->loopback = false;
				log_msg("OAM remote loopback disabled");
			} else {
				log_msg("OAM loopback command 0x%02x ignored", data[0]);
			}
			o->last_info_ns = 0;
			send_oam_info(o);
		}
		break;
	case OAM_CODE_ORG_SPECIFIC:
		if (!o->ieee_only)
			parse_ctc_auth(o, data, data_len);
		break;
	case OAM_CODE_VARIABLE_REQUEST:
	case OAM_CODE_VARIABLE_RESPONSE:
		log_msg("OAM variable code 0x%02x (len=%zu)", code, data_len);
		log_hex_preview("OAM variable payload", data, data_len);
		break;
	default:
		log_msg("unknown OAMPDU code 0x%02x", code);
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Netlink helpers and service provisioning                            */
/* ------------------------------------------------------------------ */

struct state_ctx {
	uint32_t mode;
	uint32_t line_state;
	uint32_t ploam_state;
	char netdev[IFNAMSIZ + 1];
	int seen;
};

static int state_cb(struct airoha_nl *nl, uint8_t cmd, uint8_t version,
		    const uint8_t *attrs, size_t attrs_len, void *ctx)
{
	struct state_ctx *st = ctx;
	struct airoha_nl_attr attr;
	int rc;

	(void)cmd;
	(void)version;
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_MODE, &attr);
	if (rc <= 0)
		goto fail;
	if (airoha_nl_attr_get_u32(&attr, &st->mode) < 0)
		goto fail;
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_LINE_STATE, &attr);
	if (rc <= 0)
		goto fail;
	if (airoha_nl_attr_get_u32(&attr, &st->line_state) < 0)
		goto fail;
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_PLOAM_STATE, &attr);
	if (rc <= 0)
		goto fail;
	if (airoha_nl_attr_get_u32(&attr, &st->ploam_state) < 0)
		goto fail;
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_NETDEV, &attr) > 0)
		airoha_nl_attr_get_string(&attr, st->netdev, sizeof(st->netdev));
	st->seen = 1;
	return 0;
fail:
	airoha_nl_seterror(nl, "GET_STATE reply missing a mandatory attribute");
	return -EPROTO;
}

static int fetch_state(struct oamd *o)
{
	struct airoha_nl_msg msg;
	struct state_ctx st;
	int rc;

	memset(&st, 0, sizeof(st));
	airoha_nl_msg_init(&msg, o->xpon_family, AIROHA_XPON_CMD_GET_STATE,
			   AIROHA_NL_VERSION, 0);
	rc = airoha_nl_transact(&o->ctrl, &msg, state_cb, &st);
	if (rc < 0 || !st.seen)
		return -1;
	o->line_state = (int)st.line_state;
	if (!o->mode_forced && (st.mode == 4 || st.mode == 5 || st.mode == 6))
		o->mode = (int)st.mode;
	if (o->netdev[0] == '\0' && st.netdev[0] != '\0')
		snprintf(o->netdev, sizeof(o->netdev), "%.*s", IFNAMSIZ, st.netdev);
	return 0;
}

struct auth_ctx {
	struct auth_config *auth;
};

static int auth_cb(struct airoha_nl *nl, uint8_t cmd, uint8_t version,
		   const uint8_t *attrs, size_t attrs_len, void *ctx)
{
	struct auth_config *auth = ((struct auth_ctx *)ctx)->auth;
	struct airoha_nl_attr attr;
	int rc;

	(void)cmd;
	(void)version;
	(void)nl;
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_LOID, &attr) > 0)
		airoha_nl_attr_get_string(&attr, auth->loid, sizeof(auth->loid));
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_PASSWORD, &attr) > 0)
		airoha_nl_attr_get_string(&attr, auth->password, sizeof(auth->password));
	if (airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_SERIAL_NUMBER, &attr) > 0 &&
	    attr.len == sizeof(auth->serial))
		memcpy(auth->serial, attr.data, sizeof(auth->serial));
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_REG_ID, &attr);
	if (rc > 0)
		airoha_nl_attr_get_u32(&attr, &auth->reg_id);
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_VENDOR, &attr);
	if (rc > 0)
		airoha_nl_attr_get_string(&attr, auth->vendor, sizeof(auth->vendor));
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_AUTH_VALID, &attr);
	if (rc > 0) {
		uint8_t valid = 0;

		airoha_nl_attr_get_u8(&attr, &valid);
		auth->auth_valid = valid != 0;
	}
	return 0;
}

static int fetch_auth(struct oamd *o)
{
	struct airoha_nl_msg msg;
	struct auth_ctx ctx;
	int rc;

	ctx.auth = &o->auth;
	airoha_nl_msg_init(&msg, o->xpon_family, AIROHA_XPON_CMD_GET_AUTH,
			   AIROHA_NL_VERSION, 0);
	rc = airoha_nl_transact(&o->ctrl, &msg, auth_cb, &ctx);
	return rc < 0 ? -1 : 0;
}

static int provision_services(struct oamd *o)
{
	struct airoha_nl_msg msg;
	bool have_auth_fields = false;
	bool has_sn = false;
	int rc;
	size_t i;

	for (i = 0; i < sizeof(o->auth.serial); i++) {
		if (o->auth.serial[i] != 0)
			has_sn = true;
	}

	airoha_nl_msg_init(&msg, o->xpon_family, AIROHA_XPON_CMD_SET_AUTH,
			   AIROHA_NL_VERSION, 0);
	if (o->auth.loid_set && o->auth.loid[0] != '\0') {
		airoha_nl_put_string(&msg, AIROHA_XPON_A_LOID, o->auth.loid);
		have_auth_fields = true;
	}
	if (o->auth.password_set && o->auth.password[0] != '\0') {
		airoha_nl_put_string(&msg, AIROHA_XPON_A_PASSWORD, o->auth.password);
		have_auth_fields = true;
	}
	if (o->auth.serial_set && has_sn) {
		airoha_nl_put(&msg, AIROHA_XPON_A_SERIAL_NUMBER, o->auth.serial,
			      sizeof(o->auth.serial));
		have_auth_fields = true;
	}
	if (o->auth.reg_id_set) {
		airoha_nl_put_u32(&msg, AIROHA_XPON_A_REG_ID, o->auth.reg_id);
		have_auth_fields = true;
	}
	if (o->auth.vendor_set && o->auth.vendor[0] != '\0') {
		airoha_nl_put_string(&msg, AIROHA_XPON_A_VENDOR, o->auth.vendor);
		have_auth_fields = true;
	}
	if (have_auth_fields) {
		rc = airoha_nl_transact(&o->ctrl, &msg, NULL, NULL);
		if (rc < 0) {
			log_msg("service provisioning SET_AUTH failed: %s",
				airoha_nl_error(&o->ctrl));
			return -1;
		}
	}
	airoha_nl_msg_init(&msg, o->xpon_family, AIROHA_XPON_CMD_SET_TX_DISABLE,
			   AIROHA_NL_VERSION, 0);
	airoha_nl_put_u8(&msg, AIROHA_XPON_A_TX_DISABLE, 0);
	rc = airoha_nl_transact(&o->ctrl, &msg, NULL, NULL);
	if (rc < 0) {
		log_msg("service provisioning SET_TX_DISABLE(0) failed: %s",
			airoha_nl_error(&o->ctrl));
		return -1;
	}
	o->provisioned = true;
	log_msg("service provisioning through airoha_xpon complete (auth + TX enable)");
	return 0;
}

static int event_cb(struct airoha_nl *nl, uint8_t cmd, uint8_t version,
		    const uint8_t *attrs, size_t attrs_len, void *ctx)
{
	struct oamd *o = ctx;
	struct airoha_nl_attr attr;
	uint32_t event;
	int rc;

	(void)cmd;
	(void)version;
	(void)nl;
	rc = airoha_nl_attr_find(attrs, attrs_len, AIROHA_XPON_A_EVENT, &attr);
	if (rc <= 0)
		return 0;
	if (airoha_nl_attr_get_u32(&attr, &event) < 0)
		return 0;
	switch (event) {
	case AIROHA_XPON_EVENT_LINE_UP:
		log_msg("netlink event LINE_UP");
		o->line_state = 2;
		mpcp_reset(o);
		break;
	case AIROHA_XPON_EVENT_LINE_DOWN:
		log_msg("netlink event LINE_DOWN");
		o->line_state = 0;
		mpcp_reset(o);
		break;
	case AIROHA_XPON_EVENT_TCONT_RETIRED:
		log_msg("netlink event TCONT_RETIRED; re-running OAM provisioning");
		oam_reset(o);
		break;
	case AIROHA_XPON_EVENT_KEY_ROTATED:
		log_msg("netlink event KEY_ROTATED");
		break;
	default:
		log_msg("unknown xPON netlink event %" PRIu32, event);
		break;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Periodic work                                                       */
/* ------------------------------------------------------------------ */

static bool data_link_up(const struct oamd *o)
{
	return o->mpcp == MPCP_REGISTERED || o->line_state == 2;
}

static void oam_tick(struct oamd *o)
{
	uint64_t now = now_ms();
	uint64_t steady_interval = (uint64_t)o->oam_interval_ms;

	if (!data_link_up(o)) {
		o->oam_started = false;
		return;
	}
	if (!o->oam_started) {
		refresh_mac(o);
		oam_reset(o);
		o->oam_started = true;
		o->last_info_ns = 0;
		o->last_oam_rx_ns = now_ns();
		write_status_json(o);
	}
	if (o->auth_state != OAM_AUTH_OK && o->auth_state != OAM_AUTH_FAILED && !o->provisioned) {
		bool disc_done = o->extended_complete || (o->ieee_only && o->standard_complete);

		if (o->force_service_ready && disc_done) {
			log_msg("force_service_ready active after OAM discovery; marking service ready");
			o->auth_state = OAM_AUTH_OK;
			write_status_json(o);
		} else if (disc_done && o->extended_complete_ns != 0 &&
			   now_ns() - o->extended_complete_ns >= 5000000000ULL &&
			   ((o->auth_state == OAM_AUTH_NONE && !o->peer_auth_requested) ||
			    (o->auth_state == OAM_AUTH_REQUESTED && o->ctc_set_count > 0))) {
			log_msg("OAM discovery settled 5s without explicit Auth_Success (peer_auth=%d sets=%u); marking MAC-auth service ready",
				o->peer_auth_requested ? 1 : 0, o->ctc_set_count);
			o->auth_state = OAM_AUTH_OK;
			write_status_json(o);
		}
	}
	if (o->auth_state == OAM_AUTH_OK && !o->provisioned)
		provision_services(o);
	/* Passive ONU: only emit periodic keepalive once Standard OAM discovery completed. */
	if (o->peer_info_valid && o->standard_complete &&
	    now - o->last_info_ns / 1000000ULL >= steady_interval)
		send_oam_info(o);
	if (o->last_oam_rx_ns != 0 && now_ns() - o->last_oam_rx_ns > 5000000000ULL &&
	    (o->standard_complete || o->local_stable)) {
		log_msg("OAM peer timeout; restarting discovery");
		oam_reset(o);
		o->oam_started = true;
		o->last_oam_rx_ns = now_ns();
		write_status_json(o);
	}
}

static void mpcp_tick(struct oamd *o)
{
	uint64_t now = now_ns();

	if (o->reg_req_pending && o->mpcp != MPCP_REGISTERED && now >= o->reg_req_due_ns)
		send_register_req(o);
	if (o->mpcp == MPCP_REGISTERED &&
	    (o->last_report_ns == 0 ||
	     now - o->last_report_ns >= (uint64_t)o->report_interval_ms * 1000000ULL))
		send_report(o);
}

static void handle_raw_frame(struct oamd *o, const uint8_t *frame, size_t len)
{
	uint16_t ethertype;

	if (len < ETH_HDR_LEN)
		return;
	ethertype = get_be16(frame + 12);
	if (ethertype == 0x8808) {
		handle_mpcp_frame(o, frame, len);
		return;
	}
	if (ethertype == 0x8809) {
		handle_oam_frame(o, frame, len);
		return;
	}
	if (o->loopback) {
		uint8_t copy[2048];

		if (len > sizeof(copy) || memcmp(frame + 6, o->mac, 6) == 0)
			return;
		if (memcmp(frame, o->mac, 6) != 0 && (frame[0] & 1U) == 0)
			return;
		memcpy(copy, frame, len);
		memcpy(copy, frame + 6, 6);
		memcpy(copy + 6, o->mac, 6);
		if (raw_send(o, copy, len) == 0)
			o->loopback_frames++;
	}
}

static void handle_raw_readable(struct oamd *o)
{
	unsigned int i;

	for (i = 0; i < 32; i++) {
		uint8_t buf[2048];
		struct sockaddr_ll sll;
		socklen_t slen = sizeof(sll);
		ssize_t got = recvfrom(o->raw_fd, buf, sizeof(buf), MSG_DONTWAIT,
				       (struct sockaddr *)&sll, &slen);

		if (got < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			if (errno == EINTR)
				continue;
			log_msg("recvfrom(raw): %s", strerror(errno));
			break;
		}
		if (sll.sll_pkttype == PACKET_OUTGOING)
			continue;
		handle_raw_frame(o, buf, (size_t)got);
	}
}

static bool read_carrier_changes(const char *netdev, uint32_t *out)
{
	char path[96];
	FILE *fp;
	unsigned long v = 0;
	int matched;

	if (netdev == NULL || netdev[0] == '\0')
		return false;
	snprintf(path, sizeof(path), "/sys/class/net/%s/carrier_changes", netdev);
	fp = fopen(path, "r");
	if (fp == NULL)
		return false;
	matched = fscanf(fp, "%lu", &v);
	fclose(fp);
	if (matched != 1)
		return false;
	*out = (uint32_t)v;
	return true;
}

static void poll_state_tick(struct oamd *o)
{
	uint64_t now = now_ms();
	uint32_t cc = 0;
	int previous;

	if (o->last_state_poll_ns != 0 &&
	    now - o->last_state_poll_ns < (uint64_t)o->poll_ms)
		return;
	o->last_state_poll_ns = now;
	refresh_mac(o);
	if (read_carrier_changes(o->netdev, &cc)) {
		if (o->have_carrier_changes && cc != o->last_carrier_changes &&
		    o->oam_started) {
			log_msg("carrier_changes bumped %u -> %u on %s; resetting OAM session",
				o->last_carrier_changes, cc, o->netdev);
			oam_reset(o);
		}
		o->last_carrier_changes = cc;
		o->have_carrier_changes = true;
	}
	if (!o->have_ctrl) {
		write_status_json(o);
		return;
	}
	previous = o->line_state;
	if (fetch_state(o) < 0) {
		log_msg("GET_STATE failed: %s", airoha_nl_error(&o->ctrl));
		write_status_json(o);
		return;
	}
	if (previous != o->line_state) {
		if (o->line_state == 2) {
			log_msg("line state O5/online (polled)");
			mpcp_reset(o);
		} else if (o->line_state == 0) {
			log_msg("line state down (polled)");
			mpcp_reset(o);
		} else {
			log_msg("line state %d (polled)", o->line_state);
		}
	}
	write_status_json(o);
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static void usage(FILE *out)
{
	fputs("Usage: airoha-oamd [options]\n"
	      "\n"
	      "Options:\n"
	      "  --netdev IFNAME           xPON netdev (default from GET_STATE, usually pon0)\n"
	      "  --mode 4|5|6|epon-1g|10gepon-asym|10gepon-sym\n"
	      "  --operator ctc|ieee       OAM operator mode (default ctc)\n"
	      "  --loid TEXT --password TEXT --sn HEX16 --reg-id N --vendor TEXT\n"
	      "  --auth-file PATH          Read credentials and CTC fields from 0600 file\n"
	      "  --loid-pad right|left     CTC LOID/password NUL padding (default right)\n"
	      "  --ctc-oui HEX6|XX:XX:XX   CTC organization OUI (default 111111, Huawei bc:61:4e)\n"
	      "  --oui HEX6|XX:XX:XX       Alias for --ctc-oui\n"
	      "  --ctc-versions LIST       Space/comma-separated hex list (default \"21 30\")\n"
	      "  --model TEXT              ONU model ID for CTC 0xC7/0x0001 (max 20 chars)\n"
	      "  --hardware-version TEXT   Hardware version string (max 16 chars)\n"
	      "  --software-version TEXT   Software version string (max 16 chars)\n"
	      "  --firmware-version TEXT   Firmware version string (max 16 chars)\n"
	      "  --chipset-id HEX16        8-byte CTC 0xC7/0x0003 chipset ID\n"
	      "  --ge-ports 1..8           GE port count for CTC 0xC7/0x0004 (default 4)\n"
	      "  --llid-count 1..8         LLID count (default 1)\n"
	      "  --equipment-id TEXT       CTC 3.0 equipment ID (max 20 chars)\n"
	      "  --huawei-compat 0|1       Enable Huawei 10G-EPON CTC quirks (54B SN, 00:0f:3e OUI)\n"
	      "  --force-service-ready 0|1 Mark MAC-auth lines ready immediately after discovery\n"
	      "  --region-code TEXT        Region code for 54B Huawei CTC identity block\n"
	      "  --poll-ms N               line-state polling interval (default 1000)\n"
	      "  --oam-interval-ms N       steady OAM Information interval (default 1000)\n"
	      "  --report-interval-ms N    MPCP REPORT interval (default 1000)\n"
	      "  --help --version\n", out);
}

static const char *option(int argc, char **argv, const char *name)
{
	int i;

	for (i = 1; i + 1 < argc; i++) {
		if (strcmp(argv[i], name) == 0)
			return argv[i + 1];
	}
	return NULL;
}

static bool parse_positive(const char *text, uint32_t *out)
{
	char *end = NULL;
	unsigned long value;

	if (text == NULL || *text == '\0')
		return false;
	errno = 0;
	value = strtoul(text, &end, 0);
	if (errno != 0 || end == text || *end != '\0' || value == 0 || value > 1000000UL)
		return false;
	*out = (uint32_t)value;
	return true;
}

int main(int argc, char **argv)
{
	struct oamd o;
	struct auth_config cli_auth;
	const char *value;
	uint32_t tmp;
	int i;

	umask(0077);
	memset(&o, 0, sizeof(o));
	memset(&cli_auth, 0, sizeof(cli_auth));
	o.raw_fd = -1;
	o.ctrl.fd = -1;
	o.evt.fd = -1;
	o.mode = 0; /* Read active kernel mode via GET_STATE unless --mode overrides. */
	o.poll_ms = 1000;
	o.oam_interval_ms = 1000;
	o.report_interval_ms = 1000;
	o.ctc_oui[0] = 0x11;
	o.ctc_oui[1] = 0x11;
	o.ctc_oui[2] = 0x11;
	o.ctc_versions[0] = 0x21;
	o.ctc_versions[1] = 0x30;
	o.ctc_version_count = 2;
	o.ge_ports = 4;
	o.llid_count = 1;
	o.auth.reg_id = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			usage(stdout);
			return 0;
		}
		if (strcmp(argv[i], "--version") == 0) {
			puts("airoha-oamd 1.0.0");
			return 0;
		}
	}
	/* Load --auth-file first so explicit CLI flags override file entries. */
	value = option(argc, argv, "--auth-file");
	if (value != NULL) {
		FILE *af = fopen(value, "r");

		if (af != NULL) {
			char line[256];

			while (fgets(line, sizeof(line), af) != NULL) {
				size_t len = strcspn(line, "\r\n");

				line[len] = '\0';
				if (line[0] == '#' || line[0] == '\0')
					continue;
				if (strncmp(line, "loid=", 5) == 0 &&
				    strlen(line + 5) <= AIROHA_NL_MAX_LOID_LEN) {
					snprintf(cli_auth.loid, sizeof(cli_auth.loid),
						 "%.*s", (int)(sizeof(cli_auth.loid) - 1),
						 line + 5);
					cli_auth.loid_set = true;
				} else if (strncmp(line, "password=", 9) == 0 &&
					   strlen(line + 9) <= AIROHA_NL_MAX_PASSWORD_LEN) {
					snprintf(cli_auth.password,
						 sizeof(cli_auth.password), "%.*s",
						 (int)(sizeof(cli_auth.password) - 1),
						 line + 9);
					cli_auth.password_set = true;
				} else if (strncmp(line, "vendor=", 7) == 0 &&
					   strlen(line + 7) <= AIROHA_NL_MAX_VENDOR_LEN) {
					snprintf(cli_auth.vendor, sizeof(cli_auth.vendor),
						 "%.*s", (int)(sizeof(cli_auth.vendor) - 1),
						 line + 7);
					cli_auth.vendor_set = true;
				} else if ((strncmp(line, "sn=", 3) == 0 ||
					    strncmp(line, "serial=", 7) == 0)) {
					const char *sv = (line[1] == 'n') ? line + 3 : line + 7;

					if (parse_hex_serial(sv, cli_auth.serial))
						cli_auth.serial_set = true;
				} else if (strncmp(line, "reg_id=", 7) == 0 && line[7] != '\0') {
					char *end = NULL;
					unsigned long parsed;

					errno = 0;
					parsed = strtoul(line + 7, &end, 0);
					if (errno == 0 && end != line + 7 && *end == '\0' &&
					    parsed <= 0xffffffffUL) {
						cli_auth.reg_id = (uint32_t)parsed;
						cli_auth.reg_id_set = true;
					}
				} else if (strncmp(line, "operator=", 9) == 0 ||
					   strncmp(line, "oam_operator=", 13) == 0) {
					const char *ov = line[0] == 'o' && line[1] == 'a'
								 ? line + 13
								 : line + 9;

					if (strcmp(ov, "ieee") == 0)
						o.ieee_only = true;
					else if (strcmp(ov, "ctc") == 0)
						o.ieee_only = false;
				} else if (strncmp(line, "ctc_oui=", 8) == 0 ||
					   strncmp(line, "oui=", 4) == 0) {
					const char *ov = line[0] == 'c' ? line + 8 : line + 4;

					parse_ctc_oui(ov, o.ctc_oui);
				} else if (strncmp(line, "ctc_versions=", 13) == 0 &&
					   line[13] != '\0') {
					parse_ctc_versions(line + 13, o.ctc_versions,
							   &o.ctc_version_count);
				} else if (strncmp(line, "loid_pad=", 9) == 0) {
					if (strcmp(line + 9, "left") == 0)
						o.loid_left_pad = true;
					else if (strcmp(line + 9, "right") == 0)
						o.loid_left_pad = false;
				} else if (strncmp(line, "equipment_id=", 13) == 0 &&
					   strlen(line + 13) <= CTC_EQUIPMENT_ID_LEN) {
					snprintf(o.equipment_id, sizeof(o.equipment_id),
						 "%.*s", (int)(sizeof(o.equipment_id) - 1),
						 line + 13);
				} else if ((strncmp(line, "model=", 6) == 0 ||
					    strncmp(line, "oam_model=", 10) == 0)) {
					const char *mv = line[0] == 'o' ? line + 10 : line + 6;

					if (strlen(mv) <= CTC_MODEL_LEN)
						snprintf(o.model, sizeof(o.model), "%.*s",
							 (int)(sizeof(o.model) - 1), mv);
				} else if (strncmp(line, "hardware_version=", 17) == 0 &&
					   strlen(line + 17) <= CTC_VER_STR_LEN) {
					snprintf(o.hardware_version, sizeof(o.hardware_version),
						 "%.*s", (int)(sizeof(o.hardware_version) - 1),
						 line + 17);
				} else if (strncmp(line, "software_version=", 17) == 0 &&
					   strlen(line + 17) <= CTC_VER_STR_LEN) {
					snprintf(o.software_version, sizeof(o.software_version),
						 "%.*s", (int)(sizeof(o.software_version) - 1),
						 line + 17);
				} else if (strncmp(line, "firmware_version=", 17) == 0 &&
					   strlen(line + 17) <= CTC_VER_STR_LEN) {
					snprintf(o.firmware_version, sizeof(o.firmware_version),
						 "%.*s", (int)(sizeof(o.firmware_version) - 1),
						 line + 17);
				} else if (strncmp(line, "chipset_id=", 11) == 0 &&
					   line[11] != '\0') {
					if (parse_hex_bytes(line + 11, o.chipset_id,
							    sizeof(o.chipset_id)))
						o.chipset_id_set = true;
				} else if (strncmp(line, "ge_ports=", 9) == 0) {
					parse_range_u8(line + 9, 1, 8, &o.ge_ports);
				} else if (strncmp(line, "llid_count=", 11) == 0) {
					parse_range_u8(line + 11, 1, 8, &o.llid_count);
				} else if (strncmp(line, "huawei_compat=", 14) == 0) {
					o.huawei_compat = (strcmp(line + 14, "1") == 0 ||
							   strcmp(line + 14, "true") == 0);
				} else if (strncmp(line, "force_service_ready=", 20) == 0) {
					o.force_service_ready = (strcmp(line + 20, "1") == 0 ||
								 strcmp(line + 20, "true") == 0);
				} else if (strncmp(line, "region_code=", 12) == 0 &&
					   strlen(line + 12) < sizeof(o.region_code)) {
					snprintf(o.region_code, sizeof(o.region_code), "%.*s",
						 (int)(sizeof(o.region_code) - 1), line + 12);
				} else if (strncmp(line, "auth_info=", 10) == 0 &&
					   line[10] != '\0') {
					if (parse_hex_bytes(line + 10, o.auth_info,
							    sizeof(o.auth_info)))
						o.auth_info_set = true;
				} else if (strncmp(line, "identity_block=", 15) == 0 &&
					   line[15] != '\0') {
					if (parse_hex_bytes(line + 15, o.identity_block,
							    sizeof(o.identity_block)))
						o.identity_block_set = true;
				}
			}
			fclose(af);
		}
	}
	value = option(argc, argv, "--netdev");
	if (value != NULL) {
		if (strlen(value) >= IFNAMSIZ) {
			log_msg("--netdev name is too long");
			return 2;
		}
		snprintf(o.netdev, sizeof(o.netdev), "%s", value);
	}
	value = option(argc, argv, "--mode");
	if (value != NULL) {
		if (!parse_mode(value, &o.mode)) {
			log_msg("invalid --mode %s", value);
			return 2;
		}
		o.mode_forced = true;
	}
	value = option(argc, argv, "--operator");
	if (value != NULL) {
		if (strcmp(value, "ctc") == 0) {
			o.ieee_only = false;
		} else if (strcmp(value, "ieee") == 0) {
			o.ieee_only = true;
		} else {
			log_msg("invalid --operator %s (expected ctc or ieee)", value);
			return 2;
		}
	}
	value = option(argc, argv, "--ctc-oui");
	if (value == NULL)
		value = option(argc, argv, "--oui");
	if (value != NULL && !parse_ctc_oui(value, o.ctc_oui)) {
		log_msg("invalid --ctc-oui (need 6 hex digits or XX:XX:XX)");
		return 2;
	}
	value = option(argc, argv, "--ctc-versions");
	if (value != NULL &&
	    !parse_ctc_versions(value, o.ctc_versions, &o.ctc_version_count)) {
		log_msg("invalid --ctc-versions (need space-separated hex bytes, e.g. \"21 30\")");
		return 2;
	}
	value = option(argc, argv, "--loid-pad");
	if (value != NULL) {
		if (strcmp(value, "left") == 0) {
			o.loid_left_pad = true;
		} else if (strcmp(value, "right") == 0) {
			o.loid_left_pad = false;
		} else {
			log_msg("invalid --loid-pad %s (expected right or left)", value);
			return 2;
		}
	}
	value = option(argc, argv, "--equipment-id");
	if (value != NULL) {
		if (strlen(value) > CTC_EQUIPMENT_ID_LEN) {
			log_msg("--equipment-id is too long (max %u chars)",
				CTC_EQUIPMENT_ID_LEN);
			return 2;
		}
		snprintf(o.equipment_id, sizeof(o.equipment_id), "%s", value);
	}
	value = option(argc, argv, "--huawei-compat");
	if (value != NULL)
		o.huawei_compat = (strcmp(value, "1") == 0 || strcmp(value, "true") == 0);
	value = option(argc, argv, "--force-service-ready");
	if (value != NULL)
		o.force_service_ready = (strcmp(value, "1") == 0 || strcmp(value, "true") == 0);
	value = option(argc, argv, "--region-code");
	if (value != NULL) {
		if (strlen(value) > 16) {
			log_msg("--region-code is too long (max 16 chars)");
			return 2;
		}
		snprintf(o.region_code, sizeof(o.region_code), "%s", value);
	}
	value = option(argc, argv, "--model");
	if (value != NULL) {
		if (strlen(value) > CTC_MODEL_LEN) {
			log_msg("--model is too long (max %u chars)", CTC_MODEL_LEN);
			return 2;
		}
		snprintf(o.model, sizeof(o.model), "%s", value);
	}
	value = option(argc, argv, "--hardware-version");
	if (value != NULL) {
		if (strlen(value) > CTC_VER_STR_LEN) {
			log_msg("--hardware-version is too long (max %u chars)", CTC_VER_STR_LEN);
			return 2;
		}
		snprintf(o.hardware_version, sizeof(o.hardware_version), "%s", value);
	}
	value = option(argc, argv, "--software-version");
	if (value != NULL) {
		if (strlen(value) > CTC_VER_STR_LEN) {
			log_msg("--software-version is too long (max %u chars)", CTC_VER_STR_LEN);
			return 2;
		}
		snprintf(o.software_version, sizeof(o.software_version), "%s", value);
	}
	value = option(argc, argv, "--firmware-version");
	if (value != NULL) {
		if (strlen(value) > CTC_VER_STR_LEN) {
			log_msg("--firmware-version is too long (max %u chars)", CTC_VER_STR_LEN);
			return 2;
		}
		snprintf(o.firmware_version, sizeof(o.firmware_version), "%s", value);
	}
	value = option(argc, argv, "--chipset-id");
	if (value != NULL) {
		if (!parse_hex_bytes(value, o.chipset_id, sizeof(o.chipset_id))) {
			log_msg("invalid --chipset-id (need 16 hex digits)");
			return 2;
		}
		o.chipset_id_set = true;
	}
	value = option(argc, argv, "--ge-ports");
	if (value != NULL && !parse_range_u8(value, 1, 8, &o.ge_ports)) {
		log_msg("invalid --ge-ports (expected 1..8)");
		return 2;
	}
	value = option(argc, argv, "--llid-count");
	if (value != NULL && !parse_range_u8(value, 1, 8, &o.llid_count)) {
		log_msg("invalid --llid-count (expected 1..8)");
		return 2;
	}
	value = option(argc, argv, "--loid");
	if (value != NULL) {
		if (strlen(value) > AIROHA_NL_MAX_LOID_LEN) {
			log_msg("--loid is too long");
			return 2;
		}
		snprintf(cli_auth.loid, sizeof(cli_auth.loid), "%s", value);
		cli_auth.loid_set = true;
	}
	value = option(argc, argv, "--password");
	if (value != NULL) {
		if (strlen(value) > AIROHA_NL_MAX_PASSWORD_LEN) {
			log_msg("--password is too long");
			return 2;
		}
		snprintf(cli_auth.password, sizeof(cli_auth.password), "%s", value);
		cli_auth.password_set = true;
	}
	value = option(argc, argv, "--sn");
	if (value == NULL)
		value = option(argc, argv, "--serial");
	if (value != NULL) {
		if (!parse_hex_serial(value, cli_auth.serial)) {
			log_msg("--sn must be 16 hexadecimal characters");
			return 2;
		}
		cli_auth.serial_set = true;
	}
	value = option(argc, argv, "--reg-id");
	if (value != NULL) {
		char *end = NULL;
		unsigned long parsed;

		errno = 0;
		parsed = strtoul(value, &end, 0);
		if (errno != 0 || end == value || *end != '\0' || parsed > 0xffffffffUL) {
			log_msg("invalid --reg-id %s", value);
			return 2;
		}
		cli_auth.reg_id = (uint32_t)parsed;
		cli_auth.reg_id_set = true;
	}
	value = option(argc, argv, "--vendor");
	if (value != NULL) {
		if (strlen(value) > AIROHA_NL_MAX_VENDOR_LEN) {
			log_msg("--vendor is too long");
			return 2;
		}
		snprintf(cli_auth.vendor, sizeof(cli_auth.vendor), "%s", value);
		cli_auth.vendor_set = true;
	}
	value = option(argc, argv, "--poll-ms");
	if (value != NULL && (!parse_positive(value, &tmp) || tmp < 50)) {
		log_msg("invalid --poll-ms");
		return 2;
	} else if (value != NULL) {
		o.poll_ms = (int)tmp;
	}
	value = option(argc, argv, "--oam-interval-ms");
	if (value != NULL && (!parse_positive(value, &tmp) || tmp < 50)) {
		log_msg("invalid --oam-interval-ms");
		return 2;
	} else if (value != NULL) {
		o.oam_interval_ms = (int)tmp;
	}
	value = option(argc, argv, "--report-interval-ms");
	if (value != NULL && (!parse_positive(value, &tmp) || tmp < 50)) {
		log_msg("invalid --report-interval-ms");
		return 2;
	} else if (value != NULL) {
		o.report_interval_ms = (int)tmp;
	}

	if (airoha_nl_open(&o.ctrl) < 0) {
		log_msg("netlink open failed: %s", airoha_nl_error(&o.ctrl));
		return 1;
	}
	o.have_ctrl = true;
	if (airoha_nl_resolve_family(&o.ctrl, AIROHA_NL_XPON_FAMILY, &o.xpon_family) < 0) {
		log_msg("resolve %s failed: %s", AIROHA_NL_XPON_FAMILY,
			airoha_nl_error(&o.ctrl));
		airoha_nl_close(&o.ctrl);
		return 1;
	}
	if (fetch_state(&o) < 0) {
		log_msg("GET_STATE failed: %s", airoha_nl_error(&o.ctrl));
		if (o.netdev[0] == '\0') {
			log_msg("no --netdev supplied and xPON state has no netdev");
			airoha_nl_close(&o.ctrl);
			return 1;
		}
	}
	if (o.netdev[0] == '\0') {
		log_msg("xPON state did not report a netdev; use --netdev");
		airoha_nl_close(&o.ctrl);
		return 1;
	}
	if (!o.mode_forced && o.mode >= 0 && o.mode <= 3) {
		log_msg("xPON mode is %d (not EPON/10G-EPON); exiting idle cleanly", o.mode);
		airoha_nl_close(&o.ctrl);
		return 0;
	}
	if (o.mode != 4 && o.mode != 5 && o.mode != 6) {
		log_msg("unsupported PON mode %d (expected 10G-EPON asymmetric/symmetric or 1G-EPON)", o.mode);
		airoha_nl_close(&o.ctrl);
		return 1;
	}
	if (fetch_auth(&o) < 0)
		log_msg("warning: GET_AUTH failed: %s", airoha_nl_error(&o.ctrl));
	/* Explicit CLI values override credentials fetched from the driver. */
	if (cli_auth.loid_set) {
		memcpy(o.auth.loid, cli_auth.loid, sizeof(o.auth.loid));
		o.auth.loid_set = true;
	}
	if (cli_auth.password_set) {
		memcpy(o.auth.password, cli_auth.password, sizeof(o.auth.password));
		o.auth.password_set = true;
	}
	if (cli_auth.serial_set) {
		memcpy(o.auth.serial, cli_auth.serial, sizeof(o.auth.serial));
		o.auth.serial_set = true;
	}
	if (cli_auth.reg_id_set) {
		o.auth.reg_id = cli_auth.reg_id;
		o.auth.reg_id_set = true;
	}
	if (cli_auth.vendor_set) {
		memcpy(o.auth.vendor, cli_auth.vendor, sizeof(o.auth.vendor));
		o.auth.vendor_set = true;
	}

	if (open_raw_socket(&o) < 0) {
		airoha_nl_close(&o.ctrl);
		return 1;
	}
	if (airoha_nl_open(&o.evt) == 0) {
		uint32_t group_id;
		uint16_t event_family;

		if (airoha_nl_resolve_family(&o.evt, AIROHA_NL_XPON_FAMILY, &event_family) == 0 &&
		    airoha_nl_resolve_group(&o.evt, AIROHA_NL_XPON_FAMILY,
					    AIROHA_NL_EVENTS_GROUP, &group_id) == 0 &&
		    airoha_nl_join_group(&o.evt, group_id) == 0) {
			o.have_evt = true;
		} else {
			log_msg("event group unavailable (%s); using state polling",
				airoha_nl_error(&o.evt));
			airoha_nl_close(&o.evt);
		}
	}
	srand((unsigned int)(time(NULL) ^ (unsigned int)getpid()));
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	log_msg("started: netdev=%s mode=%s operator=%s CTC OUI %02x:%02x:%02x profile-lo=%s",
		o.netdev, mode_name(o.mode), o.ieee_only ? "ieee" : "ctc",
		o.ctc_oui[0], o.ctc_oui[1], o.ctc_oui[2],
		o.auth.loid[0] != '\0' ? "configured" : "empty");
	mpcp_reset(&o);
	o.active_ctc_version = highest_ctc_version(&o, 0);
	write_status_json(&o);
	if (o.line_state == 2)
		log_msg("xPON state reports O5/online; awaiting MPCP discovery windows");

	while (!g_stop) {
		struct pollfd fds[2];
		nfds_t nfds = 0;
		int rc;

		fds[nfds].fd = o.raw_fd;
		fds[nfds].events = POLLIN;
		fds[nfds].revents = 0;
		nfds++;
		if (o.have_evt) {
			fds[nfds].fd = o.evt.fd;
			fds[nfds].events = POLLIN;
			fds[nfds].revents = 0;
			nfds++;
		}
		rc = poll(fds, nfds, 100);
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			log_msg("poll: %s", strerror(errno));
			break;
		}
		if (fds[0].revents & POLLIN)
			handle_raw_readable(&o);
		if (o.have_evt && (fds[1].revents & POLLIN)) {
			int dispatched = 0;

			if (airoha_nl_recv_dispatch(&o.evt, 0, event_cb, &o, &dispatched) < 0)
				log_msg("event receive failed: %s", airoha_nl_error(&o.evt));
		}
		poll_state_tick(&o);
		mpcp_tick(&o);
		oam_tick(&o);
	}

	unlink(OAM_STATUS_PATH);
	if (o.raw_fd >= 0)
		close(o.raw_fd);
	if (o.have_ctrl)
		airoha_nl_close(&o.ctrl);
	if (o.have_evt)
		airoha_nl_close(&o.evt);
	return 0;
}
