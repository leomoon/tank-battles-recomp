#pragma once
#include "online_pause_transport.h"
#include <functional>

namespace tb::rpcn::online_pause {
enum class Admission {run,frozen,parked};
using Sender=std::function<Queued(const Record&,bool retry)>;

// Runs on the title thread. Polling controls requires no gameplay producer.
// Native integration supplies admitted frames separately and keeps servicing
// this driver while Admission::parked retains the current native input frame.
class Driver {
    Coordinator coordinator_;
    Member local_=0;
    Frame lead_=30;
    bool failed_=false;
    std::optional<Record> activation_,deferred_release_,owner_release_;
    std::array<std::optional<Record>,8> outgoing_{};
    bool emit(const Record&,const Sender&);
    void prepared(const Prepare&,const Sender&);
    void missed_boundary(Frame,const Sender&);
    void settle(const Sender&);
public:
    bool open(const Binding&,Member local,std::span<const Member>,Frame lead=30);
    void retire();
    const Coordinator& coordinator()const{return coordinator_;}
    bool failed()const{return failed_;}
    bool ready_to_start()const{return !failed_ && coordinator_.can_start();}
    void poll(std::span<const Received>,std::span<const SendResult>,const Sender&);
    void retry(const Sender&);
    bool request(bool paused,const Sender&);
    Admission admit(Frame,const Sender&);
};
}
