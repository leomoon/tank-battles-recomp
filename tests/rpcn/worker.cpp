#include "rpcn/worker.h"
#include <future>
#include <stdexcept>
#include <chrono>

using namespace std::chrono_literals;
static void check(bool value) {
    if (!value) throw std::runtime_error("RPCN worker lifecycle check failed");
}
int main() {
    tb::rpcn::WorkerStopToken old;
    {
        tb::rpcn::Worker worker;
        check(!worker.joinable());
        std::promise<tb::rpcn::WorkerStopToken> ready;
        auto token = ready.get_future();
        worker.start([&](auto stop) {
            ready.set_value(stop);
            while (!stop.stop_requested()) std::this_thread::yield();
        });
        check(token.wait_for(5s) == std::future_status::ready);
        old = token.get();
        check(!old.stop_requested());
        worker.request_stop();
        worker.join();
        check(old.stop_requested());
        std::promise<bool> retried;
        auto result = retried.get_future();
        worker.start([&](auto stop) { retried.set_value(!stop.stop_requested()); });
        check(result.wait_for(5s) == std::future_status::ready && result.get());
        worker.join();
        worker.start([](auto stop) {
            while (!stop.stop_requested()) std::this_thread::yield();
        });
        // Destruction must stop and join the running worker.
    }
    check(old.stop_requested());
    check(!tb::rpcn::WorkerStopToken{}.stop_requested());
}
