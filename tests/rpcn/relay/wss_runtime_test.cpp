#include <vector>
#include <algorithm>
#include "rpcn/client.h"
#include "rpcn/peer_queue.h"
#include "rpcn/relay_transport.h"
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
using namespace tb::rpcn;
namespace {
relay::Bytes initial;
std::string ca;
std::atomic<unsigned> refreshes = 0;
} // namespace
namespace tb::rpcn {
Status status() { return {State::online, "FixturePlayer", 1, "fixture", ConnectionError::none, 3}; }
Relationships relationships() {
    Relationships r;
    r.generation = 1;
    return r;
}
std::string server_ca() { return ca; }
std::future<Reply> submit(Request command, std::vector<unsigned char>) {
    std::promise<Reply> p;
    auto f = p.get_future();
    if (command == Request::relay_allocate)
        p.set_value({initial});
    else if (command == Request::relay_refresh) {
        ++refreshes;
        relay::Bytes reply{0, 60, 0, 0, 0, 32, 0};
        reply.insert(reply.end(), 32, 'q');
        p.set_value({reply});
    } else
        p.set_value({{0}});
    return f;
}
} // namespace tb::rpcn
int main(int argc, char **argv) {
    if (argc != 3 && argc != 4)
        return 2;
    const bool latency = argc == 4 && std::string(argv[3]) == "latency";
    std::ifstream input(argv[1], std::ios::binary), cert(argv[2], std::ios::binary);
    initial = {std::istreambuf_iterator<char>(input), {}};
    ca = {std::istreambuf_iterator<char>(cert), {}};
    relay_enter_room(std::span(reinterpret_cast<const unsigned char *>("NPUB30154_00"), 12), 1);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    bool sent = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (relay_local_address()) {
            auto destination = relay_install_peer("Other", {2, 2});
            if (destination && refreshes && !sent)
                sent = relay_send("data", 4, *destination) == 4;
        }
        unsigned char b[32];
        PeerAddress source;
        auto n = peer_queue_receive(b, sizeof(b), false, source);
        if (n == 4 && std::string(reinterpret_cast<char *>(b), 4) == "data" &&
            source.ip == std::array<unsigned char, 4>{198, 18, 0, 2}) {
            if (latency) {
                // The worker must forward a game send and deliver the echo when they
                // happen, not on a polling tick (previously up to 10 ms each way).
                std::vector<double> trips;
                auto destination = relay_install_peer("Other", {2, 2});
                for (int i = 0; i < 20 && destination; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(7));
                    const auto start = std::chrono::steady_clock::now();
                    if (relay_send("data", 4, *destination) != 4)
                        break;
                    while (std::chrono::steady_clock::now() - start < std::chrono::seconds(1)) {
                        if (peer_queue_receive(b, sizeof(b), false, source) == 4) {
                            trips.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::microseconds(100));
                    }
                }
                relay_leave_room(1);
                if (trips.size() != 20) {
                    std::cerr << "latency echoes missing: " << trips.size() << '\n';
                    return 3;
                }
                std::sort(trips.begin(), trips.end());
                std::cout << "relay worker round trip median " << trips[10] << " ms, max " << trips.back() << " ms\n";
                return trips[10] < 4.0 ? 0 : 4;
            }
            relay_leave_room(1);
            std::cout << "PASS: runtime renews consumed ticket and delivers through the guest queue\n";
            return refreshes == 1 ? 0 : 3;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::cerr << "runtime WSS recovery timed out\n";
    return 3;
}
