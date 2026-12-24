/* SPDX-License-Identifier: GPL-2.0-only */
#define PONWRT_PROC_WRITE_TEST
#include "../airoha-qos-native-controller/src/native_proc_write.c"
#include <assert.h>
int main(void)
{
	const struct node *n=lookup("config");
	assert(n&&!strcmp(n->path,"/proc/airoha_dpi_native/config"));
	assert(valid_bytes(n,"audit_enabled=1\n",16));
	assert(!valid_bytes(n,"audit_enabled=1",15));
	assert(!valid_bytes(n,"x\0\n",3));
	assert(!lookup("reclassify")&&!lookup("hw_hosts")&&!lookup("../../sys"));
	assert(!valid_bytes(lookup("config"),"x",129));
	puts("Native proc writer exact node and whole-write payload PASS");return 0;
}
