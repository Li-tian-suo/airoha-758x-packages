/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * airoha-iptv-m2u-joiner — Lightweight 0% CPU IGMPv2/v3 group membership keeper
 * for Airoha NPU/PPE 0-CPU Hardware Multicast-to-Unicast (M2U).
 *
 * Keeps IP_ADD_MEMBERSHIP active on the IPTV uplink interface so the upstream OLT
 * continuously forwards subscribed multicast groups down the PON fiber while Airoha NPU M2U offload keeps multicast flows forwarded with minimal ARM CPU overhead.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_GROUPS 32

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static bool is_ipv4_mcast(struct in_addr a)
{
	uint32_t h = ntohl(a.s_addr);

	return (h & 0xf0000000U) == 0xe0000000U && h >= 0xe0000100U;
}

static int apply_membership(int fd, int opt, unsigned int ifindex,
			    const struct in_addr *groups, int ngroups)
{
	int ok = 0;

	for (int i = 0; i < ngroups; i++) {
		struct ip_mreqn mreq;

		memset(&mreq, 0, sizeof(mreq));
		mreq.imr_multiaddr = groups[i];
		mreq.imr_address.s_addr = htonl(INADDR_ANY);
		mreq.imr_ifindex = (int)ifindex;

		if (setsockopt(fd, IPPROTO_IP, opt, &mreq, sizeof(mreq)) == 0) {
			ok++;
		} else if (opt == IP_ADD_MEMBERSHIP && errno == EADDRINUSE) {
			ok++;
		} else {
			char buf[INET_ADDRSTRLEN];

			inet_ntop(AF_INET, &groups[i], buf, sizeof(buf));
			fprintf(stderr, "m2u-joiner: setsockopt(%d) %s failed: %s\n",
				opt, buf, strerror(errno));
		}
	}
	return ok;
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s -i <ifname> [-r <rejoin_sec>] <mcast_ip> [<mcast_ip> ...]\n",
		prog);
}

int main(int argc, char **argv)
{
	const char *ifname = NULL;
	int rejoin_sec = 60;
	struct in_addr groups[MAX_GROUPS];
	int ngroups = 0;
	int opt;

	while ((opt = getopt(argc, argv, "i:r:h")) != -1) {
		switch (opt) {
		case 'i':
			ifname = optarg;
			break;
		case 'r':
			rejoin_sec = atoi(optarg);
			if (rejoin_sec < 0)
				rejoin_sec = 0;
			if (rejoin_sec > 3600)
				rejoin_sec = 3600;
			break;
		default:
			usage(argv[0]);
			return opt == 'h' ? 0 : 2;
		}
	}

	if (!ifname || !*ifname || optind >= argc) {
		usage(argv[0]);
		return 2;
	}

	for (int i = optind; i < argc; i++) {
		struct in_addr a;
		bool dup = false;

		if (inet_pton(AF_INET, argv[i], &a) != 1 || !is_ipv4_mcast(a)) {
			fprintf(stderr, "m2u-joiner: invalid multicast group '%s'\n", argv[i]);
			return 2;
		}
		for (int j = 0; j < ngroups; j++) {
			if (groups[j].s_addr == a.s_addr) {
				dup = true;
				break;
			}
		}
		if (dup)
			continue;
		if (ngroups >= MAX_GROUPS) {
			fprintf(stderr, "m2u-joiner: max %d groups supported\n", MAX_GROUPS);
			break;
		}
		groups[ngroups++] = a;
	}

	if (ngroups == 0) {
		fprintf(stderr, "m2u-joiner: no valid multicast groups\n");
		return 2;
	}

	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		perror("m2u-joiner: socket");
		return 1;
	}

	int rcvbuf = 4096;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

	unsigned int ifindex = 0;
	while (!g_stop) {
		ifindex = if_nametoindex(ifname);
		if (ifindex != 0)
			break;
		struct pollfd pfd = { .fd = -1, .events = 0 };
		poll(&pfd, 1, 1000);
	}
	if (g_stop) {
		close(fd);
		return 0;
	}

	(void)apply_membership(fd, IP_ADD_MEMBERSHIP, ifindex, groups, ngroups);

	while (!g_stop) {
		int timeout_ms = (rejoin_sec > 0) ? (rejoin_sec * 1000) : -1;
		struct pollfd pfd = { .fd = -1, .events = 0 };
		int ret = poll(&pfd, 1, timeout_ms);

		if (g_stop)
			break;
		if (ret == 0 && rejoin_sec > 0) {
			unsigned int cur_idx = if_nametoindex(ifname);
			if (cur_idx != 0) {
				if (cur_idx != ifindex) {
					ifindex = cur_idx;
				} else {
					(void)apply_membership(fd, IP_DROP_MEMBERSHIP,
							       ifindex, groups, ngroups);
				}
				(void)apply_membership(fd, IP_ADD_MEMBERSHIP,
						       ifindex, groups, ngroups);
			}
		}
	}

	if (ifindex != 0)
		(void)apply_membership(fd, IP_DROP_MEMBERSHIP, ifindex, groups, ngroups);
	close(fd);
	return 0;
}
