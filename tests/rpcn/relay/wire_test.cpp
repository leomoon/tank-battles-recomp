#include "rpcn/relay_routes.h"
#include "rpcn/relay_transport.h"
#include "rpcn/relay_wire.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
using namespace tb::rpcn::relay;
int main(int argc, char **argv) {
    Routes routes;
    auto first = routes.install("PeerA", {16, 100});
    auto second = routes.install("PeerB", {32, 200});
    assert(first && second && first != second);
    assert(routes.resolve(*first) == (Member{16, 100}));
    assert(!routes.install("PeerC", {16, 300}));
    assert(Routes::synthetic(*first));
    assert(!routes.erase_member({16, 999}));
    assert(routes.erase_member({16, 100}) == std::optional<std::string>("PeerA"));
    assert(!routes.resolve(*first));
    assert(routes.install("PeerA", {16, 300}));
    routes.clear();
    assert(!routes.resolve(*first));
    Allocation a;
    for (size_t i = 0; i < 32; ++i) {
        a.up[i] = i;
        a.down[i] = i + 32;
    }
    a.id.fill(1);
    a.epoch.fill(2);
    a.up_prefix = {1, 2, 3, 4};
    a.down_prefix = {5, 6, 7, 8};
    a.member = {1, 3};
    Frame f{3, 8, {2, 4}, {1, 2, 3, 4}};
    auto bytes = seal(a, true, f);
    auto decoded = open(a, true, bytes);
    assert(decoded.payload == f.payload);
    assert(decoded.member == f.member);
    for (size_t i = 0; i < bytes.size(); ++i) {
        auto bad = bytes;
        bad[i] ^= 1;
        bool failed = false;
        try {
            open(a, true, bad);
        } catch (...) {
            failed = true;
        }
        assert(failed);
    }
    ReplayWindow w;
    assert(w.accept(8));
    assert(w.accept(7));
    assert(!w.accept(8));
    assert(w.accept(100));
    assert(w.accept(40));
    assert(!w.accept(40));
    assert(w.accept(300));
    assert(!w.accept(100));
    assert(greeting(Bytes{34, 0, 0, 0}, false) == 0);
    assert(greeting(Bytes{34, 0, 0, 0, 'R', 'L', 'Y', '1', 1, 0, 3, 0}, true) == 3);
    if (argc == 2) {
        std::ifstream input(argv[1], std::ios::binary);
        Bytes reply{std::istreambuf_iterator<char>(input), {}};
        auto allocation_data = allocation(reply);
        for (size_t n = 0; n < reply.size(); ++n) {
            bool failed = false;
            try {
                allocation(std::span(reply.data(), n));
            } catch (...) {
                failed = true;
            }
            assert(failed);
        }
        UdpBinding binding(allocation_data);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!binding.ready() && std::chrono::steady_clock::now() < deadline)
            binding.pump();
        assert(binding.ready());
        // Lobby traffic can be silent until the five-second keepalive. Do not
        // invalidate a healthy binding and spuriously switch the whole allocation to WSS.
        const auto idle_until=std::chrono::steady_clock::now()+std::chrono::seconds(6);
        while(std::chrono::steady_clock::now()<idle_until) {
            binding.pump();
            assert(binding.ready());
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    std::cout << "PASS: relay wire authentication, replay window and binding\n";
}
