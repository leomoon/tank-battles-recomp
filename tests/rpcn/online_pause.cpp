#include "rpcn/online_pause.h"
#include "rpcn/online_pause_room.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <limits>
#include <vector>
using namespace tb::rpcn::online_pause;
namespace {
constexpr std::array<Member,4> ids{16,33,71,405};
struct Group {
    Binding binding{123,456,1,1,16};
    std::vector<Coordinator> peers;
    unsigned owner_index;
    Group(unsigned count,unsigned owner=0,bool enable=true):peers(count),owner_index(owner) {
        binding.owner=ids[owner];
        for(unsigned i=0;i<count;++i)assert(peers[i].begin(binding,ids[i],std::span(ids).first(count)));
        if(enable)negotiate();
    }
    Coordinator& host(){return peers[owner_index];}
    void negotiate() {
        for(auto& peer:peers) {
            assert(!peer.activate(binding,binding.owner));
            for(unsigned i=0;i<peers.size();++i)assert(peer.capability(binding,ids[i],version));
            assert(peer.compatibility()==Compatibility::compatible);
            assert(peer.activate(binding,binding.owner));
            assert(peer.activate(binding,binding.owner));
        }
        assert(!host().can_start());
        for(unsigned i=0;i<peers.size();++i)assert(host().activation_ack(binding,ids[i]));
        assert(host().can_start());
    }
    void advance(Frame frame){for(auto& peer:peers)peer.advance(frame);}
    Prepare prepare(Member sender,bool paused,Frame frame) {
        auto p=host().request(sender,{binding,host().serial(),paused},frame);assert(p);
        for(auto& peer:peers) {
            const auto result=peer.stage(binding.owner,*p,peer.latest_frame());
            assert(result==(peer.owner()?Staged::duplicate:Staged::accepted));
        }
        return *p;
    }
    void finish(const Prepare& p) {
        assert(!host().release());
        assert(!host().apply_release(binding.owner,p)); // Cannot bypass the owner barrier.
        for(unsigned i=0;i<peers.size();++i) {
            assert(peers[i].advance(p.frame)==Arrival::reached);
            assert(host().acknowledge(ids[i],p,p.frame));
            assert(host().acknowledge(ids[i],p,p.frame));
            if(i+1<peers.size())assert(!host().release());
        }
        const auto released=host().release();assert(released==p);
        for(auto& peer:peers) {
            assert(peer.apply_release(binding.owner,p));
            assert(peer.apply_release(binding.owner,p));
            assert(peer.paused()==p.paused && peer.hold()==p.paused);
            assert(!peer.pending() && peer.serial()==p.serial);
        }
    }
};
void participant_matrix() {
    for(unsigned count=2;count<=4;++count)for(unsigned owner=0;owner<count;++owner)
    for(unsigned initiator=0;initiator<count;++initiator) {
        Group g(count,owner);
        for(unsigned slot=0;slot<4;++slot)assert(!g.host().member(Member(slot))); // CPU/slot IDs are not members.
        g.advance(100);
        for(unsigned cycle=0;cycle<3;++cycle) {
            auto p=g.prepare(ids[initiator],true,g.host().latest_frame()+20);
            assert(!g.host().request(ids[(initiator+1)%count],{g.binding,p.serial-1,true},p.frame+1));
            assert(!g.host().request(ids[(initiator+1)%count],{g.binding,p.serial,false},p.frame+1));
            for(auto& peer:g.peers) {
                assert(!peer.hold());
                assert(peer.advance(p.frame-1)==Arrival::approaching);
                assert(!peer.apply_release(g.binding.owner,p));
            }
            assert(!g.host().acknowledge(999,p,p.frame));
            assert(!g.host().acknowledge(ids[0],p,p.frame+1));
            g.finish(p);
            // Held Start is an explicit pause request, never a toggle to Resume.
            assert(!g.host().request(ids[initiator],{g.binding,g.host().serial(),true},p.frame+20));
            g.advance(p.frame+100);
            for(auto& peer:g.peers)assert(peer.phase()==Phase::paused && peer.hold());
            p=g.prepare(ids[(initiator+1)%count],false,g.host().latest_frame()+20);
            for(auto& peer:g.peers)assert(peer.hold() && peer.phase()==Phase::preparing_resume);
            g.finish(p);
            for(auto& peer:g.peers)assert(peer.phase()==Phase::running);
        }
        for(auto& peer:g.peers) {
            peer.retire();assert(peer.phase()==Phase::inactive && !peer.hold());
            assert(!peer.apply_release(g.binding.owner,{g.binding,1,120,true}));
        }
    }
}
void capability_and_bindings() {
    for(unsigned count=2;count<=4;++count)for(unsigned owner=0;owner<count;++owner) {
        tb::rpcn::RoomMembership room{456,ids[owner],ids[(owner+1)%count],
                                    std::vector<Member>(ids.begin(),ids.begin()+count),{}};
        Coordinator projected;
        assert(bind_battle(projected,room,123,1,7));
        assert(projected.binding()==(Binding{123,456,1,7,ids[owner]}));
        assert(projected.participants().size()==count);
        for(auto id:room.members)assert(projected.member(id));
        projected.retire();room.campaign=tb::rpcn::campaign::Descriptor{};
        assert(!bind_battle(projected,room,123,1,7));
    }
    Coordinator invalid;Binding b{123,456,1,1,16};
    assert(!invalid.begin(b,16,std::span(ids).first(1)));
    const std::array<Member,5> too_many{16,33,71,405,502};assert(!invalid.begin(b,16,too_many));
    const std::array<Member,2> duplicate{16,16},zero{16,0};
    assert(!invalid.begin(b,16,duplicate));assert(!invalid.begin(b,16,zero));
    assert(!invalid.begin(b,99,std::span(ids).first(2)));
    auto bad=b;bad.owner=99;assert(!invalid.begin(bad,16,std::span(ids).first(2)));
    bad=b;bad.round=0;assert(!invalid.begin(bad,16,std::span(ids).first(2)));
    bad=b;bad.session=0;assert(!invalid.begin(bad,16,std::span(ids).first(2)));
    assert(invalid.phase()==Phase::inactive);
    for(unsigned count=2;count<=4;++count) {
        Group g(count,0,false);
        assert(!g.host().can_start());assert(!g.host().activate(g.binding,g.binding.owner));
        assert(!g.host().capability(g.binding,999,version));
        for(unsigned i=1;i<count;++i)assert(g.host().capability(g.binding,ids[i],i+1==count?0:version));
        assert(g.host().compatibility()==Compatibility::incompatible);
        assert(g.host().phase()==Phase::incompatible);
        assert(!g.host().activate(g.binding,g.binding.owner));
        assert(!g.host().request(ids[1],{g.binding,0,true},20));
        // A contradictory duplicate cannot silently opt an unsupported member in.
        assert(!g.host().capability(g.binding,ids[count-1],version));
    }
    Group g(4,0,false);
    for(auto& peer:g.peers) {
        for(auto id:ids)assert(peer.capability(g.binding,id,version));
        assert(!peer.capability(g.binding,ids[1],version+1));
        assert(!peer.activate(g.binding,ids[1]));assert(peer.activate(g.binding,ids[0]));
    }
    assert(!g.host().can_start());
    assert(g.host().stage(ids[0],{g.binding,1,20,true},0)==Staged::rejected);
    for(unsigned i=0;i<3;++i)assert(g.host().activation_ack(g.binding,ids[i]));
    assert(!g.host().can_start());assert(!g.host().activation_ack(g.binding,999));
    assert(g.host().activation_ack(g.binding,ids[3]));assert(g.host().can_start());
    auto p=g.prepare(ids[1],true,20);
    for(unsigned field=0;field<5;++field) {
        auto stale=g.binding;
        if(field==0)++stale.session;
        if(field==1)++stale.room;
        if(field==2)++stale.round;
        if(field==3)++stale.roster_revision;
        if(field==4)stale.owner=ids[1];
        auto altered=p;altered.binding=stale;
        assert(!g.host().capability(stale,ids[1],version));
        assert(!g.host().activation_ack(stale,ids[1]));
        assert(g.peers[1].stage(ids[0],altered,0)==Staged::rejected);
        assert(!g.host().acknowledge(ids[1],altered,20));
        assert(!g.host().missed(ids[1],altered,30));
        assert(!g.peers[1].apply_release(ids[0],altered));
    }
    assert(!g.host().begin(g.binding,ids[0],ids)); // A second begin cannot clear live state.
    assert(g.peers[1].stage(ids[2],p,0)==Staged::rejected);
    auto gap=p;gap.serial+=2;assert(g.peers[1].stage(ids[0],gap,0)==Staged::rejected);
    gap.serial=std::numeric_limits<uint64_t>::max();assert(g.peers[1].stage(ids[0],gap,0)==Staged::rejected);
    g.finish(p);
    auto changed=p;++changed.frame;assert(!g.peers[1].apply_release(ids[0],changed));
    assert(!g.peers[1].apply_release(ids[2],p));
}
void missed_and_delayed() {
    Group g(3);g.advance(100);
    const auto p=g.prepare(ids[1],true,120);
    assert(!g.host().reschedule(140)); // No authenticated missed-boundary report.
    assert(g.peers[0].advance(120)==Arrival::reached);
    assert(g.peers[1].advance(120)==Arrival::reached);
    assert(g.host().acknowledge(ids[1],p,120));
    assert(g.peers[2].advance(125)==Arrival::missed_boundary);
    assert(g.peers[2].hold());assert(!g.peers[2].apply_release(ids[0],p));
    assert(!g.host().missed(999,p,125));assert(!g.host().missed(ids[2],p,119));
    assert(g.host().missed(ids[2],p,125));assert(!g.host().release());
    assert(!g.host().reschedule(125));
    const auto next=g.host().reschedule(140);assert(next && next->serial==p.serial+1);
    for(unsigned i=1;i<3;++i)assert(g.peers[i].stage(ids[0],*next,g.peers[i].latest_frame())==Staged::accepted);
    for(auto& peer:g.peers)assert(!peer.hold()); // Owner-authorized catch-up to the replacement boundary.
    assert(!g.host().acknowledge(ids[2],p,120));assert(!g.host().apply_release(ids[0],p));
    assert(g.peers[1].stage(ids[0],p,120)==Staged::rejected);
    g.finish(*next);
    // A late first Prepare is recorded as missed, never applied as a successful pause.
    Group late(2);late.advance(200);
    const auto q=late.host().request(ids[1],{late.binding,0,true},220);assert(q);
    assert(late.peers[1].stage(ids[0],*q,225)==Staged::missed_boundary);
    assert(late.peers[1].serial()==q->serial && !late.peers[1].paused());
    assert(late.peers[1].advance(225)==Arrival::missed_boundary);
    assert(late.peers[1].advance(226)==Arrival::rejected);
    assert(!late.peers[1].apply_release(ids[0],*q));
    // Missing acknowledgements never cause unilateral release, even with many frames serviced.
    Group stalled(4);stalled.advance(100);
    const auto s=stalled.prepare(ids[3],true,120);
    for(auto& peer:stalled.peers)assert(peer.advance(120)==Arrival::reached);
    assert(stalled.host().acknowledge(ids[1],s,120));
    for(auto& peer:stalled.peers) {
        assert(peer.advance(10000)==Arrival::rejected && peer.hold());
        assert(peer.advance(120)==Arrival::reached && peer.latest_frame()==120);
    }
    assert(!stalled.host().release());assert(!stalled.host().apply_release(ids[0],s));
    assert(stalled.host().acknowledge(ids[2],s,120));
    assert(stalled.host().acknowledge(ids[3],s,120));assert(stalled.host().release()==s);
    for(auto& peer:stalled.peers)assert(peer.apply_release(ids[0],s) && peer.hold());
    Group bounded(2);bounded.advance(100);
    assert(!bounded.host().request(ids[0],{bounded.binding,0,true},100));
    assert(!bounded.host().request(ids[0],{bounded.binding,0,true},100+max_lead_frames+1));
    assert(bounded.host().serial()==0 && !bounded.host().pending());
    assert(bounded.host().request(ids[0],{bounded.binding,0,true},100+max_lead_frames));
}
}
int main(){participant_matrix();capability_and_bindings();missed_and_delayed();}
