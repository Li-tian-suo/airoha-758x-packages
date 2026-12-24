/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef DPI_NATIVE_GATE_H
#define DPI_NATIVE_GATE_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#else
#include <stdbool.h>
#include <string.h>
#endif

/* The real hook uses this after netns/name checks. */
static inline int native_gate_direction(bool ready, int lan, int wan,
					int in, int out)
{
	if (!ready || lan <= 0 || wan <= 0 || lan == wan)
		return -1;
	if (in == lan && out == wan)
		return 1;
	if (in == wan && out == lan)
		return 0;
	return -1;
}

static inline bool native_gate_token(const char *token)
{
	unsigned int i;
	if (!token || strlen(token) != 32)
		return false;
	for (i = 0; i < 32; i++)
		if (!((token[i] >= '0' && token[i] <= '9') ||
		      (token[i] >= 'a' && token[i] <= 'f')))
			return false;
	return true;
}

static inline bool native_gate_owner(bool observed,
				    const unsigned char expected[6],
				    const unsigned char actual[6])
{
	return observed && expected && actual && memcmp(expected, actual, 6) == 0;
}
#endif
