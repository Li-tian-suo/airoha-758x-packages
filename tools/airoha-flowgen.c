/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * airoha-flowgen - small portable TCP/UDP many-flow traffic generator used by
 * the Airoha M4 torture self-test.  It has no library dependencies beyond
 * libc and is deliberately independent of the Airoha drivers.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

struct options {
	const char *host;
	const char *bind_addr;
	uint16_t port;
	unsigned int flows;
	unsigned int seconds;
	unsigned int size;
	unsigned int rate_mbps;
	bool tcp;
	bool server;
	bool json;
};

struct flow {
	int fd;
	bool connecting;
	bool connected;
	unsigned long sends;
	unsigned long errors;
};

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static uint64_t monotonic_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000U + (uint64_t)ts.tv_nsec / 1000000U;
}

static int raise_nofile(unsigned int flows)
{
	struct rlimit lim;

	if (getrlimit(RLIMIT_NOFILE, &lim) != 0)
		return -1;
	if (lim.rlim_cur < flows + 64U) {
		rlim_t want = (rlim_t)flows + 64U;

		if (lim.rlim_max != RLIM_INFINITY && want > lim.rlim_max)
			want = lim.rlim_max;
		lim.rlim_cur = want;
		if (setrlimit(RLIMIT_NOFILE, &lim) != 0)
			return -1;
		if ((unsigned int)lim.rlim_cur < flows + 64U)
			return -1;
	}
	return 0;
}

static int make_addr(const struct options *o, const char *host,
		     struct sockaddr_storage *ss, socklen_t *slen)
{
	struct addrinfo hints = {0};
	struct addrinfo *res = NULL;
	char port[16];
	int rc;

	snprintf(port, sizeof(port), "%u", (unsigned int)o->port);
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = o->tcp ? SOCK_STREAM : SOCK_DGRAM;
	hints.ai_flags = AI_PASSIVE;
	rc = getaddrinfo(host, port, &hints, &res);
	if (rc != 0) {
		fprintf(stderr, "getaddrinfo(%s): %s\n", host ? host : "NULL",
			gai_strerror(rc));
		return -1;
	}
	if (res->ai_addrlen > sizeof(*ss)) {
		freeaddrinfo(res);
		return -1;
	}
	memcpy(ss, res->ai_addr, res->ai_addrlen);
	*slen = res->ai_addrlen;
	freeaddrinfo(res);
	return 0;
}

static int run_server(const struct options *o)
{
	struct sockaddr_storage ss;
	socklen_t slen;
	struct flow *flows;
	struct pollfd *pfds;
	unsigned int max_flows = o->flows ? o->flows : 1024U;
	unsigned int next = 0;
	uint64_t end;
	unsigned long total_bytes = 0, total_pkts = 0;
	unsigned char *buf;
	int lfd, one = 1, rc = 0;

	if (make_addr(o, o->host, &ss, &slen) != 0)
		return 2;
	lfd = socket(ss.ss_family, (o->tcp ? SOCK_STREAM : SOCK_DGRAM) | SOCK_NONBLOCK,
		     o->tcp ? IPPROTO_TCP : IPPROTO_UDP);
	if (lfd < 0) {
		perror("socket");
		return 2;
	}
	setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (bind(lfd, (struct sockaddr *)&ss, slen) != 0) {
		perror("bind");
		close(lfd);
		return 2;
	}
	if (o->tcp && listen(lfd, 4096) != 0) {
		perror("listen");
		close(lfd);
		return 2;
	}

	flows = calloc(max_flows, sizeof(*flows));
	pfds = calloc(max_flows + 1U, sizeof(*pfds));
	buf = malloc(o->size ? o->size : 1400U);
	if (!flows || !pfds || !buf) {
		fprintf(stderr, "out of memory\n");
		free(flows);
		free(pfds);
		free(buf);
		close(lfd);
		return 2;
	}
	memset(buf, 0x5a, o->size ? o->size : 1400U);

	end = monotonic_ms() + (uint64_t)(o->seconds ? o->seconds : 60U) * 1000U;
	pfds[0].fd = lfd;
	pfds[0].events = POLLIN;

	while (!g_stop && monotonic_ms() < end) {
		unsigned int i, nfds = 1U + next;
		int timeout = 200;

		if (o->tcp && next < max_flows) {
			pfds[0].events = POLLIN;
		} else if (!o->tcp) {
			pfds[0].events = POLLIN;
		}

		rc = poll(pfds, nfds, timeout);
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			rc = 2;
			goto out;
		}

		if (pfds[0].revents & POLLIN) {
			if (o->tcp) {
				while (o->tcp && next < max_flows) {
					int fd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK);

					if (fd < 0)
						break;
					flows[next].fd = fd;
					flows[next].connected = true;
					pfds[1U + next].fd = fd;
					pfds[1U + next].events = POLLIN;
					next++;
				}
			} else {
				for (;;) {
					ssize_t n = recv(lfd, buf, o->size ? o->size : 1400U,
							 MSG_DONTWAIT);

					if (n < 0) {
						if (errno == EAGAIN || errno == EWOULDBLOCK)
							break;
						break;
					}
					total_bytes += (unsigned long)n;
					total_pkts++;
				}
			}
		}

		for (i = 0; i < next; i++) {
			if (!(pfds[1U + i].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			for (;;) {
				ssize_t n = recv(flows[i].fd, buf,
						 o->size ? o->size : 1400U,
						 MSG_DONTWAIT);

				if (n > 0) {
					total_bytes += (unsigned long)n;
					total_pkts++;
					continue;
				}
				if (n == 0)
					break;
				if (errno == EAGAIN || errno == EWOULDBLOCK)
					break;
				break;
			}
		}
	}

	if (o->json) {
		printf("{\"role\":\"server\",\"protocol\":\"%s\",\"connections\":%u,"
		       "\"packets\":%lu,\"bytes\":%lu,\"seconds\":%u}\n",
		       o->tcp ? "tcp" : "udp", next, total_pkts, total_bytes,
		       o->seconds);
	} else {
		printf("server %s: connections=%u packets=%lu bytes=%lu\n",
		       o->tcp ? "tcp" : "udp", next, total_pkts, total_bytes);
	}
	rc = 0;
out:
	for (unsigned int i = 0; i < next; i++)
		close(flows[i].fd);
	free(flows);
	free(pfds);
	free(buf);
	close(lfd);
	return rc;
}

static int run_client(const struct options *o)
{
	struct sockaddr_storage ss;
	socklen_t slen;
	struct flow *flows;
	struct pollfd *pfds;
	unsigned char *buf;
	unsigned int i, max_flows = o->flows ? o->flows : 1024U;
	unsigned long ok_sends = 0, errors = 0, bytes = 0;
	uint64_t start, deadline, next_rate_check;
	unsigned long bytes_at_check = 0;
	double target_bps = (double)o->rate_mbps * 1000000.0 / 8.0;
	int rc = 0;

	if (raise_nofile(max_flows) != 0) {
		fprintf(stderr, "raise RLIMIT_NOFILE failed; lower --flows\n");
		return 2;
	}
	if (make_addr(o, o->host, &ss, &slen) != 0)
		return 2;
	flows = calloc(max_flows, sizeof(*flows));
	pfds = calloc(max_flows, sizeof(*pfds));
	buf = malloc(o->size ? o->size : 1200U);
	if (!flows || !pfds || !buf) {
		fprintf(stderr, "out of memory\n");
		free(flows);
		free(pfds);
		free(buf);
		return 2;
	}
	memset(buf, 0xa5, o->size ? o->size : 1200U);

	for (i = 0; i < max_flows; i++) {
		int fd = socket(ss.ss_family,
				(o->tcp ? SOCK_STREAM : SOCK_DGRAM) | SOCK_NONBLOCK,
				o->tcp ? IPPROTO_TCP : IPPROTO_UDP);

		flows[i].fd = fd;
		if (fd < 0) {
			errors++;
			continue;
		}
		if (o->tcp) {
			int ret = connect(fd, (struct sockaddr *)&ss, slen);

			if (ret == 0) {
				flows[i].connected = true;
			} else if (errno == EINPROGRESS) {
				flows[i].connecting = true;
			} else {
				errors++;
				continue;
			}
			pfds[i].fd = fd;
			pfds[i].events = POLLOUT;
		} else {
			if (connect(fd, (struct sockaddr *)&ss, slen) != 0) {
				errors++;
				continue;
			}
			flows[i].connected = true;
			pfds[i].fd = fd;
			pfds[i].events = POLLOUT;
		}
	}

	start = monotonic_ms();
	deadline = start + (uint64_t)(o->seconds ? o->seconds : 30U) * 1000U;
	next_rate_check = start + 1000U;
	while (!g_stop && monotonic_ms() < deadline) {
		int nready = poll(pfds, max_flows, 100);

		if (nready < 0) {
			if (errno == EINTR)
				continue;
			perror("poll");
			rc = 2;
			break;
		}
		for (i = 0; i < max_flows; i++) {
			if (!(pfds[i].revents & (POLLOUT | POLLERR | POLLHUP)))
				continue;
			if (flows[i].fd < 0)
				continue;
			if (flows[i].connecting) {
				int soerr = 0;
				socklen_t sl = sizeof(soerr);

				if (getsockopt(flows[i].fd, SOL_SOCKET, SO_ERROR,
					       &soerr, &sl) == 0 && soerr == 0) {
					flows[i].connecting = false;
					flows[i].connected = true;
				} else {
					flows[i].connecting = false;
					flows[i].fd = -1;
					errors++;
					continue;
				}
			}
			if (!flows[i].connected)
				continue;
			if (target_bps > 0.0) {
				uint64_t now = monotonic_ms();

				if (now >= next_rate_check) {
					double elapsed = (double)(now - start) / 1000.0;

					if ((double)bytes > target_bps * elapsed + (double)o->size)
						continue;
					next_rate_check = now + 5U;
					(void)bytes_at_check;
				}
			}
			for (;;) {
				ssize_t n = send(flows[i].fd, buf, o->size ? o->size : 1200U,
						 MSG_DONTWAIT | MSG_NOSIGNAL);

				if (n > 0) {
					flows[i].sends++;
					ok_sends++;
					bytes += (unsigned long)n;
					/* UDP has no send-buffer backpressure worth
					 * spinning on.  One datagram per poll round keeps
					 * pacing predictable.
					 */
					if (!o->tcp)
						break;
					continue;
				}
				if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK ||
					      errno == ENOBUFS))
					break;
				if (n < 0) {
					flows[i].errors++;
					errors++;
					break;
				}
			}
		}
	}

	for (i = 0; i < max_flows; i++)
		if (flows[i].fd >= 0)
			close(flows[i].fd);

	if (o->json) {
		printf("{\"role\":\"client\",\"protocol\":\"%s\",\"flows\":%u,"
		       "\"send_calls\":%lu,\"bytes\":%lu,\"errors\":%lu,\"seconds\":%u}\n",
		       o->tcp ? "tcp" : "udp", max_flows, ok_sends, bytes, errors,
		       o->seconds);
	} else {
		printf("client %s: flows=%u sends=%lu bytes=%lu errors=%lu\n",
		       o->tcp ? "tcp" : "udp", max_flows, ok_sends, bytes, errors);
	}
	free(flows);
	free(pfds);
	free(buf);
	return rc;
}

static void usage(const char *name)
{
	fprintf(stderr,
		"usage: %s --host ADDR [--port N] [--flows N] [--seconds N]\n"
		"          [--tcp|--udp] [--size BYTES] [--rate-mbps N]\n"
		"          [--bind ADDR] [--server] [--json]\n", name);
}

int main(int argc, char **argv)
{
	struct options o = {
		.host = NULL,
		.bind_addr = NULL,
		.port = 5201,
		.flows = 1024,
		.seconds = 30,
		.size = 1200,
		.rate_mbps = 0,
		.tcp = false,
		.server = false,
		.json = false,
	};
	static const struct option lopt[] = {
		{"host", required_argument, NULL, 'H'},
		{"port", required_argument, NULL, 'p'},
		{"flows", required_argument, NULL, 'f'},
		{"seconds", required_argument, NULL, 't'},
		{"size", required_argument, NULL, 's'},
		{"rate-mbps", required_argument, NULL, 'r'},
		{"bind", required_argument, NULL, 'b'},
		{"tcp", no_argument, NULL, 'T'},
		{"udp", no_argument, NULL, 'U'},
		{"server", no_argument, NULL, 'S'},
		{"json", no_argument, NULL, 'j'},
		{"help", no_argument, NULL, 'h'},
		{NULL, 0, NULL, 0},
	};
	int c;

	while ((c = getopt_long(argc, argv, "H:p:f:t:s:r:b:TUSjh", lopt, NULL)) != -1) {
		switch (c) {
		case 'H':
			o.host = optarg;
			break;
		case 'p':
			o.port = (uint16_t)strtoul(optarg, NULL, 0);
			break;
		case 'f':
			o.flows = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 't':
			o.seconds = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 's':
			o.size = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 'r':
			o.rate_mbps = (unsigned int)strtoul(optarg, NULL, 0);
			break;
		case 'b':
			o.bind_addr = optarg;
			break;
		case 'T':
			o.tcp = true;
			break;
		case 'U':
			o.tcp = false;
			break;
		case 'S':
			o.server = true;
			break;
		case 'j':
			o.json = true;
			break;
		case 'h':
			usage(argv[0]);
			return 0;
		default:
			usage(argv[0]);
			return 2;
		}
	}
	if (!o.host) {
		/* AI_PASSIVE server on all interfaces is a useful default. */
		if (!o.server) {
			usage(argv[0]);
			return 2;
		}
	}
	if (o.flows == 0 || o.seconds == 0 || o.size < 1 || o.size > 65507) {
		fprintf(stderr, "invalid flow count, duration, or packet size\n");
		return 2;
	}
	if (!o.server && o.port == 0) {
		fprintf(stderr, "client requires a non-zero port\n");
		return 2;
	}
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	if (o.server)
		return run_server(&o);
	return run_client(&o);
}