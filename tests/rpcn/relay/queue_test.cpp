#include "external/ps3recomp/libs/network/np_peer_transport.h"
#include "rpcn/peer_queue.h"
#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif
#include <cassert>
#include <cstring>
#include <thread>
using namespace tb::rpcn;
int main() {
    PeerAddress peer{{198, 18, 0, 16}, 3658}, source{};
    char buffer[20]{};
    const unsigned char data[] = {'g', 'a', 'm', 'e'};
    peer_queue_clear();
    auto generation = peer_queue_generation();
    assert(peer_queue_push(peer, data, generation));
#ifdef _WIN32
    WSAPOLLFD ready{static_cast<SOCKET>(peer_queue_wake_socket()), POLLIN, 0};
    assert(WSAPoll(&ready, 1, 100) == 1);
#else
    pollfd ready{static_cast<int>(peer_queue_wake_socket()), POLLIN, 0};
    assert(poll(&ready, 1, 100) == 1);
#endif
    assert(peer_queue_receive(buffer, 2, true, source) == 2 && source == peer && !memcmp(buffer, "ga", 2));
    assert(peer_queue_receive(buffer, 2, true, source) == 2 && !memcmp(buffer, "ga", 2));
    assert(peer_queue_receive(buffer, 20, false, source) == 4 && !memcmp(buffer, "game", 4));
    assert(peer_queue_receive(buffer, 20, false, source) == NP_PEER_WOULD_BLOCK);
    assert(peer_queue_push(peer, {}));
    assert(peer_queue_receive(buffer, 20, false, source) == 0 && source == peer);
    for (unsigned i = 0; i < 256; ++i)
        assert(peer_queue_push(peer, data));
    assert(!peer_queue_push(peer, data));
    peer_queue_clear();
    assert(!peer_queue_push(peer, data, generation));
    auto wrong = peer;
    wrong.port = 1;
    assert(peer_queue_push(wrong, data));
    assert(peer_queue_push(peer, data));
    assert(peer_queue_receive(buffer, 20, false, source, peer) == 4 && source == peer);
    peer_queue_clear();
    std::thread producer([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        peer_queue_push(peer, data);
    });
#ifdef _WIN32
    assert(WSAPoll(&ready, 1, 1000) == 1);
#else
    assert(poll(&ready, 1, 1000) == 1);
#endif
    producer.join();
    assert(peer_queue_receive(buffer, 20, false, source) == 4);
    peer_queue_clear();
}
