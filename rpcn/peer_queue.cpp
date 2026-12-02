#include "peer_queue.h"
#include "relay_metrics.h"
#include "external/ps3recomp/libs/network/np_peer_transport.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
namespace tb::rpcn {
namespace {
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket invalid = -1;
void close_socket(Socket s) { close(s); }
#endif
using Clock = std::chrono::steady_clock;
struct Queue {
    std::mutex mutex;
    Socket reader = invalid, writer = invalid;
    bool winsock = false;
    size_t bytes = 0;
    uint64_t generation = 0;
    struct Packet {
        PeerAddress source;
        std::vector<unsigned char> payload;
        Clock::time_point at;
    };
    std::deque<Packet> packets;
    Queue() {
#ifdef _WIN32
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data))
            throw std::runtime_error("Peer queue Winsock startup failed");
        winsock = true;
#endif
        reader = ::socket(AF_INET, SOCK_DGRAM, 0);
        writer = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifdef _WIN32
        int length = sizeof(address);
#else
        socklen_t length = sizeof(address);
#endif
        if (reader == invalid || writer == invalid ||
            ::bind(reader, reinterpret_cast<sockaddr *>(&address), sizeof(address)) ||
            getsockname(reader, reinterpret_cast<sockaddr *>(&address), &length) ||
            ::connect(writer, reinterpret_cast<sockaddr *>(&address), sizeof(address)))
            fail();
        sockaddr_in writer_address{};
        length = sizeof(writer_address);
        if (getsockname(writer, reinterpret_cast<sockaddr *>(&writer_address), &length) ||
            ::connect(reader, reinterpret_cast<sockaddr *>(&writer_address), sizeof(writer_address)))
            fail();
#ifdef _WIN32
        u_long mode = 1;
        if (ioctlsocket(reader, FIONBIO, &mode) || ioctlsocket(writer, FIONBIO, &mode))
            fail();
#else
        if (fcntl(reader, F_SETFL, O_NONBLOCK) < 0 || fcntl(writer, F_SETFL, O_NONBLOCK) < 0)
            fail();
#endif
    }
    [[noreturn]] void fail() {
        if (reader != invalid)
            close_socket(reader);
        if (writer != invalid)
            close_socket(writer);
#ifdef _WIN32
        if (winsock)
            WSACleanup();
#endif
        throw std::runtime_error("Cannot create peer queue wake sockets");
    }
    ~Queue() {
        close_socket(reader);
        close_socket(writer);
#ifdef _WIN32
        if (winsock)
            WSACleanup();
#endif
    }
    void discard() {
        bytes -= packets.front().payload.size();
        packets.pop_front();
    }
    void drain() {
        char buffer[32];
        while (::recv(reader, buffer, sizeof(buffer), 0) >= 0) {
        }
    }
};
Queue &queue() {
    static Queue value;
    return value;
}
} // namespace
uint64_t peer_queue_generation() {
    auto &q = queue();
    std::lock_guard guard(q.mutex);
    return q.generation;
}
bool peer_queue_push(PeerAddress source, std::span<const unsigned char> payload, uint64_t generation) {
    auto &q = queue();
    std::lock_guard guard(q.mutex);
    if ((generation != UINT64_MAX && generation != q.generation) || payload.size() > 65507 ||
        q.packets.size() >= 256 || q.bytes + payload.size() > 1024 * 1024)
        {relay_metric(2,0,q.packets.size());return false;}
    bool empty = q.packets.empty();
    relay_packet_trace(2,payload.data(),payload.size());
    q.packets.push_back({source, {payload.begin(), payload.end()}, Clock::now()});
    q.bytes += payload.size();
    if (empty) {
        const char wake = 1;
        ::send(q.writer, &wake, 1, 0);
    }
    return true;
}
int32_t peer_queue_receive(void *buffer, uint32_t size, bool peek, PeerAddress &source,
                           std::optional<PeerAddress> connected) {
    auto &q = queue();
    std::lock_guard guard(q.mutex);
    while (!q.packets.empty() && (Clock::now() - q.packets.front().at > std::chrono::seconds(1) ||
                                  (connected && q.packets.front().source != *connected)))
        {relay_metric(3,0,q.packets.size());q.discard();}
    if (q.packets.empty()) {
        q.drain();
        return NP_PEER_WOULD_BLOCK;
    }
    const auto &p = q.packets.front();
    source = p.source;
    auto count = std::min<size_t>(size, p.payload.size());
    if (count)
        std::memcpy(buffer, p.payload.data(), count);
    if (!peek) {
        relay_packet_trace(3,p.payload.data(),p.payload.size());
        if(relay_metrics_enabled())relay_metric(1,std::chrono::duration<double,std::micro>(Clock::now()-p.at).count(),q.packets.size());
        q.discard();
        if (q.packets.empty())
            q.drain();
    }
    return static_cast<int32_t>(count);
}
int64_t peer_queue_wake_socket() { return static_cast<int64_t>(queue().reader); }
void peer_queue_discard(PeerAddress source) {
    auto &q = queue();
    std::lock_guard guard(q.mutex);
    std::erase_if(q.packets, [&](const auto &p) {
        if (p.source != source)
            return false;
        q.bytes -= p.payload.size();
        return true;
    });
    if (q.packets.empty())
        q.drain();
}
void peer_queue_clear() {
    auto &q = queue();
    std::lock_guard guard(q.mutex);
    ++q.generation;
    q.packets.clear();
    q.bytes = 0;
    q.drain();
}
} // namespace tb::rpcn
