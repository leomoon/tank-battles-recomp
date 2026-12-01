#include "rpcn/relay_transport.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
using namespace tb::rpcn::relay;
int main(int argc, char **argv) {
    try {
        if (argc != 3)
            return 2;
        std::ifstream input(argv[1], std::ios::binary), cert(argv[2], std::ios::binary);
        Bytes reply{std::istreambuf_iterator<char>(input), {}};
        std::string ca{std::istreambuf_iterator<char>(cert), {}};
        auto a = allocation(reply);
        WssBinding binding(a, ca);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(7);
        bool sent = false;
        unsigned received = 0;
        const std::array<size_t, 3> sizes{0, 4096, 65507};
        while (std::chrono::steady_clock::now() < deadline) {
            auto packets = binding.pump();
            if (binding.ready() && !sent) {
                for (auto n : sizes)
                    if (!binding.send({2, 2}, Bytes(n, 42)))
                        throw std::runtime_error("send rejected");
                sent = true;
            }
            for (const auto &packet : packets) {
                if (received >= sizes.size() || packet.sender != Member{2, 2} ||
                    packet.payload != Bytes(sizes[received], 42))
                    throw std::runtime_error("datagram changed");
                ++received;
            }
            if (received == sizes.size()) {
                std::cout << "PASS: WSS authentication and complete datagrams\n";
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("WSS fixture deadline");
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 3;
    }
}
