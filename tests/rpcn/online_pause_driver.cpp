#include "rpcn/online_pause_driver.h"
#include <cassert>
#include <deque>
#include <iostream>
using namespace tb::rpcn::online_pause;
struct Event {unsigned source;Record record;};
struct Lab {
    Binding binding{31,92,1,1,7};
    std::vector<Member> members;
    std::vector<Driver> peers;
    std::deque<Event> wire;
    explicit Lab(unsigned count,unsigned owner=0):peers(count) {
        for(unsigned i=0;i<count;++i)members.push_back(Member(7+i*11));
        binding.owner=members[owner];
        for(unsigned i=0;i<count;++i)assert(peers[i].open(binding,members[i],members,3));
    }
    Sender sender(unsigned i){return [this,i](const Record&r,bool){assert(valid(r));wire.push_back({i,r});return Queued::queued;};}
    void poll(unsigned i){peers[i].poll({}, {},sender(i));}
    void receive(unsigned i,const Event&e){Received r{members[e.source],e.record};peers[i].poll({&r,1},{},sender(i));}
    void complete(const Event&e,bool success=true){SendResult r{e.record,success};peers[e.source].poll({}, {&r,1},sender(e.source));}
    void drain(){unsigned budget=1000;while(!wire.empty()){assert(budget--);auto e=wire.front();wire.pop_front();for(unsigned i=0;i<peers.size();++i)if(i!=e.source)receive(i,e);complete(e);}}
    void negotiate(){for(unsigned i=0;i<peers.size();++i)poll(i);drain();for(auto&p:peers)assert(p.coordinator().enabled());}
    Admission admit(unsigned i,Frame f){return peers[i].admit(f,sender(i));}
};
int main(){
    for(unsigned count=2;count<=4;++count)for(unsigned owner=0;owner<count;++owner)for(unsigned initiator=0;initiator<count;++initiator){
        Lab l(count,owner);l.negotiate();assert(l.peers[owner].ready_to_start());
        for(unsigned cycle=0;cycle<3;++cycle){
            const Frame base=cycle*10;
            for(unsigned i=0;i<count;++i)assert(l.admit(i,base)==Admission::run);
            assert(l.peers[initiator].request(true,l.sender(initiator)));l.drain();
            for(unsigned i=0;i<count;++i){assert(l.admit(i,base+2)==Admission::run);assert(l.admit(i,base+3)==Admission::parked);assert(l.admit(i,base+4)==Admission::parked);}
            l.drain();
            for(unsigned i=0;i<count;++i){assert(l.peers[i].coordinator().paused());assert(l.admit(i,base+4)==Admission::frozen);}
            assert(l.peers[(initiator+1)%count].request(false,l.sender((initiator+1)%count)));l.drain();
            for(unsigned i=0;i<count;++i){assert(l.admit(i,base+5)==Admission::frozen);assert(l.admit(i,base+6)==Admission::frozen);assert(l.admit(i,base+7)==Admission::parked);}
            l.drain();for(unsigned i=0;i<count;++i){assert(!l.peers[i].coordinator().paused());assert(l.admit(i,base+8)==Admission::run);}
        }
    }
    // An ahead-of-owner requester reports its admitted frame. Schedule after
    // both observations rather than knowingly proposing an already missed frame.
    {
        Lab l(2);l.negotiate();assert(l.admit(0,100)==Admission::run);assert(l.admit(1,110)==Admission::run);
        assert(l.peers[1].request(true,l.sender(1)));l.drain();
        assert(l.peers[0].coordinator().pending()->frame==113);
        assert(l.peers[1].coordinator().pending()->serial==1);
        assert(l.admit(0,113)==Admission::parked);assert(l.admit(1,113)==Admission::parked);l.drain();
        for(auto& p:l.peers)assert(p.coordinator().paused());
    }
    // A long stable pause must not replay every historical control. Reliable
    // completions and completed barriers stay quiet instead of delaying Resume
    // behind repeated capabilities, preparations and obsolete releases.
    {
        Lab l(4);l.negotiate();
        for(unsigned i=0;i<4;++i)l.peers[i].retry(l.sender(i));assert(l.wire.empty());
        assert(l.peers[1].request(true,l.sender(1)));l.drain();
        for(unsigned i=0;i<4;++i)assert(l.admit(i,3)==Admission::parked);l.drain();
        for(unsigned frame=4;frame<36004;++frame)for(unsigned i=0;i<4;++i){
            assert(l.admit(i,frame)==Admission::frozen);
            if(frame%45==0)l.peers[i].retry(l.sender(i));
        }
        assert(l.wire.empty());
        assert(l.peers[2].request(false,l.sender(2)));l.drain();
        for(unsigned i=0;i<4;++i)assert(l.admit(i,36006)==Admission::parked);l.drain();
        for(unsigned i=0;i<4;++i){assert(l.admit(i,36007)==Admission::run);l.peers[i].retry(l.sender(i));}
        assert(l.wire.empty());
    }
    // A release delivered to peers does not let the owner bypass a stalled or
    // failed reliable send completion. No wall-clock timeout releases its gate.
    for(bool success:{false,true}){
        Lab l(2);l.negotiate();assert(l.peers[0].request(true,l.sender(0)));l.drain();
        assert(l.admit(0,3)==Admission::parked);assert(l.admit(1,3)==Admission::parked);
        auto arrived=l.wire.front();l.wire.pop_front();l.receive(0,arrived);l.complete(arrived);
        assert(l.wire.size()==1);auto release=l.wire.front();l.wire.pop_front();assert(release.record.kind==Kind::release);
        for(unsigned i=0;i<100;++i)assert(l.admit(0,3)==Admission::parked);
        assert(!l.peers[0].coordinator().paused());l.receive(1,release);assert(l.peers[1].coordinator().paused());
        l.complete(release,success);assert(l.peers[0].failed()==!success);
        assert(l.admit(0,4)==(success?Admission::frozen:Admission::parked));
    }
    // Owner-authorized rescheduling catches a peer that already passed target.
    {
        Lab l(3);l.negotiate();assert(l.admit(2,10)==Admission::run);
        assert(l.peers[1].request(true,l.sender(1)));l.drain();
        const auto target=l.peers[0].coordinator().pending()->frame;assert(target==13);
        for(unsigned i=0;i<3;++i)assert(l.admit(i,target)==Admission::parked);
        l.drain();for(auto&p:l.peers)assert(p.coordinator().paused());
    }
    // Release may arrive before Prepare and is retained until actual admission.
    {
        Lab l(2);l.negotiate();Record p{Kind::prepare,l.binding,1,3,0,0,true};
        Record r=p;r.kind=Kind::release;l.receive(1,{0,r});assert(!l.peers[1].coordinator().paused());
        l.receive(1,{0,p});l.admit(1,3);assert(l.peers[1].coordinator().paused());
    }
    // Losing an arrival parks the full barrier until the control lane retries,
    // even though no gameplay producer runs on the waiting participants.
    {
        Lab l(4);l.negotiate();assert(l.peers[3].request(true,l.sender(3)));l.drain();
        for(unsigned i=0;i<4;++i)assert(l.admit(i,3)==Admission::parked);
        while(!l.wire.empty()){
            auto e=l.wire.front();l.wire.pop_front();
            if(e.source!=2)l.receive(0,e);
            l.complete(e);
        }
        for(unsigned pass=0;pass<20;++pass)for(unsigned i=0;i<4;++i)assert(l.admit(i,3)==Admission::parked);
        l.peers[2].retry(l.sender(2));l.drain();
        for(auto&p:l.peers)assert(p.coordinator().paused());
        assert(l.peers[1].request(false,l.sender(1)));l.drain();
        for(unsigned i=0;i<4;++i){assert(l.admit(i,4)==Admission::frozen);assert(l.admit(i,6)==Admission::parked);}
        l.drain();for(auto&p:l.peers)assert(!p.coordinator().paused());
    }
    // Activation can precede another member's capability on a guest.
    {
        Lab l(3);Record a{Kind::activate,l.binding};l.receive(2,{0,a});assert(!l.peers[2].coordinator().enabled());
        Record c{Kind::capability,l.binding,0,0,0,version,false};l.receive(2,{0,c});assert(!l.peers[2].coordinator().enabled());
        l.receive(2,{1,c});assert(l.peers[2].coordinator().enabled());
        auto bad=a;bad.kind=Kind::prepare;bad.serial=1;bad.frame=3;bad.paused=true;
        l.receive(2,{1,bad});assert(!l.peers[2].coordinator().pending());
        bad.binding.round++;l.receive(2,{0,bad});assert(!l.peers[2].coordinator().pending());
    }
    // Incompatible clients never activate; retired epochs cannot resume a game.
    {
        Lab l(2);Record r{Kind::capability,l.binding,0,0,0,uint16_t(version-1),false};l.receive(0,{1,r});
        assert(!l.peers[0].ready_to_start());assert(l.admit(0,1)==Admission::parked);
        l.peers[0].retire();assert(l.admit(0,1)==Admission::parked);
    }
    std::cout<<"online pause driver checks passed\n";
}
