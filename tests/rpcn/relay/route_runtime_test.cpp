#include "external/ps3recomp/libs/network/np_peer_transport.h"
#include "rpcn/client.h"
#include "rpcn/peer_queue.h"
#include "rpcn/relay_transport.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
using namespace tb::rpcn;
using namespace std::chrono_literals;
namespace {
std::promise<Reply> allocation_promise;
std::atomic<bool> allocation_requested = false;
std::mutex requests_lock;
std::deque<relay::Bytes> requests;
void put(relay::Bytes &b, uint64_t v, size_t n) {
    for (size_t i = 0; i < n; ++i)
        b.push_back(v >> (i * 8));
}
relay::Bytes allocation_reply() {
    relay::Bytes b{0};
    b.insert(b.end(), 16, 1);
    b.insert(b.end(), 16, 2);
    put(b, 1, 8);
    put(b, 1, 2);
    put(b, 1, 8);
    put(b, 60, 4);
    put(b, 65507, 4);
    put(b, 1200, 2);
    put(b, 1, 2);
    put(b, 1, 2);
    std::string host = "127.0.0.1";
    put(b, host.size(), 2);
    b.insert(b.end(), host.begin(), host.end());
    put(b, 9, 2);
    put(b, 0, 2);
    b.insert(b.end(), 72, 3);
    put(b, 0, 2);
    return b;
}
void require(bool okay) {
    if (!okay)
        throw std::runtime_error("route runtime invariant failed");
}
relay::Bytes request() {
    auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard guard(requests_lock);
            if (!requests.empty()) {
                auto b = std::move(requests.front());
                requests.pop_front();
                return b;
            }
        }
        std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("route proposal timed out");
}
} // namespace
namespace tb::rpcn {
Status status() { return {State::online, "FixturePlayer", 1, "fixture", ConnectionError::none, 1}; }
Relationships relationships() {
    Relationships r;
    r.generation = 1;
    return r;
}
std::string server_ca() { return {}; }
std::future<Reply> submit(Request command, std::vector<unsigned char> body) {
    std::promise<Reply> promise;
    auto future = promise.get_future();
    if (command == Request::relay_allocate) {
        auto pending = allocation_promise.get_future();
        allocation_requested = true;
        return pending;
    } else {
        if (command == Request::relay_route) {
            std::lock_guard guard(requests_lock);
            requests.push_back(body);
        }
        promise.set_value({{0}});
    }
    return future;
}
} // namespace tb::rpcn
int main(int argc,char**) {
    try {
        const PeerAddress physical{{127, 0, 0, 1}, 40000};
        relay_enter_room(std::span(reinterpret_cast<const unsigned char *>("NPUB30154_00"), 12), 1);
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (!allocation_requested && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(2ms);
        require(allocation_requested && !relay_local_address());
        relay::Bytes ready;
        ready.insert(ready.end(), 16, 1);
        ready.insert(ready.end(), 16, 2);
        put(ready, 2, 2);
        put(ready, 2, 8);
        put(ready, 1, 8);
        put(ready, 5, 2);
        ready.insert(ready.end(), {'O', 't', 'h', 'e', 'r'});
        relay_peer_ready(ready);
        allocation_promise.set_value({allocation_reply()});
        while (!relay_local_address() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(2ms);
        require(relay_local_address().has_value());
        const auto logical = relay_peer_address("Other");
        require(logical.has_value());
        relay_candidate("Other", physical, true, 100);
        auto proposal = request();
        require(proposal.size() == 51 && proposal.back() == 1);
        require(relay_route_info("Other").route == 0);
        require(relay_send("payload", 7, *logical) == NP_PEER_WOULD_BLOCK);
        relay_route_ack(proposal);
        require(relay_route_info("Other").route == 1);
        relay_set_direct_sender(
            [](const void *data, uint32_t size, PeerAddress target, uint64_t revision) -> int32_t {
                require(relay_direct_current(target, revision));
                require(target == PeerAddress{{127, 0, 0, 1}, 40000});
                require(std::string(static_cast<const char *>(data), size) == "payload");
                return size;
            });
        require(relay_send("payload", 7, *logical) == 7);
        relay_ingest(physical, std::span(reinterpret_cast<const unsigned char *>("reply"), 5));
        unsigned char data[16];
        PeerAddress source;
        require(peer_queue_receive(data, 16, false, source) == 5 && source == *logical);
        if(argc>1) {
            std::this_thread::sleep_for(8100ms);
            relay_candidate("Other",*logical,true,200);
            auto recovery=proposal;recovery[42]=2;recovery.back()=0;relay_route_ack(recovery);
        } else {
            relay_set_direct_sender([](const void*,uint32_t,PeerAddress,uint64_t)->int32_t{return NP_PEER_UNREACHABLE;});
            require(relay_send("lost",4,*logical)==4);
            require(relay_route_info("Other").route==0);
            relay_candidate("Other",physical,false,0);
            relay_candidate("Other",*logical,true,200);
        }
        proposal = request();
        require(proposal.back() == 2 && proposal[42] == 2);
        require(relay_route_info("Other").route == 0);
        auto wrong = proposal;
        wrong[16] ^= 1;
        relay_route_ack(wrong);
        require(relay_route_info("Other").route == 0);
        relay_route_ack(proposal);
        require(relay_route_info("Other").route == 2 && relay_route_info("Other").logical == *logical);
        auto stale = proposal;
        stale[42] = 1;
        stale.back() = 1;
        relay_route_ack(stale);
        require(relay_route_info("Other").route == 2);
        relay_ingest(physical, std::span(reinterpret_cast<const unsigned char *>("late"), 4));
        require(peer_queue_receive(data, 16, false, source) == NP_PEER_WOULD_BLOCK);
        relay_leave_room(1);
        require(!relay_peer_address("Other"));
        relay_route_ack(proposal);
        require(relay_route_info("Other").route == 0);
        std::cout
            << "PASS: two-sided commit, direct delivery, stale rejection and stable recovery identity\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
