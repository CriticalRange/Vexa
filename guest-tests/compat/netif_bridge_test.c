#define _GNU_SOURCE
#include <assert.h>
#include <stdarg.h>
#include <errno.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
static int mode, calls, closed, original_errno = EACCES;
static struct if_nameindex existing[]={{7,"untouched"},{0,0}};
static struct if_nameindex *original(void) { errno=original_errno;return mode==5?existing:NULL; }
static void *resolve(void *h,const char *s) {(void)h;(void)s;return (void*)original;}
static int open_socket(int a,int b,int c){(void)a;(void)b;(void)c;return 42;}
static int close_socket(int fd){assert(fd==42);++closed;return 0;}
static int query(int fd,unsigned long request,...){
 assert(fd==42);va_list ap;va_start(ap,request);void *p=va_arg(ap,void*);va_end(ap);++calls;
 if(mode==1){errno=EIO;return -1;}
 if(request==SIOCGIFCONF){struct ifconf *c=p;int n=mode==2?0:mode==3?40:3;
   if(mode==4)return 0; /* Always full: bounded growth must fail. */
   int available=c->ifc_len/(int)sizeof(struct ifreq);if(n>available)n=available;
   for(int i=0;i<n;++i){memset(&c->ifc_req[i],0,sizeof(struct ifreq));strcpy(c->ifc_req[i].ifr_name,i%2?"wlan0":"lo");}
   c->ifc_len=n*sizeof(struct ifreq);return 0;}
 assert(request==SIOCGIFINDEX);struct ifreq *r=p;r->ifr_ifindex=strcmp(r->ifr_name,"lo")?37:1;return 0;
}
#define socket open_socket
#define close close_socket
#define ioctl query
#define dlsym resolve
#define if_nameindex(...) vexa_test_nameindex(__VA_ARGS__)
#include "libvexa_netif.c"
#undef if_nameindex
static void dispose(struct if_nameindex *r){for(int i=0;r[i].if_name;++i)free(r[i].if_name);free(r);}
int main(void){
 for(mode=0;mode<=4;++mode){calls=closed=0;struct if_nameindex *r=vexa_test_nameindex();assert(closed==1);
  if(mode==1||mode==4){assert(!r&&errno==(mode==1?EIO:EOVERFLOW));continue;}
  assert(r);if(mode==2)assert(!r[0].if_name&&!r[0].if_index);else{assert(r[0].if_index==1&&r[1].if_index==37&&!r[2].if_name);if(mode==3)assert(calls>4);}dispose(r);
 }
 mode=5;calls=0;assert((void*)vexa_test_nameindex()==(void*)existing&&calls==0);
 mode=0;original_errno=ENOMEM;assert(!vexa_test_nameindex()&&errno==ENOMEM&&calls==0);
 puts("PASS: ioctl enumeration, duplicate removal, growth, empty list, error preservation, unchanged libc success/non-permission failure");
}
