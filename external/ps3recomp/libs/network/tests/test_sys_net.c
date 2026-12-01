/*
 * test_sys_net - libnet's host-socket path, end to end over loopback.
 *
 * Self-contained: it compiles sysNet.c into this file, gives it a 1 MB guest
 * arena, and calls every handler through the NID it registered -- so a wrong
 * export name fails here, not silently in a title (the old sysNet.c hashed
 * its C function names and no guest call ever reached it).
 *
 *   clang-cl /I include /Fe:test_sys_net.exe libs/network/tests/test_sys_net.c ws2_32.lib
 *   cc -std=gnu17 -I include -o test_sys_net libs/network/tests/test_sys_net.c
 */

#include "../sysNet.c"

#include <assert.h>

/* ppu_memory.h hooks the runtime supplies; inert here. */
uint8_t* vm_base;
int g_resv_store_active = 0;
uint32_t g_ww_lo = 0, g_ww_hi = 0;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
int  spu_coh_is_reserved(uint32_t addr) { (void)addr; return 0; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
void spu_coh_notify_write(uint32_t addr) { (void)addr; }
void ps3_ww_report_inline(uint32_t addr, uint64_t val, int width) { (void)addr; (void)val; (void)width; }
static uint16_t s_p2p_port = 36658;
uint16_t np_psnr_p2p_port(void) { return s_p2p_port; }

/* np_psnr's side of NAT traversal (tested for real in test_np_nat.c): here,
 * only that sysNet registers the P2P datagram socket and drops what the
 * filter claims. */
static np_psnr_p2p_send_fn s_sender;
static np_psnr_stream_sink_fn s_sink;
void np_psnr_set_p2p_sender(np_psnr_p2p_send_fn fn) { s_sender = fn; }
void np_psnr_set_stream_sink(np_psnr_stream_sink_fn fn) { s_sink = fn; }
int  np_psnr_p2p_filter(void* buf, uint32_t* len, uint8_t ip[4], uint16_t* port)
{
    (void)ip; (void)port;
    return *len >= 4 && !memcmp(buf, "PSNR", 4);
}
int     np_psnr_p2p_route(const void* b, uint32_t l, const uint8_t ip[4], uint16_t p) { (void)b; (void)l; (void)ip; (void)p; return 0; }
int64_t np_psnr_stream_connect(const uint8_t ip[4], uint16_t p) { (void)ip; (void)p; return -2; }

static struct { uint32_t nid; void (*fn)(ppu_context*); } s_reg[64];
static int s_nreg;
void ps3_hle_register_ctx(uint32_t nid, const char* name, void (*fn)(ppu_context*))
{
    (void)name;
    s_reg[s_nreg].nid = nid;
    s_reg[s_nreg].fn = fn;
    s_nreg++;
}

/* Hands a relayed stream to sysNet's sink from another thread, the way the
 * pump thread does while the title's thread sits in a blocking accept. */
static struct { int64_t fd; uint8_t ip[4]; uint16_t port; } s_late;
#ifdef _WIN32
static DWORD WINAPI late_sink(LPVOID u) { (void)u; Sleep(200); s_sink(s_late.fd, s_late.ip, s_late.port); return 0; }
static void start_late_sink(void) { CloseHandle(CreateThread(NULL, 0, late_sink, NULL, 0, NULL)); }
#else
#include <pthread.h>
static void* late_sink(void* u) { (void)u; usleep(200 * 1000); s_sink(s_late.fd, s_late.ip, s_late.port); return NULL; }
static void start_late_sink(void) { pthread_t t; pthread_create(&t, NULL, late_sink, NULL); pthread_detach(t); }
#endif

static unsigned int bump_alloc(unsigned int size, unsigned int align)
{
    static unsigned int top = 0x80000;
    top = (top + align - 1) & ~(align - 1);
    unsigned int a = top;
    top += size;
    return a;
}

/* Call an import by name, the way a lifted title does: by its NID. */
static int64_t call(const char* name, uint64_t a3, uint64_t a4, uint64_t a5,
                    uint64_t a6, uint64_t a7, uint64_t a8)
{
    uint32_t nid = ps3_compute_nid(name);
    ppu_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.gpr[3] = a3; ctx.gpr[4] = a4; ctx.gpr[5] = a5;
    ctx.gpr[6] = a6; ctx.gpr[7] = a7; ctx.gpr[8] = a8;
    for (int i = 0; i < s_nreg; i++)
        if (s_reg[i].nid == nid) { s_reg[i].fn(&ctx); return (int64_t)ctx.gpr[3]; }
    fprintf(stderr, "no handler for %s (0x%08X)\n", name, nid);
    assert(0);
    return 0;
}
#define C1(n, a)             (int32_t)call(n, a, 0, 0, 0, 0, 0)
#define C3(n, a, b, c)       (int32_t)call(n, a, b, c, 0, 0, 0)
#define C5(n, a, b, c, d, e) (int32_t)call(n, a, b, c, d, e, 0)

/* Guest scratch addresses */
enum { ADDR_A = 0x1000, ADDR_B = 0x1100, LEN = 0x1200, OPT = 0x1300,
       BUF = 0x2000, POLLFD = 0x3000, RSET = 0x4000, TV = 0x4100, STR = 0x5000 };

static uint32_t errno_cell(void) { return vm_read32((uint32_t)call("_sys_net_errno_loc", 0, 0, 0, 0, 0, 0)); }

static void put_sockaddr(uint32_t ea, uint32_t ip_be, uint16_t port)
{
    memset(vm_base + ea, 0, 16);
    vm_write8(ea, 16);
    vm_write8(ea + 1, SYS_NET_AF_INET);
    vm_write16(ea + 2, port);
    vm_write32(ea + 4, ip_be);
}

static host_socket_t shared_udp = HOST_INVALID_SOCKET;
static unsigned native_filtered, native_closed;
static int64_t take_native_socket(void)
{
    host_socket_t fd = shared_udp;
    shared_udp = HOST_INVALID_SOCKET;
    return fd == HOST_INVALID_SOCKET ? -1 : (int64_t)fd;
}
static int native_filter(const void* packet, uint32_t size, const uint8_t ip[4], uint16_t port)
{
    assert(ip[0] == 127 && ip[3] == 1 && port != 0);
    if (size != 45 || memcmp(packet, "TBP1", 4)) return 0;
    ++native_filtered;
    return 1;
}
static void native_close(void) { ++native_closed; }
static char queued_bytes[65536];
static uint32_t queued_size;
static uint8_t queued_ip[4];
static uint16_t queued_port;
static int queued;
static host_socket_t queue_reader=HOST_INVALID_SOCKET,queue_writer=HOST_INVALID_SOCKET;
static void queue_open(void){
    struct sockaddr_in address={0};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    queue_reader=socket(AF_INET,SOCK_DGRAM,0);queue_writer=socket(AF_INET,SOCK_DGRAM,0);assert(bind(queue_reader,(struct sockaddr*)&address,sizeof(address))==0);
    socklen_t length=sizeof(address);assert(getsockname(queue_reader,(struct sockaddr*)&address,&length)==0);assert(connect(queue_writer,(struct sockaddr*)&address,sizeof(address))==0);set_nonblocking(queue_reader,1);queued=0;
}
static int64_t queue_wake(void){return (int64_t)queue_reader;}
static void queue_enqueue(const void*data,uint32_t size,const uint8_t ip[4],uint16_t port){assert(!queued);memcpy(queued_bytes,data,size);queued_size=size;memcpy(queued_ip,ip,4);queued_port=port;queued=1;assert(send(queue_writer,"x",1,0)==1);}
static int32_t queue_receive(void*data,uint32_t size,int peek,uint8_t ip[4],uint16_t*port,const uint8_t*peer,uint16_t peer_port){
    if(!queued)return NP_PEER_WOULD_BLOCK;
    if(peer&&(memcmp(peer,queued_ip,4)||peer_port!=queued_port)){queued=0;char token;recv(queue_reader,&token,1,0);return NP_PEER_WOULD_BLOCK;}
    uint32_t n=size<queued_size?size:queued_size;memcpy(data,queued_bytes,n);memcpy(ip,queued_ip,4);*port=queued_port;
    if(!peek){queued=0;char token;assert(recv(queue_reader,&token,1,0)==1);}return (int32_t)n;
}
static int32_t routed_error;
static unsigned routed_packets;
static int32_t native_send(const void* bytes,uint32_t size,const uint8_t ip[4],uint16_t port){
    if(ip[0]!=198||ip[1]!=18)return NP_PEER_PASS;
    assert(port==3658);if(routed_error)return routed_error;
    assert(size==0||(size==5&&!memcmp(bytes,"reply",5)));++routed_packets;return (int32_t)size;
}

#ifdef _WIN32
static DWORD WINAPI delayed_abort(LPVOID argument)
#else
static void* delayed_abort(void* argument)
#endif
{
    Sleep(50);
    const int32_t socket_id = *(const int32_t*)argument;
    assert(C1("sys_net_abort_socket", socket_id) == 0);
    return 0;
}

static void test_native_transport(void)
{
    static const np_peer_transport transport = {NP_PEER_TRANSPORT_ABI, take_native_socket, native_filter, native_close, native_send, NULL, queue_receive, queue_enqueue, queue_wake};
    np_set_peer_transport(&transport);
    for (unsigned finalizing = 0; finalizing < 2; ++finalizing) {
        queue_open();
        struct sockaddr_in local = {0};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        shared_udp = socket(AF_INET, SOCK_DGRAM, 0);
        assert(shared_udp != HOST_INVALID_SOCKET);
        assert(bind(shared_udp, (struct sockaddr*)&local, sizeof(local)) == 0);
        socklen_t length = sizeof(local);
        assert(getsockname(shared_udp, (struct sockaddr*)&local, &length) == 0);
        const host_socket_t original = shared_udp;
        s_p2p_port = ntohs(local.sin_port);
        const int32_t guest = C3("socket", SYS_NET_AF_INET, SYS_NET_SOCK_DGRAM_P2P, 0);
        put_sockaddr(ADDR_A, 0x7F000001u, 3658);
        vm_write16(ADDR_A + 8, 1000);
        vm_write32(OPT, 1);
        assert(C5("setsockopt", guest, SYS_NET_SOL_SOCKET, SYS_NET_SO_NBIO, OPT, 4) == 0);
        assert(C3("bind", guest, ADDR_A, 16) == 0);
        assert(s_sockets[guest].host_fd == original && shared_udp == HOST_INVALID_SOCKET);

        host_socket_t remote = socket(AF_INET, SOCK_DGRAM, 0);
        assert(remote != HOST_INVALID_SOCKET);
        char control[45] = "TBP1";
        assert(sendto(remote, control, sizeof(control), 0, (struct sockaddr*)&local, sizeof(local)) == sizeof(control));
        assert(sendto(remote, "game", 4, 0, (struct sockaddr*)&local, sizeof(local)) == 4);
        host_pollfd ready = {original, POLLIN, 0};
        assert(host_poll(&ready, 1, 1000) == 1);
        memset(vm_base + BUF, 0xA5, 8);
        const unsigned before = native_filtered;
        // A small guest buffer must not truncate the control datagram before
        // filtering. Peek consumes controls once and preserves guest bytes.
        assert(call("recvfrom", guest, BUF, 2, SYS_NET_MSG_PEEK, ADDR_B, LEN) == 2);
        assert(native_filtered == before + 1);
        assert(!memcmp(vm_base + BUF, "ga", 2) && vm_base[BUF + 2] == 0xA5);
        assert(vm_read16(ADDR_B + 8) == 1000 && vm_read32(ADDR_B + 4) == 0x7F000001u);
        assert(call("recv", guest, BUF, 64, 0, 0, 0) == 4);
        assert(!memcmp(vm_base + BUF, "game", 4));
        assert((uint32_t)call("recv", guest, BUF, 64, 0, 0, 0) == 0x80010223u);

        memcpy(vm_base + BUF, "reply", 5);
        assert(call("sendto", guest, BUF, 5, 0, ADDR_B, 16) == 5);
        ready.fd = remote;
        assert(host_poll(&ready, 1, 1000) == 1);
        char reply[16];
        assert(recv(remote, reply, sizeof(reply), 0) == 5 && !memcmp(reply, "reply", 5));

        put_sockaddr(ADDR_A,0xC6120010u,3658);
        assert(call("sendto",guest,BUF,5,0,ADDR_A,16)==5);
        assert(C3("connect",guest,ADDR_A,16)==0);
        assert(call("send",guest,BUF,5,0,0,0)==5);
        assert(call("send",guest,BUF,0,0,0,0)==0);
        vm_write32(LEN,16);assert(C3("getpeername",guest,ADDR_A,LEN)==0);
        assert(vm_read32(ADDR_A+4)==0xC6120010u&&vm_read16(ADDR_A+2)==3658);
        routed_error=NP_PEER_WOULD_BLOCK;assert((uint32_t)call("send",guest,BUF,5,0,0,0)==(SYS_NET_RET_BASE|SYS_NET_EWOULDBLOCK));
        routed_error=NP_PEER_TOO_LARGE;assert((uint32_t)call("sendto",guest,BUF,5,0,ADDR_A,16)==(SYS_NET_RET_BASE|SYS_NET_EMSGSIZE));
        routed_error=NP_PEER_UNREACHABLE;assert((uint32_t)call("send",guest,BUF,5,0,0,0)==(SYS_NET_RET_BASE|SYS_NET_EHOSTUNREACH));
        routed_error=0;
        const uint8_t logical_ip[4]={198,18,0,16};queue_enqueue("relay",5,logical_ip,3658);
        vm_write32(POLLFD,guest);vm_write16(POLLFD+4,SYS_NET_POLLIN);vm_write16(POLLFD+6,0);
        assert(C3("socketpoll",POLLFD,1,1000)==1);assert(vm_read16(POLLFD+6)&SYS_NET_POLLIN);
        memset(vm_base+RSET,0,128);vm_write32(RSET+(guest/32)*4,1u<<(guest%32));vm_write64(TV,0);vm_write64(TV+8,100000);
        assert(call("socketselect",guest+1,RSET,0,0,TV,0)==1);assert(vm_read32(RSET+(guest/32)*4)&(1u<<(guest%32)));
        assert(call("recvfrom",guest,BUF,3,SYS_NET_MSG_PEEK,ADDR_A,LEN)==3);assert(!memcmp(vm_base+BUF,"rel",3));
        assert(call("recv",guest,BUF,64,0,0,0)==5);assert(!memcmp(vm_base+BUF,"relay",5));
        queue_enqueue("",0,logical_ip,3658);assert(call("recv",guest,BUF,64,0,0,0)==0);
        assert(C3("connect",guest,ADDR_B,16)==0);
        vm_write32(OPT, 0);
        assert(C5("setsockopt", guest, SYS_NET_SOL_SOCKET, SYS_NET_SO_NBIO, OPT, 4) == 0);
        vm_write32(OPT, 750);
        assert(C5("setsockopt", guest, SYS_NET_SOL_SOCKET, SYS_NET_SO_RCVTIMEO, OPT, 4) == 0);
#ifdef _WIN32
        HANDLE abort_thread = CreateThread(NULL, 0, delayed_abort, (void*)&guest, 0, NULL);
        assert(abort_thread != NULL);
#else
        pthread_t abort_thread;
        assert(pthread_create(&abort_thread, NULL, delayed_abort, (void*)&guest) == 0);
#endif
        assert((uint32_t)call("recv", guest, BUF, 64, 0, 0, 0) == (SYS_NET_RET_BASE | SYS_NET_EINTR));
#ifdef _WIN32
        assert(WaitForSingleObject(abort_thread, 1000) == WAIT_OBJECT_0);
        CloseHandle(abort_thread);
#else
        assert(pthread_join(abort_thread, NULL) == 0);
#endif
        assert(sendto(remote, "again", 5, 0, (struct sockaddr*)&local, sizeof(local)) == 5);
        assert(call("recv", guest, BUF, 64, 0, 0, 0) == 5);
        assert(!memcmp(vm_base + BUF, "again", 5));
        host_closesocket(remote);
        if (finalizing) assert(sys_net_finalize_network() == 0);
        else assert(C1("socketclose", guest) == 0);
        assert(native_closed == finalizing + 1 && s_p2p_dgram == -1 && !s_sender);
        assert(!s_sockets[guest].in_use);
        host_closesocket(queue_reader);host_closesocket(queue_writer);queue_reader=queue_writer=HOST_INVALID_SOCKET;
    }
    np_set_peer_transport(NULL);
}

int main(void)
{
    vm_base = (uint8_t*)calloc(1, 1u << 20);
    ps3_net_host_register(bump_alloc);
    assert(s_reg[0].nid == 0x9C056962u);   /* "socket", as nid_database.py has it */

    const uint32_t LOOP = 0x7F000001u;

    /* UDP: bind A to an ephemeral port, send from B, poll, receive. */
    int32_t a = C3("socket", SYS_NET_AF_INET, SYS_NET_SOCK_DGRAM, 0);
    int32_t b = C3("socket", SYS_NET_AF_INET, SYS_NET_SOCK_DGRAM, 0);
    assert(a > 0 && b > 0 && a != b);
    put_sockaddr(ADDR_A, LOOP, 0);
    assert(C3("bind", a, ADDR_A, 16) == 0);
    vm_write32(LEN, 16);
    assert(C3("getsockname", a, ADDR_A, LEN) == 0);
    uint16_t port_a = vm_read16(ADDR_A + 2);
    assert(port_a != 0 && vm_read8(ADDR_A + 1) == SYS_NET_AF_INET && vm_read32(LEN) == 16);

    memcpy(vm_base + BUF, "hello", 5);
    assert(call("sendto", b, BUF, 5, 0, ADDR_A, 16) == 5);

    vm_write32(POLLFD, (uint32_t)a);
    vm_write16(POLLFD + 4, SYS_NET_POLLIN);
    vm_write16(POLLFD + 6, 0xFFFF);
    assert(C3("socketpoll", POLLFD, 1, 1000) == 1);
    assert(vm_read16(POLLFD + 6) & SYS_NET_POLLIN);

    memset(vm_base + BUF, 0, 16);
    assert(call("recvfrom", a, BUF, 64, 0, ADDR_B, LEN) == 5);
    assert(memcmp(vm_base + BUF, "hello", 5) == 0);
    assert(vm_read32(ADDR_B + 4) == LOOP);

    /* Nothing queued: SO_NBIO and MSG_DONTWAIT both give -1 / EWOULDBLOCK (35). */
    assert((uint32_t)call("recvfrom", a, BUF, 64, SYS_NET_MSG_DONTWAIT, 0, 0) == 0x80010223u);
    assert(errno_cell() == SYS_NET_EWOULDBLOCK);
    vm_write32(OPT, 1);
    assert(C5("setsockopt", a, SYS_NET_SOL_SOCKET, SYS_NET_SO_NBIO, OPT, 4) == 0);
    assert((uint32_t)call("recvfrom", a, BUF, 64, 0, 0, 0) == 0x80010223u);
    assert(errno_cell() == SYS_NET_EWOULDBLOCK);
    vm_write32(LEN, 4);
    assert(C5("getsockopt", a, SYS_NET_SOL_SOCKET, SYS_NET_SO_NBIO, OPT, LEN) == 0);
    assert(vm_read32(OPT) == 1);

    /* TCP: listen, connect, accept, select for readability, round-trip. */
    int32_t l = C3("socket", SYS_NET_AF_INET, SYS_NET_SOCK_STREAM, 0);
    put_sockaddr(ADDR_A, LOOP, 0);
    assert(C3("bind", l, ADDR_A, 16) == 0);
    assert(C3("listen", l, 4, 0) == 0);
    assert(C3("getsockname", l, ADDR_A, LEN) == 0);
    int32_t c = C3("socket", SYS_NET_AF_INET, SYS_NET_SOCK_STREAM, 0);
    assert(C3("connect", c, ADDR_A, 16) == 0);
    int32_t srv = C3("accept", l, ADDR_B, LEN);
    assert(srv > 0 && vm_read32(ADDR_B + 4) == LOOP);

    memcpy(vm_base + BUF, "ping", 4);
    assert(call("send", c, BUF, 4, 0, 0, 0) == 4);
    memset(vm_base + RSET, 0, 128);
    vm_write32(RSET + (uint32_t)srv / 32 * 4, 1u << (srv % 32));
    vm_write64(TV, 1);       /* 1 s */
    vm_write64(TV + 8, 0);
    assert(C5("socketselect", srv + 1, RSET, 0, 0, TV) == 1);
    assert(vm_read32(RSET + (uint32_t)srv / 32 * 4) & (1u << (srv % 32)));
    memset(vm_base + BUF, 0, 16);
    assert(call("recv", srv, BUF, 16, 0, 0, 0) == 4);
    assert(memcmp(vm_base + BUF, "ping", 4) == 0);

    /* Address helpers and DNS. */
    strcpy((char*)vm_base + STR, "1.2.3.4");
    assert((uint32_t)call("inet_addr", STR, 0, 0, 0, 0, 0) == 0x01020304u);
    uint32_t s = (uint32_t)call("inet_ntoa", LOOP, 0, 0, 0, 0, 0);
    assert(strcmp((const char*)vm_base + s, "127.0.0.1") == 0);
    /* Real retail NID8AF3825E: AF_INET, source string, raw network bytes.
     * Guard bytes catch host-endian stores and output-length mistakes. */
    assert(ps3_compute_nid("inet_pton") == 0x8AF3825Eu);
    const char* addresses[] = {"127.0.0.1", "1.2.3.4", "0.0.0.0", "255.255.255.255"};
    const uint8_t expected[][4] = {{127,0,0,1},{1,2,3,4},{0,0,0,0},{255,255,255,255}};
    for (unsigned i=0;i<4;i++) {
        strcpy((char*)vm_base + STR, addresses[i]);
        memset(vm_base + BUF, 0xA5, 8);
        assert(C3("inet_pton", SYS_NET_AF_INET, STR, BUF+1) == 1);
        assert(memcmp(vm_base + BUF+1, expected[i], 4) == 0);
        assert(vm_base[BUF] == 0xA5 && vm_base[BUF+5] == 0xA5);
    }
    const char* invalid[] = {"", "1.2.3", "256.2.3.4", "127.1", "1.2.3.4 ", "::1", "host.example"};
    for (unsigned i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) {
        strcpy((char*)vm_base + STR, invalid[i]);
        memset(vm_base + BUF, 0xA5, 8);
        assert(C3("inet_pton", SYS_NET_AF_INET, STR, BUF+1) == 0);
        for (unsigned j=0;j<8;j++) assert(vm_base[BUF+j] == 0xA5);
    }
    /* Unknown families and invalid pointers fail; no fake valid address. */
    assert(C3("inet_pton", 99, STR, BUF+1) == -1 && errno_cell() == 47);
    assert(C3("inet_pton", SYS_NET_AF_INET, 0, BUF+1) == -1 && errno_cell() == 14);
    assert(C3("inet_pton", SYS_NET_AF_INET, STR, 0) == -1 && errno_cell() == 14);
    for (unsigned j=0;j<8;j++) assert(vm_base[BUF+j] == 0xA5);
    strcpy((char*)vm_base + STR, "localhost");
    uint32_t h = (uint32_t)call("gethostbyname", STR, 0, 0, 0, 0, 0);
    assert(h && vm_read32(h + 12) == 4);
    assert(vm_read32(vm_read32(vm_read32(h + 16))) == LOOP);   /* *h_addr_list[0] */

    /* P2P: the title binds its own IP and port 3658 with vport 1000; the host
     * socket lands on this instance's P2P port on every interface, so a peer
     * on loopback reaches it, and received addresses carry the vport back. */
    int32_t p2p = C3("socket", SYS_NET_AF_INET, 6 /* SOCK_DGRAM_P2P */, 0);
    put_sockaddr(ADDR_A, 0x0A000001u /* 10.0.0.1: not ours */, 3658);
    vm_write16(ADDR_A + 8, 1000);
    assert(C3("bind", p2p, ADDR_A, 16) == 0);
    vm_write32(LEN, 16);
    assert(C3("getsockname", p2p, ADDR_B, LEN) == 0);
    assert(vm_read16(ADDR_B + 2) == 36658 && vm_read32(ADDR_B + 4) == 0);
    put_sockaddr(ADDR_A, LOOP, 36658);
    memcpy(vm_base + BUF, "p2p", 3);
    assert(call("sendto", p2p, BUF, 3, 0, ADDR_A, 16) == 3);   /* to itself */
    assert(C3("socketpoll", POLLFD, 0, 0) == 0);
    vm_write32(POLLFD, (uint32_t)p2p);
    vm_write16(POLLFD + 4, SYS_NET_POLLIN);
    assert(C3("socketpoll", POLLFD, 1, 1000) == 1);
    assert(call("recvfrom", p2p, BUF, 64, 0, ADDR_B, LEN) == 3);
    assert(vm_read16(ADDR_B + 8) == 1000);

    /* The bound P2P datagram socket is np_psnr's to send probes and punches
     * from, and psnr's packets arriving on it never reach the title: a
     * control packet followed by the title's own data reads as the data. */
    {
        const uint8_t lo[4] = { 127, 0, 0, 1 };
        assert(s_sender);
        assert(s_sender("PSNR\x02zzzz", 9, lo, 36658) == 9);
        assert(s_sender("game", 4, lo, 36658) == 4);
        vm_write32(POLLFD, (uint32_t)p2p);
        vm_write16(POLLFD + 4, SYS_NET_POLLIN);
        assert(C3("socketpoll", POLLFD, 1, 1000) == 1);
        vm_write32(LEN, 16);
        assert(call("recvfrom", p2p, BUF, 64, 0, ADDR_B, LEN) == 4);
        assert(memcmp(vm_base + BUF, "game", 4) == 0);
    }
    assert(C1("socketclose", p2p) == 0);
    assert(!s_sender);   /* closing it unregisters */

    /* P2P streams: an instance's listener and the socket it connects out
     * with share its P2P port, so the peer accepts a connection whose source
     * port is the P2P port signaling reported -- titles check it. */
    /* Each run needs fresh TCP endpoints: macOS keeps the previous fixed
     * source/destination pair in TIME_WAIT when this fixture runs twice. */
    s_p2p_port = 0;
    int32_t l1 = C3("socket", SYS_NET_AF_INET, 10 /* SOCK_STREAM_P2P */, 0);
    put_sockaddr(ADDR_A, LOOP, 4099);
    assert(C3("bind", l1, ADDR_A, 16) == 0 && C1("listen", l1) == 0);
    vm_write32(LEN, 16);
    assert(C3("getsockname", l1, ADDR_B, LEN) == 0);
    uint16_t port_l1 = vm_read16(ADDR_B + 2);
    assert(port_l1 != 0);
    int32_t l2 = C3("socket", SYS_NET_AF_INET, 10, 0);
    int32_t out = C3("socket", SYS_NET_AF_INET, 10, 0);
    assert(C3("bind", l2, ADDR_A, 16) == 0 && C1("listen", l2) == 0);
    vm_write32(LEN, 16);
    assert(C3("getsockname", l2, ADDR_B, LEN) == 0);
    s_p2p_port = vm_read16(ADDR_B + 2);
    assert(s_p2p_port != 0 && s_p2p_port != port_l1);
    assert(C3("bind", out, ADDR_A, 16) == 0);
    vm_write32(LEN, 16);
    assert(C3("getsockname", out, ADDR_B, LEN) == 0 && vm_read16(ADDR_B + 2) == s_p2p_port);
    vm_write16(ADDR_A + 8, port_l1);            /* vport = the peer's P2P port */
    assert(C3("connect", out, ADDR_A, 16) == 0);
    vm_write32(LEN, 16);
    int32_t in = C3("accept", l1, ADDR_B, LEN);
    assert(in >= 0 && vm_read16(ADDR_B + 2) == s_p2p_port && vm_read16(ADDR_B + 8) == s_p2p_port);
    s_p2p_port = port_l1;

    /* A stream a peer opened through psnr's relay arrives as a connected host
     * socket: the P2P listener turns readable, and accept hands it out as the
     * peer connecting from its P2P port. */
    {
        struct sockaddr_in la;
        socklen_t ll = sizeof(la);
        host_socket_t hl = socket(AF_INET, SOCK_STREAM, 0), hc, hs;
        memset(&la, 0, sizeof(la));
        la.sin_family = AF_INET;
        la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        assert(bind(hl, (struct sockaddr*)&la, sizeof(la)) == 0 && listen(hl, 1) == 0);
        getsockname(hl, (struct sockaddr*)&la, &ll);
        hc = socket(AF_INET, SOCK_STREAM, 0);
        assert(connect(hc, (struct sockaddr*)&la, sizeof(la)) == 0);
        hs = accept(hl, NULL, NULL);
        host_closesocket(hl);

        const uint8_t peer[4] = { 203, 0, 113, 7 };
        assert(s_sink);   /* the P2P listener registered it */
        s_sink((int64_t)hs, peer, 40001);
        vm_write32(POLLFD, (uint32_t)l1);
        vm_write16(POLLFD + 4, SYS_NET_POLLIN);
        assert(C3("socketpoll", POLLFD, 1, 0) == 1 && (vm_read16(POLLFD + 6) & SYS_NET_POLLIN));
        vm_write32(LEN, 16);
        int32_t rs = C3("accept", l1, ADDR_B, LEN);
        assert(rs >= 0 && vm_read32(ADDR_B + 4) == 0xCB007107u);
        assert(vm_read16(ADDR_B + 2) == 40001 && vm_read16(ADDR_B + 8) == 40001);
        send(hc, "setup", 5, 0);
        assert(call("recv", rs, BUF, 64, 0, 0, 0) == 5 && !memcmp(vm_base + BUF, "setup", 5));
        assert(C1("socketclose", rs) == 0);
        host_closesocket(hc);

        /* The same while the title's thread is already blocked in accept:
         * it must wake for the relayed stream, not wait on the host
         * listener forever. */
        hl = socket(AF_INET, SOCK_STREAM, 0);
        la.sin_port = 0;
        assert(bind(hl, (struct sockaddr*)&la, sizeof(la)) == 0 && listen(hl, 1) == 0);
        ll = sizeof(la);
        getsockname(hl, (struct sockaddr*)&la, &ll);
        hc = socket(AF_INET, SOCK_STREAM, 0);
        assert(connect(hc, (struct sockaddr*)&la, sizeof(la)) == 0);
        s_late.fd = (int64_t)accept(hl, NULL, NULL);
        host_closesocket(hl);
        memcpy(s_late.ip, peer, 4);
        s_late.port = 40002;
        start_late_sink();
        vm_write32(LEN, 16);
        rs = C3("accept", l1, ADDR_B, LEN);   /* blocks until the sink runs */
        assert(rs >= 0 && vm_read16(ADDR_B + 8) == 40002);
        assert(C1("socketclose", rs) == 0);
        host_closesocket(hc);

        /* On a nonblocking listener, the relayed stream is nonblocking too,
         * as a directly accepted one is: a read with nothing waiting says
         * EWOULDBLOCK instead of hanging. */
        vm_write32(OPT, 1);
        assert(C5("setsockopt", l1, SYS_NET_SOL_SOCKET, SYS_NET_SO_NBIO, OPT, 4) == 0);
        hl = socket(AF_INET, SOCK_STREAM, 0);
        la.sin_port = 0;
        assert(bind(hl, (struct sockaddr*)&la, sizeof(la)) == 0 && listen(hl, 1) == 0);
        ll = sizeof(la);
        getsockname(hl, (struct sockaddr*)&la, &ll);
        hc = socket(AF_INET, SOCK_STREAM, 0);
        assert(connect(hc, (struct sockaddr*)&la, sizeof(la)) == 0);
        hs = accept(hl, NULL, NULL);
        host_closesocket(hl);
        s_sink((int64_t)hs, peer, 40003);
        vm_write32(LEN, 16);
        rs = C3("accept", l1, ADDR_B, LEN);
        assert(rs >= 0);
        assert((uint32_t)call("recv", rs, BUF, 64, 0, 0, 0) == 0x80010223u);   /* EWOULDBLOCK */
        assert(C1("socketclose", rs) == 0);
        host_closesocket(hc);
    }
    assert(C1("socketclose", in) == 0 && C1("socketclose", out) == 0);
    assert(C1("socketclose", l2) == 0 && C1("socketclose", l1) == 0);

    /* A bad fd is EBADF (9), and closing works. */
    assert((uint32_t)C1("socketclose", 99) == 0x80010209u && errno_cell() == SYS_NET_EBADF);
    assert(C1("socketclose", a) == 0 && C1("socketclose", b) == 0);
    assert(C1("socketclose", c) == 0 && C1("socketclose", srv) == 0 && C1("socketclose", l) == 0);

    test_native_transport();
    printf("test_sys_net: all passed\n");
    return 0;
}
