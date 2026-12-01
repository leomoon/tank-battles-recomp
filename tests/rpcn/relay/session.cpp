#include "rpcn/client.h"
#include <chrono>
#include <cstdio>
#include <thread>
int main(int argc, char **argv) {
    if ((argc != 2 && argc != 3) || !tb::rpcn::start(argv[1]))
        return 2;
    if (argc == 3) {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        tb::rpcn::stop();
        std::puts("cancelled");
        return 0;
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (std::chrono::steady_clock::now() < deadline) {
        auto status = tb::rpcn::status();
        if (status.state == tb::rpcn::State::offline) {
            tb::rpcn::stop();
            return 3;
        }
        if (status.state == tb::rpcn::State::online) {
            std::printf("capabilities=%u\n", status.relay_capabilities);
            tb::rpcn::stop();
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    tb::rpcn::stop();
    return 1;
}
