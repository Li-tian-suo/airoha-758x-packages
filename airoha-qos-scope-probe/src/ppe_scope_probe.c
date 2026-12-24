/* SPDX-License-Identifier: GPL-2.0-only
 * Aggregates only one explicit owner's entries from the AN7581 driver
 * debugfs PPE snapshot. No writes, no global flush, no tuple output.
 * A snapshot is not a proof that a vendor-specific accelerated path is absent.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#include <stdbool.h>

#define ADDRS 128
#define LINE_MAXIMUM 1024
#define ROW_MAXIMUM 131072
struct address { int family; unsigned char ip[16]; };
struct scope { struct address a[ADDRS]; size_t n; unsigned char mac[6]; };
struct result { unsigned rows, routed, l2, bound, pending, unresolved; };

static int hexval(char c)
{
	if (c>='0' && c<='9') return c-'0';
	if (c>='a' && c<='f') return c-'a'+10;
	if (c>='A' && c<='F') return c-'A'+10;
	return -1;
}
static bool hexstr(const char *s,size_t min,size_t max)
{
	size_t n=s?strlen(s):0,i;
	if(n<min||n>max)return false;
	for(i=0;i<n;i++)if(hexval(s[i])<0)return false;
	return true;
}
static bool decimal(const char *s,unsigned long long max)
{
	char *end; unsigned long long v; size_t i,n=s?strlen(s):0;
	if (!n||n>20)return false;
	for(i=0;i<n;i++)if(s[i]<'0'||s[i]>'9')return false;
	errno=0;v=strtoull(s,&end,10);
	return !errno&&!*end&&v<=max;
}
static bool parse_mac(const char *s,unsigned char m[6])
{
	int i;
	if (!s||strlen(s)!=17)return false;
	for(i=0;i<6;i++){
		int hi=hexval(s[i*3]),lo=hexval(s[i*3+1]);
		if(hi<0||lo<0||(i<5&&s[i*3+2]!=':'))return false;
		m[i]=(unsigned char)((hi<<4)|lo);
	}
	return true;
}
static bool unicast_mac(const unsigned char m[6])
{
	static const unsigned char zero[6]={0};
	return !(m[0]&1)&&memcmp(m,zero,6)!=0;
}
static bool routed(const struct address *a)
{
	if(a->family==AF_INET)
		return a->ip[0]&&a->ip[0]!=127&&a->ip[0]<224&&
		       !(a->ip[0]==169&&a->ip[1]==254);
	return a->family==AF_INET6&&((a->ip[0]&0xe0)==0x20||(a->ip[0]&0xfe)==0xfc);
}
static bool parse_ip(const char *s,int family,struct address *a)
{
	memset(a,0,sizeof(*a));a->family=family;
	return inet_pton(family,s,a->ip)==1;
}
static bool match_ip(const struct scope *s,const struct address *a)
{
	size_t i,n=a->family==AF_INET?4:16;
	for(i=0;i<s->n;i++)
		if(s->a[i].family==a->family&&!memcmp(s->a[i].ip,a->ip,n))return true;
	return false;
}
static bool add_scope(struct scope *s,const char *raw)
{
	struct address a;
	int f=strchr(raw,':')?AF_INET6:AF_INET;
	if (!parse_ip(raw,f,&a)||!routed(&a))return false;
	if(match_ip(s,&a))return true;
	if(s->n==ADDRS)return false;
	s->a[s->n++]=a;return true;
}
static char *next(char **save){return strtok_r(NULL," \t\r\n",save);}
static char *pref(char *tok,const char *p)
{
	size_t n=strlen(p);
	return tok&&!strncmp(tok,p,n)&&tok[n]?tok+n:NULL;
}
static bool tuple_endpoint(char *s,int family,bool ports,struct address *a)
{
	char *colon;
	if(ports){
		colon=strrchr(s,':');
		if(!colon||!decimal(colon+1,65535))return false;
		*colon=0;
	}
	return parse_ip(s,family,a);
}
static bool tuple(char *s,int family,bool ports,const struct scope *scope,
		  bool *hit,bool *weak)
{
	char *arrow;
	struct address a,b;
	if(!s||(arrow=strstr(s,"->"))==NULL||strstr(arrow+2,"->"))return false;
	*arrow=0;
	if(!tuple_endpoint(s,family,ports,&a)||!tuple_endpoint(arrow+2,family,ports,&b))
		return false;
	if(match_ip(scope,&a)||match_ip(scope,&b))*hit=true;
	if(!routed(&a)||!routed(&b))*weak=true;
	return true;
}
static bool ether(char *s,const struct scope *scope,bool *hit,bool *weak,bool ipv6)
{
	char *arrow;unsigned char a[6],b[6];
	if(!s||(arrow=strstr(s,"->"))==NULL||strstr(arrow+2,"->"))return false;
	*arrow=0;
	if(!parse_mac(arrow+2,b))return false;
	if(!memcmp(b,scope->mac,6))*hit=true;
	if(!unicast_mac(b))*weak=true;
	if(!strcmp(s,"unknown")){
		if(!ipv6)return false;
		/* IPv6 hardware stores a selector, not a source MAC: use full IP tuple. */
		return true;
	}
	if(!parse_mac(s,a))return false;
	if(!memcmp(a,scope->mac,6))*hit=true;
	if(!unicast_mac(a))*weak=true;
	return true;
}
static bool vlans(char *v)
{
	char *comma;
	if(!v||(comma=strchr(v,','))==NULL)return false;
	*comma=0;
	return decimal(v,65535)&&decimal(comma+1,65535);
}

/* Every expected row is parsed in place and immediately discarded. Unknown
 * tunnel/encapsulation type and incomplete tuples are unresolved, not zeros.
 * No all-device tuple records are stored or printed. */
static bool entry(char *line,const struct scope *scope,struct result *r,
		  unsigned *last,bool *seen)
{
	char *save=NULL,*tok=strtok_r(line," \t\r\n",&save),*type,*kind,*state,*v;
	unsigned idx;
	bool bound,ports=false,ipv6=false,l2=false,tunnel=false,orig=false,new_tuple=false;
	bool hit=false,weak=false;
	int family=AF_INET;
	if(!hexstr(tok,5,8))return false;
	idx=(unsigned)strtoul(tok,NULL,16);
	if(*seen&&idx<=*last)return false;
	state=next(&save);
	if(!state)return false;
	bound=!strcmp(state,"BND");
	if(!bound&&strcmp(state,"UNB")&&strcmp(state,"FIN"))return false;
	type=next(&save);if(!type)return false;
	if(!strcmp(type,"IPv4")||!strcmp(type,"IPv6")){
		ipv6=!strcmp(type,"IPv6");family=ipv6?AF_INET6:AF_INET;
		kind=next(&save);if(!kind)return false;
		ports=!strcmp(kind,"5T");
		if(!ports&&strcmp(kind,"3T"))return false;
		orig=true;new_tuple=ports&&!ipv6;
	}else if(!strcmp(type,"L2B"))l2=true;
	else if(!strcmp(type,"DS-LITE")){tunnel=true;orig=true;new_tuple=true;ports=true;}
	else if(!strcmp(type,"6RD")){tunnel=true;orig=true;ipv6=true;family=AF_INET6;}
	else return false;
	if(orig&&!tuple(pref(next(&save),"orig="),family,ports,scope,&hit,&weak))return false;
	if(new_tuple&&!tuple(pref(next(&save),"new="),family,ports,scope,&hit,&weak))return false;
	if(!ether(pref(next(&save),"eth="),scope,&hit,&weak,ipv6))return false;
	tok=next(&save);
	if(ipv6&&bound){
		v=pref(tok,"smac_id=");
		if(!decimal(v,31))return false;
		tok=next(&save);
		if(pref(tok,"pppoe_sid=")){
			if(!decimal(pref(tok,"pppoe_sid="),65535))return false;
			tok=next(&save);
		}
	}
	if(!hexstr(pref(tok,"etype="),4,4)||
	   !hexstr(pref(next(&save),"data="),8,8)||
	   !vlans(pref(next(&save),"vlan="))||
	   !hexstr(pref(next(&save),"ib1="),8,8)||
	   !hexstr(pref(next(&save),"ib2="),8,8)||
	   !decimal(pref(next(&save),"packets="),~0ULL)||
	   !decimal(pref(next(&save),"bytes="),~0ULL)||next(&save))
		return false;
	*seen=true;*last=idx;
	r->rows++;
	if(tunnel||weak)r->unresolved++;
	if(hit){
		if(l2)r->l2++;else r->routed++;
		if(bound)r->bound++;else r->pending++;
	}
	return true;
}
static bool scan(FILE *f,const struct scope *s,struct result *r)
{
	char line[LINE_MAXIMUM];
	unsigned last=0;
	bool seen=false;
	while(fgets(line,sizeof(line),f)){
		size_t n=strlen(line);
		if(!n||line[n-1]!='\n'||r->rows>=ROW_MAXIMUM||
		   !entry(line,s,r,&last,&seen))return false;
	}
	return !ferror(f)&&feof(f);
}
static FILE *debugfile(const char *path)
{
	struct statfs fs;
	struct stat st;
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	FILE *f;
	if(fd<0)return NULL;
	if(fstatfs(fd,&fs)||fs.f_type!=DEBUGFS_MAGIC||fstat(fd,&st)||!S_ISREG(st.st_mode)){
		close(fd);return NULL;
	}
	f=fdopen(fd,"r");if(!f)close(fd);
	return f;
}
static bool config_validate(char *buf,unsigned *banks)
{
	char *save=NULL,*line=strtok_r(buf,"\n",&save);
	unsigned f=0,t=0,init=0,npu=0;
	while(line){
		if(!strncmp(line,"ppe_initialized:",16)){
			if(strcmp(line,"ppe_initialized: 1")||init++)return false;
		}else if(!strncmp(line,"npu_attached:",13)){
			if((strcmp(line,"npu_attached: 0")&&strcmp(line,"npu_attached: 1"))||npu++)return false;
		}else if(!strncmp(line,"ppe",3)&&line[3]>='0'&&line[3]<='9'){
			unsigned i=(unsigned)(line[3]-'0');
			const char *v;
			if(i>=8)return false;
			if(!strncmp(line+4,"_flow_cfg: ",11)){
				v=line+4+11;
				if(!hexstr(v,8,8)||(f&(1U<<i)))return false;
				f|=1U<<i;
			}else if(!strncmp(line+4,"_table_cfg: ",12)){
				v=line+4+12;
				if(!hexstr(v,8,8)||(t&(1U<<i)))return false;
				t|=1U<<i;
			}
		}
		line=strtok_r(NULL,"\n",&save);
	}
	if(init!=1||npu!=1||!f||f!=t||(f&(f+1)))return false;
	*banks=(unsigned)__builtin_popcount(f);
	return true;
}
static bool config_read(char raw[4096],unsigned *banks)
{
	char copy[4096];size_t n;
	FILE *f=debugfile("/sys/kernel/debug/ppe/config");
	if(!f)return false;
	n=fread(raw,1,4095,f);
	bool ok=feof(f)&&!ferror(f)&&n&&raw[n-1]=='\n'&&!memchr(raw,0,n);
	fclose(f);
	if(!ok)return false;
	raw[n]=0;memcpy(copy,raw,n+1);
	return config_validate(copy,banks);
}
#ifndef PONWRT_PPE_PROBE_TEST
int main(int argc,char **argv)
{
	struct scope s={0};
	struct result r={0};
	char before[4096],after[4096];
	unsigned n=0,m=0;
	int i;FILE *f;
	if(argc<3||argc>ADDRS+2||!parse_mac(argv[1],s.mac)||!unicast_mac(s.mac)){
		fputs("Require exact owner MAC and 1..128 explicit routed addresses\n",stderr);return 2;
	}
	for(i=2;i<argc;i++)if(!add_scope(&s,argv[i]))return 2;
	if(!config_read(before,&n)||(f=debugfile("/sys/kernel/debug/ppe/entries"))==NULL)goto incomplete;
	bool ok=scan(f,&s,&r);
	fclose(f);
	if(!ok||!config_read(after,&m)||n!=m||strcmp(before,after))goto incomplete;
	printf("{\"complete\":%s,\"snapshot_only\":true,\"banks\":%u,\"entries\":%u,"
	       "\"matched_routed\":%u,\"matched_l2\":%u,\"matched_bound\":%u,"
	       "\"matched_pending\":%u,\"unresolved\":%u}\n",
	       r.unresolved?"false":"true",n,r.rows,r.routed,r.l2,r.bound,r.pending,r.unresolved);
	if(r.unresolved)return 3;
	return r.routed||r.l2?1:0;
incomplete:
	fputs("PPE scope snapshot incomplete or unverified\n",stderr);return 3;
}
#endif
