// SPDX-License-Identifier: GPL-2.0-only
/* Explicit one-device, one-routed-pair kernel interlock. Root controller
 * separately verifies the fw4 gate and pre-existing accelerated flows.
 * No global offload operation or automatic arm. */
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/rtnetlink.h>
#include <net/net_namespace.h>
#include "airoha-dpi.h"
#include "dpi_native_pair.h"
#include "dpi_native_gate.h"

static char lan_name[IFNAMSIZ], wan_name[IFNAMSIZ];
static char owner_text[18], owner_txid[33];
module_param_string(ponwrt_lan, lan_name, sizeof(lan_name), 0444);
module_param_string(ponwrt_wan, wan_name, sizeof(wan_name), 0444);
module_param_string(ponwrt_owner_mac, owner_text, sizeof(owner_text), 0400);
module_param_string(ponwrt_txid, owner_txid, sizeof(owner_txid), 0400);
MODULE_PARM_DESC(ponwrt_lan, "Required exact LAN routed interface");
MODULE_PARM_DESC(ponwrt_wan, "Required exact WAN routed interface");
MODULE_PARM_DESC(ponwrt_owner_mac, "Required explicit unicast managed-device MAC");
MODULE_PARM_DESC(ponwrt_txid, "Required controller-generated transaction ID");

DEFINE_MUTEX(dpi_native_control_lock);
static int lan_index, wan_index;
static u8 owner_mac[ETH_ALEN];
static bool ready, armed;
static atomic64_t identity_misses = ATOMIC64_INIT(0);

bool dpi_native_pair_ready(void)
{
	return smp_load_acquire(&ready);
}

bool dpi_native_armed(void)
{
	return smp_load_acquire(&armed);
}

static int native_netdev_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	const struct net_device *dev = netdev_notifier_info_to_dev(ptr);

	if (!dpi_native_pair_ready() || !net_eq(dev_net(dev), &init_net))
		return NOTIFY_DONE;
	if (dev->ifindex != READ_ONCE(lan_index) && dev->ifindex != READ_ONCE(wan_index))
		return NOTIFY_DONE;
	if (event == NETDEV_GOING_DOWN || event == NETDEV_CHANGENAME ||
	    event == NETDEV_UNREGISTER)
		smp_store_release(&ready, false);
	/* Never auto-rearm or rebind, including on NETDEV_UP. */
	return NOTIFY_DONE;
}
static struct notifier_block native_nb = { .notifier_call = native_netdev_event };

int dpi_native_pair_init(void)
{
	struct net_device *lan, *wan;
	int ret;

	if ((!dpi_scope_count(false) && !dpi_scope_count(true)) ||
	    !lan_name[0] || !wan_name[0] || !strcmp(lan_name, wan_name) ||
	    strlen(owner_text) != 17 || !mac_pton(owner_text, owner_mac) ||
	    !is_valid_ether_addr(owner_mac) || !native_gate_token(owner_txid))
		return -EINVAL;
	ret = register_netdevice_notifier_net(&init_net, &native_nb);
	if (ret)
		return ret;
	rtnl_lock();
	lan = __dev_get_by_name(&init_net, lan_name);
	wan = __dev_get_by_name(&init_net, wan_name);
	if (!lan || !wan || lan == wan || !netif_running(lan) || !netif_running(wan) ||
	    (lan->flags & IFF_LOOPBACK) || (wan->flags & IFF_LOOPBACK) ||
	    lan->addr_len != ETH_ALEN) {
		ret = -ENODEV;
	} else {
		WRITE_ONCE(lan_index, lan->ifindex);
		WRITE_ONCE(wan_index, wan->ifindex);
		smp_store_release(&ready, true);
	}
	rtnl_unlock();
	if (ret)
		unregister_netdevice_notifier_net(&init_net, &native_nb);
	return ret;
}

void dpi_native_pair_exit(void)
{
	smp_store_release(&armed, false);
	smp_store_release(&ready, false);
	unregister_netdevice_notifier_net(&init_net, &native_nb);
}

int dpi_native_arm(const char *txid, bool arm)
{
	lockdep_assert_held(&dpi_native_control_lock);
	if (!native_gate_token(txid) || strcmp(txid, owner_txid))
		return -EPERM;
	if (arm && !dpi_native_pair_ready())
		return -ENODEV;
	smp_store_release(&armed, arm);
	/* No policy mutation may follow disarm while an old hook is running. */
	if (!arm)
		synchronize_net();
	return 0;
}

int dpi_native_direction(const struct nf_hook_state *state)
{
	int d;
	if (!state || !state->in || !state->out ||
	    !net_eq(state->net, &init_net) ||
	    !net_eq(dev_net(state->in), &init_net) || !net_eq(dev_net(state->out), &init_net))
		return -1;
	d = native_gate_direction(dpi_native_pair_ready(), READ_ONCE(lan_index),
				  READ_ONCE(wan_index), state->in->ifindex, state->out->ifindex);
	if (d == 1 && !strcmp(state->in->name, lan_name) && !strcmp(state->out->name, wan_name))
		return 1;
	if (d == 0 && !strcmp(state->in->name, wan_name) && !strcmp(state->out->name, lan_name))
		return 0;
	return -1;
}

const char *dpi_native_wan_name(void)
{
	return wan_name;
}

bool dpi_native_owner(bool observed, const u8 *mac)
{
	return native_gate_owner(observed, owner_mac, mac);
}

void dpi_native_note_identity_miss(void)
{
	atomic64_inc(&identity_misses);
}

u64 dpi_native_identity_misses(void)
{
	return (u64)atomic64_read(&identity_misses);
}
