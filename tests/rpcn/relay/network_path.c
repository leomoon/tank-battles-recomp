#define _GNU_SOURCE
/* Linux diagnostic fixture: bind external IPv4 sockets to one physical path.
 * Loopback wake sockets and the desktop session remain on the normal host.
 * No firewall, default route, DNS or production transport code is changed. */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
static int path(int fd,const struct sockaddr *address,socklen_t length,int binding) {
 const char *device=getenv("TB_TEST_NETWORK_DEVICE");
 if(!device || !*device || !address || length<sizeof(struct sockaddr_in) || address->sa_family!=AF_INET)return 0;
 const struct sockaddr_in *a=(const struct sockaddr_in*)address;
 unsigned ip=ntohl(a->sin_addr.s_addr);
 if((ip>>24)==127 || (binding && a->sin_port==0))return 0;
 return setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,device,strlen(device)+1);
}
int connect(int fd,const struct sockaddr *a,socklen_t n) {
 int (*real)(int,const struct sockaddr*,socklen_t)=dlsym(RTLD_NEXT,"connect");
 const char *proxy=getenv("TB_TEST_RELAY_PROXY"),*port=getenv("TB_TEST_RELAY_PORT");
 struct sockaddr_in redirected={0};
 if(proxy && port && a && n>=sizeof redirected && a->sa_family==AF_INET &&
    ntohs(((const struct sockaddr_in*)a)->sin_port)==atoi(port)) {
  int type=0;socklen_t size=sizeof type;
  if(getsockopt(fd,SOL_SOCKET,SO_TYPE,&type,&size))return -1;
  if(type==SOCK_DGRAM) {
   char ip[64];unsigned local_port;char extra;
   if(sscanf(proxy,"%63[^:]:%u%c",ip,&local_port,&extra)!=2 || local_port==0 || local_port>65535 ||
      inet_pton(AF_INET,ip,&redirected.sin_addr)!=1 || (ntohl(redirected.sin_addr.s_addr)>>24)!=127) {errno=EINVAL;return -1;}
   redirected.sin_family=AF_INET;redirected.sin_port=htons(local_port);a=(const struct sockaddr*)&redirected;n=sizeof redirected;
  }
 }
 if(path(fd,a,n,0))return -1;
 return real(fd,a,n);
}
int bind(int fd,const struct sockaddr *a,socklen_t n) {
 int (*real)(int,const struct sockaddr*,socklen_t)=dlsym(RTLD_NEXT,"bind");
 if(path(fd,a,n,1))return -1;
 return real(fd,a,n);
}
ssize_t sendto(int fd,const void *b,size_t n,int flags,const struct sockaddr *a,socklen_t length) {
 ssize_t (*real)(int,const void*,size_t,int,const struct sockaddr*,socklen_t)=dlsym(RTLD_NEXT,"sendto");
 if(path(fd,a,length,0))return -1;
 return real(fd,b,n,flags,a,length);
}
