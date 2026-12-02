#define _GNU_SOURCE
/* Linux diagnostic fixture: bind external IPv4 sockets to one physical path.
 * Loopback wake sockets and the desktop session remain on the normal host.
 * No firewall, default route, DNS or production transport code is changed. */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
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
