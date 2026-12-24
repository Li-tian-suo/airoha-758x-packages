/* SPDX-License-Identifier: GPL-2.0-only
 * A root-only, single-write helper for the native module's exact proc nodes.
 * No shell evaluation, arbitrary path or other sys/proc writes.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <linux/magic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#define MAX_BYTES 65536
struct node { const char *name,*path; size_t max; };
static const struct node allowed[]={
	{"config","/proc/airoha_dpi_native/config",128},
	{"rules","/proc/airoha_dpi_native/rules",MAX_BYTES},
	{"group_stats","/proc/airoha_dpi_native/group_stats",4096},
};
static const struct node *lookup(const char *name)
{
	size_t i;
	for(i=0;i<sizeof(allowed)/sizeof(allowed[0]);i++)
		if(name&&!strcmp(name,allowed[i].name))return &allowed[i];
	return NULL;
}
static bool valid_bytes(const struct node *n,const void *p,size_t len)
{
	const char *s=p;
	return n&&p&&len&&len<=n->max&&!memchr(p,0,len)&&s[len-1]=='\n';
}
#ifndef PONWRT_PROC_WRITE_TEST
int main(int argc,char **argv)
{
	const struct node *n;
	static unsigned char bytes[MAX_BYTES+1];
	size_t total=0;ssize_t got;
	struct statfs fs;struct stat st;
	int fd;
	if(geteuid()!=0||argc!=2||!(n=lookup(argv[1])))return 2;
	while(total<=n->max){
		got=read(STDIN_FILENO,bytes+total,n->max+1-total);
		if(got<0)return 3;
		if(!got)break;
		total+=(size_t)got;
	}
	if(!valid_bytes(n,bytes,total))return 2;
	fd=open(n->path,O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
	if(fd<0)return 3;
	if(fstatfs(fd,&fs)||fs.f_type!=PROC_SUPER_MAGIC||
	   fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=0){
		close(fd);return 3;
	}
	/* Exactly one syscall; no implicit retry, partial or split config write. */
	got=write(fd,bytes,total);
	int rc=close(fd);
	if(got!=(ssize_t)total||rc)return 3;
	return 0;
}
#endif
