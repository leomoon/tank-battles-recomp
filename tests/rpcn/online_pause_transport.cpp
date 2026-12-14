#include "rpcn/online_pause_transport.h"
#include <cassert>
#include <vector>
using namespace tb::rpcn::online_pause;
namespace {
constexpr std::array<Member,4> members{16,33,71,405};
constexpr Binding binding{123,456,1,1,16};
Record preparation(uint64_t serial=1) {return {Kind::prepare,binding,serial,120,0,0,true};}
void codec() {
    for(auto kind:{Kind::capability,Kind::activate,Kind::activation_ack,Kind::request,
                   Kind::prepare,Kind::arrived,Kind::missed,Kind::release})for(bool paused:{false,true}) {
        Record r{kind,binding};
        if(kind==Kind::capability)r.capability=version;
        if(kind>=Kind::request)r.paused=paused;
        if(kind>=Kind::prepare){r.serial=1;r.frame=120;}
        if(kind==Kind::arrived)r.observed=r.frame;
        if(kind==Kind::missed)r.observed=r.frame+5;
        const auto bytes=encode(r);assert(bytes && decode(*bytes)==r);
        for(unsigned size=0;size<wire_size;++size)assert(!decode(std::span(*bytes).first(size)));
        auto oversized=std::vector<uint8_t>(bytes->begin(),bytes->end());oversized.push_back(0);assert(!decode(oversized));
        auto bad=*bytes;bad[0]^=1;assert(!decode(bad));
        bad=*bytes;bad[5]=version+1;assert(!decode(bad));
        bad=*bytes;bad[5]=version-1;assert(!decode(bad));
        bad=*bytes;bad[6]=0;assert(!decode(bad));
        bad=*bytes;bad[6]=255;assert(!decode(bad));
        bad=*bytes;bad[7]=2;assert(!decode(bad));
        for(unsigned offset=60;offset<64;++offset){bad=*bytes;bad[offset]=1;assert(!decode(bad));}
    }
    auto r=preparation();r.serial=0;assert(!encode(r));
    r=preparation();r.frame=0;assert(!encode(r));
    r=preparation();r.observed=1;assert(!encode(r));
    r=preparation();r.capability=1;assert(!encode(r));
    r=preparation();r.kind=Kind::arrived;r.observed=119;assert(!encode(r));
    r.kind=Kind::missed;assert(!encode(r));
    for(unsigned field=0;field<5;++field) {
        r=preparation();
        if(field==0)r.binding.session=0;
        if(field==1)r.binding.room=0;
        if(field==2)r.binding.round=0;
        if(field==3)r.binding.roster_revision=0;
        if(field==4)r.binding.owner=0;
        assert(!encode(r));
    }
    r={Kind::capability,binding};r.capability=version+1;
    assert(decode(*encode(r))==r); // Preserve unsupported capability reports for negotiation.
}
void routing() {
    for(unsigned count=2;count<=4;++count) {
        Mailbox host,guest;
        assert(host.open(binding,members[0],std::span(members).first(count)));
        assert(guest.open(binding,members[1],std::span(members).first(count)));
        assert(!host.open(binding,members[0],std::span(members).first(count)));
        const Record request{Kind::request,binding,0,0,0,0,true};
        const auto bytes=*encode(request);
        assert(host.receive(members[1],bytes)==Queued::queued);
        assert(host.receive(members[1],bytes)==Queued::duplicate);
        auto changed=request;changed.paused=false;assert(host.receive(members[1],*encode(changed))==Queued::rejected);
        assert(host.receive(999,bytes)==Queued::rejected);
        assert(host.receive(0,bytes)==Queued::rejected);
        assert(host.receive(members[0],bytes)==Queued::rejected);
        assert(guest.receive(members[0],bytes)==Queued::rejected); // Not a request to the owner.
        const auto got=host.take_received();assert(got.size()==1 && got[0].sender==members[1] && got[0].record==request);
        assert(host.take_received().empty());
        const auto p=preparation();
        assert(guest.receive(members[0],*encode(p))==Queued::queued);
        assert(guest.receive(members[1],*encode(p))==Queued::rejected);
        if(count>2)assert(guest.receive(members[2],*encode(p))==Queued::rejected); // Member cannot impersonate owner.
        for(unsigned field=0;field<5;++field) {
            auto stale=p;
            if(field==0)++stale.binding.session;
            if(field==1)++stale.binding.room;
            if(field==2)++stale.binding.round;
            if(field==3)++stale.binding.roster_revision;
            if(field==4)stale.binding.owner=members[1];
            assert(guest.receive(members[0],*encode(stale))==Queued::rejected);
            assert(host.queue(stale)==Queued::rejected);
        }
        assert(host.queue(p)==Queued::queued);assert(host.queue(p)==Queued::duplicate);
        assert(guest.queue(p)==Queued::rejected);
        assert(guest.queue(request)==Queued::queued);
        host.close();guest.close();
        assert(host.receive(members[1],bytes)==Queued::rejected);
        assert(host.queue(p)==Queued::rejected && !host.next_send());
        assert(host.take_received().empty() && host.take_results().empty());
    }
}
void bounds_and_completion() {
    Mailbox host,guest;assert(host.open(binding,16,members));assert(guest.open(binding,33,members));
    auto p=preparation();
    for(unsigned i=0;i<incoming_limit;++i) {p.serial=i+1;assert(guest.receive(16,*encode(p))==Queued::queued);}
    ++p.serial;assert(guest.receive(16,*encode(p))==Queued::full);
    assert(guest.take_received().size()==incoming_limit);
    for(unsigned i=0;i<outgoing_limit;++i) {p.serial=i+1;assert(host.queue(p)==Queued::queued);}
    ++p.serial;assert(host.queue(p)==Queued::full);
    assert(host.queued()==outgoing_limit);
    const auto first=host.next_send();assert(first && first->serial==1 && host.sending());
    assert(!host.next_send()); // A stalled send cannot spawn another asynchronous request.
    assert(host.queue(*first,true)==Queued::duplicate);
    host.complete(false);auto results=host.take_results();assert(results.size()==1 && !results[0].success);
    assert(host.queue(*first)==Queued::duplicate);assert(host.queue(*first,true)==Queued::queued);
    while(const auto next=host.next_send())host.complete(true);
    results=host.take_results();assert(results.size()==outgoing_limit);
    assert(host.take_results().empty() && !host.sending() && !host.queued());
    assert(host.queue(*first)==Queued::duplicate);
    host.close();assert(!host.next_send());host.complete(true);assert(host.take_results().empty());
}
void delayed_controls() {
    Coordinator host,guest;Mailbox h,g;
    const auto humans=std::span(members).first(2);
    assert(host.begin(binding,16,humans) && guest.begin(binding,33,humans));
    for(auto* peer:{&host,&guest}) {
        for(auto member:humans)assert(peer->capability(binding,member,version));
        assert(peer->activate(binding,16));peer->advance(100);
    }
    assert(host.activation_ack(binding,33));assert(h.open(binding,16,humans) && g.open(binding,33,humans));
    const auto p=host.request(33,{binding,0,true},120);assert(p);
    auto wire=preparation();
    assert(h.queue(wire)==Queued::queued);const auto sending=h.next_send();assert(sending);
    assert(g.receive(16,*encode(*sending))==Queued::queued);
    assert(g.receive(16,*encode(*sending))==Queued::duplicate);
    for(const auto& record:g.take_received())assert(guest.stage(record.sender,{record.record.binding,record.record.serial,record.record.frame,record.record.paused},100)==Staged::accepted);
    assert(host.advance(120)==Arrival::reached && guest.advance(120)==Arrival::reached);
    // No gameplay producer runs here. Reliable controls remain independent of it.
    Record ack{Kind::arrived,binding,1,120,120,0,true};
    assert(g.queue(ack)==Queued::queued);const auto a=g.next_send();assert(a);
    assert(!host.release());assert(h.receive(33,*encode(*a))==Queued::queued);
    for(const auto& record:h.take_received())assert(host.acknowledge(record.sender,*p,record.record.observed));
    h.complete(true);g.complete(true);const auto released=host.release();assert(released);
    Record release{Kind::release,binding,1,120,0,0,true};
    assert(h.queue(release)==Queued::queued);const auto message=h.next_send();assert(message);
    assert(g.receive(16,*encode(*message))==Queued::queued);
    for(const auto& record:g.take_received())assert(guest.apply_release(record.sender,{record.record.binding,record.record.serial,record.record.frame,record.record.paused}));
    assert(host.paused() && guest.paused());
    h.complete(true);
    const auto resume=host.request(33,{binding,1,false},140);assert(resume);
    // A reordered release arriving before its preparation or boundary cannot
    // unfreeze a peer. A later retransmission can complete the valid barrier.
    Record early{Kind::release,binding,2,140,0,0,false};
    assert(g.receive(16,*encode(early))==Queued::queued);
    for(const auto& record:g.take_received())assert(!guest.apply_release(record.sender,{record.record.binding,record.record.serial,record.record.frame,record.record.paused}));
    assert(guest.paused());
    assert(guest.stage(16,*resume,120)==Staged::accepted);
    assert(!guest.apply_release(16,*resume) && guest.hold());
    assert(host.advance(140)==Arrival::reached && guest.advance(140)==Arrival::reached);
    assert(!host.release());assert(host.acknowledge(33,*resume,140));assert(host.release()==resume);
    assert(g.receive(16,*encode(early))==Queued::queued);
    for(const auto& record:g.take_received())assert(guest.apply_release(record.sender,{record.record.binding,record.record.serial,record.record.frame,record.record.paused}));
    assert(!host.hold() && !guest.hold());
}
}
int main(){
    {Record r{Kind::request,binding,0,0,411,0,true};assert(decode(*encode(r))==r);}
codec();routing();bounds_and_completion();delayed_controls();}
