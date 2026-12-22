// SPDX-License-Identifier: GPL-2.0-only
/*
 * Generic Netlink family "airoha_xpon" -- ABI v1.
 *
 * Layout rule (agreed with userspace and documented by the lead):
 *   - success replies contain only xpon-specific top-level attributes;
 *   - the common airoha_nl_common_attr enum is NOT mixed in, because its
 *     numeric ids collide with the xpon enum (1/2/3);
 *   - errors set extack text and return -errno, so the netlink core emits
 *     NLMSG_ERROR with the error code and extack attributes.
 *
 * Handlers:
 *   GET_STATE, SET_MODE, SET_AUTH, GET_AUTH, GET_TCONTS, GET_STATS,
 *   SET_TX_DISABLE, GET_BOSA, PLOAM_KEY_ROTATE, EVENT
 * plus the "events" multicast group.
 */
#include <linux/module.h>
#include <linux/netlink.h>
#include <net/genetlink.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/etherdevice.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include "airoha_xpon.h"

#define XPON_MCGRP_EVENTS 0

static struct genl_family airoha_xpon_family;

static const struct nla_policy airoha_xpon_policy[AIROHA_XPON_A_MAX + 1] = {
	[AIROHA_XPON_A_MODE] = { .type = NLA_U32 },
	[AIROHA_XPON_A_LOID] = { .type = NLA_NUL_STRING,
				  .len = AIROHA_NL_MAX_LOID_LEN },
	[AIROHA_XPON_A_PASSWORD] = { .type = NLA_NUL_STRING,
				     .len = AIROHA_NL_MAX_PASSWORD_LEN },
	[AIROHA_XPON_A_SERIAL_NUMBER] = { .type = NLA_BINARY,
					  .len = AIROHA_NL_SERIAL_NUMBER_LEN },
	[AIROHA_XPON_A_REG_ID] = { .type = NLA_U32 },
	[AIROHA_XPON_A_VENDOR] = { .type = NLA_NUL_STRING,
				   .len = AIROHA_NL_MAX_VENDOR_LEN },
	[AIROHA_XPON_A_TCONT] = { .type = NLA_U32 },
	[AIROHA_XPON_A_GEM_OR_LLID] = { .type = NLA_U32 },
	[AIROHA_XPON_A_OUTER_VID] = { .type = NLA_U32 },
	[AIROHA_XPON_A_TCONT_VALID] = { .type = NLA_U8 },
	[AIROHA_XPON_A_TX_DISABLE] = { .type = NLA_U8 },
	[AIROHA_XPON_A_KEY_SLOT] = { .type = NLA_U32 },
	[AIROHA_XPON_A_EVENT] = { .type = NLA_U32 },
	[AIROHA_XPON_A_ALLOC_ID] = { .type = NLA_U32 },
	[AIROHA_XPON_A_OMCI_GEM] = { .type = NLA_U32 },
	[AIROHA_XPON_A_SUPPORTED_MODES] = { .type = NLA_U32 },
	[AIROHA_XPON_A_PLOAM_PASSWORD] = { .type = NLA_BINARY,
					   .len = AIROHA_NL_PLOAM_PASSWORD_LEN },
	[AIROHA_XPON_A_REG_ID_BYTES] = { .type = NLA_BINARY,
					 .len = AIROHA_NL_REG_ID_LEN },
	[AIROHA_XPON_A_ONU_MAC] = { .type = NLA_BINARY,
				    .len = AIROHA_NL_MAC_LEN },
	[AIROHA_XPON_A_FACTORY_MAC] = { .type = NLA_BINARY,
					.len = AIROHA_NL_MAC_LEN },
	[AIROHA_XPON_A_ONU_MAC_OVERRIDE] = { .type = NLA_U8 },
	[AIROHA_XPON_A_RX_POWER_01UW] = { .type = NLA_U32 },
	[AIROHA_XPON_A_TX_POWER_01UW] = { .type = NLA_U32 },
};

static const struct genl_multicast_group airoha_xpon_mcgrps[] = {
	[XPON_MCGRP_EVENTS] = { .name = AIROHA_NL_EVENTS_GROUP },
};

static void xpon_nl_errno(struct genl_info *info, int ret)
{
	switch (ret) {
	case -EINVAL:
		NL_SET_ERR_MSG(info->extack, "invalid argument");
		break;
	case -ENODEV:
		NL_SET_ERR_MSG(info->extack, "xPON device or provider not present");
		break;
	case -EOPNOTSUPP:
		NL_SET_ERR_MSG(info->extack, "operation not supported in the active mode");
		break;
	case -EAGAIN:
		NL_SET_ERR_MSG(info->extack, "operation not ready (calibration or sync pending)");
		break;
	case -ETIMEDOUT:
		NL_SET_ERR_MSG(info->extack, "hardware timeout");
		break;
	case -ENOSPC:
		NL_SET_ERR_MSG(info->extack, "no free resource (T-CONT table full)");
		break;
	case -EIO:
		NL_SET_ERR_MSG(info->extack, "hardware did not accept the request");
		break;
	case -ENOENT:
		NL_SET_ERR_MSG(info->extack, "object not found");
		break;
	case -ENETDOWN:
		NL_SET_ERR_MSG(info->extack, "PON interface is down");
		break;
	default:
		NL_SET_ERR_MSG(info->extack, "request failed");
		break;
	}
}

static struct sk_buff *xpon_msg_new(struct genl_info *info, u8 cmd, void **hdr)
{
	struct sk_buff *msg;

	msg = genlmsg_new(NLMSG_GOODSIZE, GFP_KERNEL);
	if (!msg)
		return NULL;
	*hdr = genlmsg_put(msg, info->snd_portid, info->snd_seq,
			   &airoha_xpon_family, 0, cmd);
	if (!*hdr) {
		nlmsg_free(msg);
		return NULL;
	}
	return msg;
}

static int xpon_msg_finish(struct genl_info *info, struct sk_buff *msg,
			   void *hdr)
{
	int ret;

	genlmsg_end(msg, hdr);
	ret = genlmsg_reply(msg, info);
	if (ret)
		nlmsg_free(msg);
	return ret;
}

static int xpon_nl_get_state(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_state_snapshot st;
	struct airoha_bosa_telemetry bt;
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u8 txd = 1;
	int ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	xpon_state_get(p, &st);
	if (xpon_bosa_telemetry(p, &bt) == 0)
		txd = bt.tx_disable ? 1 : 0;
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_GET_STATE, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_MODE, st.mode) ||
	    nla_put_u32(msg, AIROHA_XPON_A_LINE_STATE, st.line_state) ||
	    nla_put_u32(msg, AIROHA_XPON_A_PLOAM_STATE, st.ploam_state) ||
	    nla_put_string(msg, AIROHA_XPON_A_NETDEV, st.netdev) ||
	    nla_put_u8(msg, AIROHA_XPON_A_TX_DISABLE, txd) ||
	    nla_put_u32(msg, AIROHA_XPON_A_SUPPORTED_MODES, st.supported_modes)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_set_mode(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u32 mode;
	int ret;

	if (!info->attrs[AIROHA_XPON_A_MODE]) {
		NL_SET_ERR_MSG(info->extack, "missing MODE attribute");
		return -EINVAL;
	}
	mode = nla_get_u32(info->attrs[AIROHA_XPON_A_MODE]);
	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_set_mode(p, mode);
	airoha_xpon_dev_release();
	if (ret) {
		if (ret == -EOPNOTSUPP)
			NL_SET_ERR_MSG(info->extack,
				       "line mode not supported by optical frontend");
		else
			xpon_nl_errno(info, ret);
		return ret;
	}
	msg = xpon_msg_new(info, AIROHA_XPON_CMD_SET_MODE, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_MODE, mode)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	return xpon_msg_finish(info, msg, hdr);
}

static int xpon_nl_set_auth(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_auth_update upd = { 0 };
	struct airoha_xpon_auth_snapshot out;
	char loid[AIROHA_NL_MAX_LOID_LEN + 1] = { 0 };
	char password[AIROHA_NL_MAX_PASSWORD_LEN + 1] = { 0 };
	char vendor[AIROHA_NL_MAX_VENDOR_LEN + 1] = { 0 };
	u8 ploam_pw[AIROHA_NL_PLOAM_PASSWORD_LEN] = { 0 };
	u8 reg_id_bytes[AIROHA_NL_REG_ID_LEN] = { 0 };
	u8 serial[AIROHA_NL_SERIAL_NUMBER_LEN] = { 0 };
	u8 onu_mac[AIROHA_NL_MAC_LEN] = { 0 };
	bool any = false;
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	int ret;

	if (info->attrs[AIROHA_XPON_A_LOID]) {
		nla_strscpy(loid, info->attrs[AIROHA_XPON_A_LOID],
			    sizeof(loid));
		upd.loid = loid;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_PASSWORD]) {
		nla_strscpy(password, info->attrs[AIROHA_XPON_A_PASSWORD],
			    sizeof(password));
		upd.password = password;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_PLOAM_PASSWORD]) {
		struct nlattr *a = info->attrs[AIROHA_XPON_A_PLOAM_PASSWORD];
		int len = nla_len(a);

		if (len < 0 || len > (int)AIROHA_NL_PLOAM_PASSWORD_LEN) {
			NL_SET_ERR_MSG(info->extack,
				       "PLOAM_PASSWORD must be 0..10 bytes");
			return -EINVAL;
		}
		if (len > 0)
			nla_memcpy(ploam_pw, a, len);
		upd.ploam_password = ploam_pw;
		upd.ploam_password_len = (size_t)len;
		upd.have_ploam_password = true;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_REG_ID_BYTES]) {
		struct nlattr *a = info->attrs[AIROHA_XPON_A_REG_ID_BYTES];
		int len = nla_len(a);

		if (len < 0 || len > (int)AIROHA_NL_REG_ID_LEN) {
			NL_SET_ERR_MSG(info->extack,
				       "REG_ID_BYTES must be 0..36 bytes");
			return -EINVAL;
		}
		if (len > 0)
			nla_memcpy(reg_id_bytes, a, len);
		upd.reg_id_bytes = reg_id_bytes;
		upd.reg_id_len = (size_t)len;
		upd.have_reg_id_bytes = true;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_SERIAL_NUMBER]) {
		struct nlattr *a = info->attrs[AIROHA_XPON_A_SERIAL_NUMBER];

		if (nla_len(a) != AIROHA_NL_SERIAL_NUMBER_LEN) {
			NL_SET_ERR_MSG(info->extack,
				       "SERIAL_NUMBER must be exactly 8 bytes");
			return -EINVAL;
		}
		nla_memcpy(serial, a, sizeof(serial));
		upd.serial = serial;
		upd.serial_len = sizeof(serial);
		upd.have_serial = true;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_REG_ID]) {
		upd.reg_id = nla_get_u32(info->attrs[AIROHA_XPON_A_REG_ID]);
		upd.have_reg_id = true;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_VENDOR]) {
		nla_strscpy(vendor, info->attrs[AIROHA_XPON_A_VENDOR],
			    sizeof(vendor));
		upd.vendor = vendor;
		any = true;
	}
	if (info->attrs[AIROHA_XPON_A_ONU_MAC]) {
		struct nlattr *a = info->attrs[AIROHA_XPON_A_ONU_MAC];

		if (nla_len(a) != AIROHA_NL_MAC_LEN) {
			NL_SET_ERR_MSG(info->extack,
				       "ONU_MAC must be exactly 6 bytes");
			return -EINVAL;
		}
		nla_memcpy(onu_mac, a, sizeof(onu_mac));
		if (!is_zero_ether_addr(onu_mac) &&
		    !is_valid_ether_addr(onu_mac)) {
			NL_SET_ERR_MSG(info->extack,
				       "ONU_MAC must be a valid unicast MAC or all-zeros to reset");
			return -EINVAL;
		}
		upd.onu_mac = onu_mac;
		upd.have_onu_mac = true;
		any = true;
	}
	if (!any) {
		NL_SET_ERR_MSG(info->extack, "no authentication attributes supplied");
		return -EINVAL;
	}

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_auth_set(p, &upd);
	if (ret) {
		airoha_xpon_dev_release();
		xpon_nl_errno(info, ret);
		return ret;
	}
	xpon_auth_get(p, &out);
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_SET_AUTH, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u8(msg, AIROHA_XPON_A_AUTH_VALID, out.valid)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_get_auth(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_auth_snapshot out;
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	int ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	xpon_auth_get(p, &out);
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_GET_AUTH, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_string(msg, AIROHA_XPON_A_LOID, out.loid) ||
	    nla_put_string(msg, AIROHA_XPON_A_PASSWORD, out.password) ||
	    nla_put(msg, AIROHA_XPON_A_PLOAM_PASSWORD, out.ploam_password_len,
		    out.ploam_password) ||
	    nla_put(msg, AIROHA_XPON_A_REG_ID_BYTES, out.reg_id_len,
		    out.reg_id_bytes) ||
	    nla_put(msg, AIROHA_XPON_A_SERIAL_NUMBER, sizeof(out.serial),
		    out.serial) ||
	    nla_put_u32(msg, AIROHA_XPON_A_REG_ID, out.reg_id) ||
	    nla_put_string(msg, AIROHA_XPON_A_VENDOR, out.vendor) ||
	    nla_put(msg, AIROHA_XPON_A_ONU_MAC, sizeof(out.onu_mac),
		    out.onu_mac) ||
	    nla_put(msg, AIROHA_XPON_A_FACTORY_MAC, sizeof(out.factory_mac),
		    out.factory_mac) ||
	    nla_put_u8(msg, AIROHA_XPON_A_ONU_MAC_OVERRIDE,
		       out.onu_mac_override) ||
	    nla_put_u8(msg, AIROHA_XPON_A_AUTH_VALID, out.valid)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_get_tconts(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_tcont_snapshot t[32];
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	int i, ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	xpon_tconts_get(p, t);
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_GET_TCONTS, &hdr);
	if (!msg)
		return -ENOMEM;
	for (i = 0; i < 32; i++) {
		if (nla_put_u32(msg, AIROHA_XPON_A_TCONT, t[i].channel) ||
		    nla_put_u32(msg, AIROHA_XPON_A_GEM_OR_LLID,
				t[i].gem_or_llid) ||
		    nla_put_u32(msg, AIROHA_XPON_A_OUTER_VID, t[i].outer_vid) ||
		    nla_put_u8(msg, AIROHA_XPON_A_TCONT_VALID, t[i].valid)) {
			nlmsg_free(msg);
			return -EMSGSIZE;
		}
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_get_stats(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_stats_snapshot st;
	struct airoha_xpon_state_snapshot state;
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	int ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	xpon_stats_get(p, &st);
	xpon_state_get(p, &state);
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_GET_STATS, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_LINE_STATE, state.line_state) ||
	    nla_put(msg, AIROHA_XPON_A_TX_PACKETS, sizeof(st.tx_packets),
		    &st.tx_packets) ||
	    nla_put(msg, AIROHA_XPON_A_TX_BYTES, sizeof(st.tx_bytes),
		    &st.tx_bytes) ||
	    nla_put(msg, AIROHA_XPON_A_RX_PACKETS, sizeof(st.rx_packets),
		    &st.rx_packets) ||
	    nla_put(msg, AIROHA_XPON_A_RX_BYTES, sizeof(st.rx_bytes),
		    &st.rx_bytes)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_set_tx_disable(struct sk_buff *skb,
				  struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u8 disable;
	int ret;

	if (!info->attrs[AIROHA_XPON_A_TX_DISABLE]) {
		NL_SET_ERR_MSG(info->extack, "missing TX_DISABLE attribute");
		return -EINVAL;
	}
	disable = nla_get_u8(info->attrs[AIROHA_XPON_A_TX_DISABLE]);
	if (disable > 1) {
		NL_SET_ERR_MSG(info->extack, "TX_DISABLE must be 0 or 1");
		return -EINVAL;
	}
	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_bosa_set_tx_disable(p, disable != 0);
	airoha_xpon_dev_release();
	if (ret) {
		xpon_nl_errno(info, ret);
		return ret;
	}
	msg = xpon_msg_new(info, AIROHA_XPON_CMD_SET_TX_DISABLE, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u8(msg, AIROHA_XPON_A_TX_DISABLE, disable)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	return xpon_msg_finish(info, msg, hdr);
}

static int xpon_nl_get_bosa(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_bosa_telemetry bt;
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	u32 tx_01uw = 0, rx_01uw = 0;
	void *hdr;
	int ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_bosa_telemetry_01uw(p, &bt, &tx_01uw, &rx_01uw);
	airoha_xpon_dev_release();
	if (ret) {
		xpon_nl_errno(info, ret);
		return ret;
	}

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_GET_BOSA, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_string(msg, AIROHA_XPON_A_BOSA_VENDOR, bt.vendor) ||
	    nla_put_s32(msg, AIROHA_XPON_A_TEMPERATURE_MC, bt.temperature_mc) ||
	    nla_put_u32(msg, AIROHA_XPON_A_VOLTAGE_MV, bt.voltage_mv) ||
	    nla_put_u32(msg, AIROHA_XPON_A_BIAS_UA, bt.bias_ua) ||
	    nla_put_u32(msg, AIROHA_XPON_A_TX_POWER_UW, bt.tx_power_uw) ||
	    nla_put_u32(msg, AIROHA_XPON_A_RX_POWER_UW, bt.rx_power_uw) ||
	    nla_put_u32(msg, AIROHA_XPON_A_TX_POWER_01UW, tx_01uw) ||
	    nla_put_u32(msg, AIROHA_XPON_A_RX_POWER_01UW, rx_01uw) ||
	    nla_put_u8(msg, AIROHA_XPON_A_TX_DISABLE, bt.tx_disable ? 1 : 0)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_ploam_key_rotate(struct sk_buff *skb,
				    struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u32 req = (u32)-1, slot = 0;
	int ret;

	if (info->attrs[AIROHA_XPON_A_KEY_SLOT])
		req = nla_get_u32(info->attrs[AIROHA_XPON_A_KEY_SLOT]);
	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_key_rotate(p, req, &slot);
	airoha_xpon_dev_release();
	if (ret) {
		xpon_nl_errno(info, ret);
		return ret;
	}
	msg = xpon_msg_new(info, AIROHA_XPON_CMD_PLOAM_KEY_ROTATE, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_KEY_SLOT, slot)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	return xpon_msg_finish(info, msg, hdr);
}

static int xpon_nl_event(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u32 event;
	int ret;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	if (info->attrs[AIROHA_XPON_A_EVENT]) {
		event = nla_get_u32(info->attrs[AIROHA_XPON_A_EVENT]);
		if (event < AIROHA_XPON_EVENT_LINE_UP ||
		    event > AIROHA_XPON_EVENT_KEY_ROTATED) {
			airoha_xpon_dev_release();
			NL_SET_ERR_MSG(info->extack, "unknown event id");
			return -EINVAL;
		}
		xpon_netlink_event(p, event, 0, 0);
	} else {
		event = READ_ONCE(p->last_event);
	}
	airoha_xpon_dev_release();

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_EVENT, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_EVENT, event)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	ret = xpon_msg_finish(info, msg, hdr);
	return ret;
}

static int xpon_nl_set_tcont(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u32 ch, alloc_id = 0, gem = 0, vid = 0;
	u8 valid = 1;
	int ret;

	if (!info->attrs[AIROHA_XPON_A_TCONT]) {
		NL_SET_ERR_MSG(info->extack, "missing AIROHA_XPON_A_TCONT");
		return -EINVAL;
	}
	ch = nla_get_u32(info->attrs[AIROHA_XPON_A_TCONT]);
	if (ch >= 32U) {
		NL_SET_ERR_MSG(info->extack, "TCONT channel out of range (0..31)");
		return -EINVAL;
	}
	if (info->attrs[AIROHA_XPON_A_TCONT_VALID])
		valid = nla_get_u8(info->attrs[AIROHA_XPON_A_TCONT_VALID]) ? 1 : 0;
	if (info->attrs[AIROHA_XPON_A_GEM_OR_LLID])
		gem = nla_get_u32(info->attrs[AIROHA_XPON_A_GEM_OR_LLID]);
	if (info->attrs[AIROHA_XPON_A_ALLOC_ID])
		alloc_id = nla_get_u32(info->attrs[AIROHA_XPON_A_ALLOC_ID]);
	else
		alloc_id = gem;
	if (info->attrs[AIROHA_XPON_A_OUTER_VID])
		vid = nla_get_u32(info->attrs[AIROHA_XPON_A_OUTER_VID]);
	if (gem > 0xffffU || alloc_id > 0xffffU || vid > 0x0fffU)
		return -EINVAL;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_tcont_bind(p, (u8)ch, (u16)alloc_id, (u16)gem, (u16)vid,
			      valid != 0);
	airoha_xpon_dev_release();
	if (ret) {
		xpon_nl_errno(info, ret);
		return ret;
	}

	msg = xpon_msg_new(info, AIROHA_XPON_CMD_SET_TCONT, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_TCONT, ch) ||
	    nla_put_u32(msg, AIROHA_XPON_A_GEM_OR_LLID, gem) ||
	    nla_put_u8(msg, AIROHA_XPON_A_TCONT_VALID, valid)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	return xpon_msg_finish(info, msg, hdr);
}

static int xpon_nl_set_omci_gem(struct sk_buff *skb, struct genl_info *info)
{
	struct airoha_xpon_dev *p;
	struct sk_buff *msg;
	void *hdr;
	u32 gem;
	int ret;

	if (!info->attrs[AIROHA_XPON_A_OMCI_GEM]) {
		NL_SET_ERR_MSG(info->extack, "missing AIROHA_XPON_A_OMCI_GEM");
		return -EINVAL;
	}
	gem = nla_get_u32(info->attrs[AIROHA_XPON_A_OMCI_GEM]);
	if (gem >= 4096U)
		return -EINVAL;

	p = airoha_xpon_dev_acquire();
	if (!p) {
		airoha_xpon_dev_release();
		NL_SET_ERR_MSG(info->extack, "xPON device not present");
		return -ENODEV;
	}
	ret = xpon_omci_gem_set(p, (u16)gem);
	airoha_xpon_dev_release();
	if (ret) {
		xpon_nl_errno(info, ret);
		return ret;
	}
	msg = xpon_msg_new(info, AIROHA_XPON_CMD_SET_OMCI_GEM, &hdr);
	if (!msg)
		return -ENOMEM;
	if (nla_put_u32(msg, AIROHA_XPON_A_OMCI_GEM, gem)) {
		nlmsg_free(msg);
		return -EMSGSIZE;
	}
	return xpon_msg_finish(info, msg, hdr);
}

static const struct genl_ops airoha_xpon_genl_ops[] = {
	{
		.cmd = AIROHA_XPON_CMD_GET_STATE,
		.doit = xpon_nl_get_state,
	},
	{
		.cmd = AIROHA_XPON_CMD_SET_MODE,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_set_mode,
	},
	{
		.cmd = AIROHA_XPON_CMD_SET_AUTH,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_set_auth,
	},
	{
		.cmd = AIROHA_XPON_CMD_GET_AUTH,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_get_auth,
	},
	{
		.cmd = AIROHA_XPON_CMD_GET_TCONTS,
		.doit = xpon_nl_get_tconts,
	},
	{
		.cmd = AIROHA_XPON_CMD_GET_STATS,
		.doit = xpon_nl_get_stats,
	},
	{
		.cmd = AIROHA_XPON_CMD_SET_TX_DISABLE,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_set_tx_disable,
	},
	{
		.cmd = AIROHA_XPON_CMD_GET_BOSA,
		.doit = xpon_nl_get_bosa,
	},
	{
		.cmd = AIROHA_XPON_CMD_PLOAM_KEY_ROTATE,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_ploam_key_rotate,
	},
	{
		.cmd = AIROHA_XPON_CMD_EVENT,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_event,
	},
	{
		.cmd = AIROHA_XPON_CMD_SET_TCONT,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_set_tcont,
	},
	{
		.cmd = AIROHA_XPON_CMD_SET_OMCI_GEM,
		.flags = GENL_ADMIN_PERM,
		.doit = xpon_nl_set_omci_gem,
	},
};

static struct genl_family airoha_xpon_family = {
	.name = AIROHA_NL_XPON_FAMILY,
	.version = AIROHA_NL_VERSION,
	.maxattr = AIROHA_XPON_A_MAX,
	.policy = airoha_xpon_policy,
	.module = THIS_MODULE,
	.ops = airoha_xpon_genl_ops,
	.n_ops = ARRAY_SIZE(airoha_xpon_genl_ops),
	.mcgrps = airoha_xpon_mcgrps,
	.n_mcgrps = ARRAY_SIZE(airoha_xpon_mcgrps),
};

void xpon_netlink_event(struct airoha_xpon_dev *p, u32 event, u32 object,
			u32 value)
{
	struct sk_buff *msg;
	void *hdr;

	if (p)
		WRITE_ONCE(p->last_event, event);

	msg = genlmsg_new(NLMSG_GOODSIZE, GFP_ATOMIC);
	if (!msg)
		return;
	hdr = genlmsg_put(msg, 0, 0, &airoha_xpon_family, 0,
			  AIROHA_XPON_CMD_EVENT);
	if (!hdr) {
		nlmsg_free(msg);
		return;
	}
	if (nla_put_u32(msg, AIROHA_XPON_A_EVENT, event))
		goto err;
	switch (event) {
	case AIROHA_XPON_EVENT_LINE_UP:
		if (nla_put_u32(msg, AIROHA_XPON_A_LINE_STATE, 2))
			goto err;
		break;
	case AIROHA_XPON_EVENT_LINE_DOWN:
		if (nla_put_u32(msg, AIROHA_XPON_A_LINE_STATE, 0))
			goto err;
		break;
	case AIROHA_XPON_EVENT_TCONT_RETIRED:
		if (nla_put_u32(msg, AIROHA_XPON_A_TCONT, object) ||
		    nla_put_u32(msg, AIROHA_XPON_A_GEM_OR_LLID, value))
			goto err;
		break;
	case AIROHA_XPON_EVENT_KEY_ROTATED:
		if (nla_put_u32(msg, AIROHA_XPON_A_KEY_SLOT, object))
			goto err;
		break;
	default:
		break;
	}
	genlmsg_end(msg, hdr);
	genlmsg_multicast(&airoha_xpon_family, msg, 0, XPON_MCGRP_EVENTS,
			  GFP_ATOMIC);
	return;

err:
	nlmsg_free(msg);
}

int xpon_netlink_register(void)
{
	return genl_register_family(&airoha_xpon_family);
}

void xpon_netlink_unregister(void)
{
	genl_unregister_family(&airoha_xpon_family);
}
