#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Optional native transport. Set during startup before guest threads run.
 * take_socket transfers a bound direct datagram socket to sysNet; close
 * notification precedes its host close. The owner reads that socket only
 * before handoff; sysNet reads it afterward. filter consumes control packets.
 * Relay sockets retain their own receive owner and feed the decoded queue.
 * wake_socket is borrowed and must never be closed by sysNet. */
#define NP_PEER_TRANSPORT_ABI 3u
/* send() returns guest payload bytes, or one of these explicit outcomes. */
#define NP_PEER_PASS (-1)
#define NP_PEER_WOULD_BLOCK (-2)
#define NP_PEER_UNREACHABLE (-3)
#define NP_PEER_TOO_LARGE (-4)
typedef struct np_peer_transport {
    uint32_t abi_version;
    int64_t (*take_socket)(void);
    int (*filter)(const void*, uint32_t, const uint8_t[4], uint16_t);
    void (*closed)(void);
    /* Native pointers, host-order port. Never receives a guest memory address. */
    int32_t (*send)(const void*, uint32_t, const uint8_t[4], uint16_t);
    /* 1: logical endpoint, 0: ordinary address; no I/O. */
    int (*logical)(const uint8_t[4], uint16_t);
    /* Decoded queue; peer filter is NULL for unconnected sockets. */
    int32_t (*receive)(void*,uint32_t,int peek,uint8_t[4],uint16_t*,const uint8_t*,uint16_t);
    void (*enqueue)(const void*,uint32_t,const uint8_t[4],uint16_t);
    int64_t (*wake_socket)(void);
} np_peer_transport;
void np_set_peer_transport(const np_peer_transport* transport);
#ifdef __cplusplus
}
#endif
