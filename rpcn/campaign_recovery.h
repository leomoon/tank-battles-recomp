#pragma once
#include "campaign_session.h"
#include <atomic>

namespace tb::rpcn::campaign {
inline std::atomic<uint64_t> transport_failure_epoch{0};
inline void transport_failed(uint64_t epoch) {
    auto observed=transport_failure_epoch.load(std::memory_order_acquire);
    while (epoch>observed && !transport_failure_epoch.compare_exchange_weak(
        observed,epoch,std::memory_order_acq_rel)) {}
}

// A wait begins on an attempted transition, never while the user is reading
// a briefing or selecting a mission. Repeated polls cannot extend its budget.
class ControlWait {
    std::optional<std::chrono::steady_clock::time_point> deadline;
public:
    void reset() {deadline.reset();}
    bool expired(std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now()) {
        if (!deadline) deadline=now+std::chrono::seconds(30);
        return now>=*deadline;
    }
};

// A room-member departure is terminal. Ordinary packet delay is handled by the
// existing transport and never appears here as a replacement Campaign session.
class Recovery {
    std::optional<Selection> remembered;
    uint64_t retired=0;
    bool terminal=false;
public:
    void observe(const std::optional<Selection>& current,bool failed=false) {
        if (current && current->epoch!=retired && current->room && current->peer_present) {
            if (!remembered || remembered->epoch!=current->epoch) {remembered=current;terminal=false;}
        }
        if (remembered && (!current || current->epoch!=remembered->epoch ||
            !current->peer_present || failed)) terminal=true;
    }
    bool pending() const {return terminal && remembered.has_value();}
    const std::optional<Selection>& session() const {return remembered;}
    void dismiss() {
        if (remembered) retired=remembered->epoch;
        remembered.reset();terminal=false;
    }
};
}
