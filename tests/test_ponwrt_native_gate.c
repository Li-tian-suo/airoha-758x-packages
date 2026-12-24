/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include "../airoha-dataplane-core/kmod-airoha-dpi-native/src/dpi_native_gate.h"
int main(void)
{
	unsigned char mac[6]={2,0,0,0,0,1}, other[6]={2,0,0,0,0,2};
	assert(native_gate_direction(true, 5, 9, 5, 9)==1);
	assert(native_gate_direction(true, 5, 9, 9, 5)==0);
	assert(native_gate_direction(false, 5, 9, 5, 9)==-1);
	assert(native_gate_direction(true, 5, 9, 5, 10)==-1);
	assert(native_gate_direction(true, 5, 9, 10, 9)==-1);
	assert(native_gate_direction(true, 5, 5, 5, 5)==-1);
	assert(native_gate_direction(true, 0, 9, 0, 9)==-1);
	assert(native_gate_token("0123456789abcdef0123456789abcdef"));
	assert(!native_gate_token("0123456789ABCDEF0123456789abcdef"));
	assert(!native_gate_token("0123456789abcdef0123456789abcde"));
	assert(!native_gate_token("0123456789abcdef0123456789abcdef;"));
	assert(!native_gate_token(NULL));
	assert(native_gate_owner(true,mac,mac) && !native_gate_owner(true,mac,other));
	assert(!native_gate_owner(false,mac,mac) && !native_gate_owner(true,mac,NULL));
	puts("Native exact direction, transaction token and MAC ownership PASS");
	return 0;
}
