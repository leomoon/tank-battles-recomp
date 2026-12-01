#pragma once

#include <atomic>
#include <memory>
#include <thread>
#include <utility>

namespace tb::rpcn {

// The RPCN worker only needs cooperative cancellation. Keep it independent of
// libc++'s optional/experimental C++20 jthread implementation on macOS.
class WorkerStopToken {
public:
    WorkerStopToken() = default;
    bool stop_requested() const {
        return flag_ && flag_->load(std::memory_order_relaxed);
    }
private:
    friend class Worker;
    explicit WorkerStopToken(std::shared_ptr<std::atomic_bool> flag)
        : flag_(std::move(flag)) {}
    std::shared_ptr<std::atomic_bool> flag_;
};

class Worker {
public:
    Worker() = default;
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    ~Worker() { finish(); }

    template<class Function>
    void start(Function function) {
        finish();
        auto flag = std::make_shared<std::atomic_bool>(false);
        std::thread next([function = std::move(function), token = WorkerStopToken(flag)]() mutable {
            function(token);
        });
        flag_ = std::move(flag);
        thread_ = std::move(next);
    }
    bool joinable() const { return thread_.joinable(); }
    void request_stop() {
        if (flag_) flag_->store(true, std::memory_order_relaxed);
    }
    void join() { thread_.join(); }
private:
    void finish() {
        if (joinable()) {
            request_stop();
            join();
        }
    }
    std::shared_ptr<std::atomic_bool> flag_;
    std::thread thread_;
};

} // namespace tb::rpcn
