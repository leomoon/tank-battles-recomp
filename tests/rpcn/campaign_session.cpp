#include "rpcn/campaign_session.h"
#include "rpcn/campaign_outcome.h"
#include "rpcn/campaign_flow.h"
#include "rpcn/campaign_pause.h"
#include "rpcn/campaign_recovery.h"
#include "rpcn/matching_data.h"
#include <cassert>
#include <cstring>
#include <map>

using namespace tb::rpcn;
static std::array<uint8_t,65536> memory;
extern "C" {
uint32_t ppu_vm_size=memory.size();
uint8_t vm_read8(uint64_t a) {return memory.at(a);}
uint16_t vm_read16(uint64_t a) {return (vm_read8(a)<<8)|vm_read8(a+1);}
uint32_t vm_read32(uint64_t a) {return (uint32_t(vm_read16(a))<<16)|vm_read16(a+2);}
uint64_t vm_read64(uint64_t a) {return (uint64_t(vm_read32(a))<<32)|vm_read32(a+4);}
void vm_write8(uint64_t a,uint8_t v) {memory.at(a)=v;}
void vm_write16(uint64_t a,uint16_t v) {vm_write8(a,v>>8);vm_write8(a+1,v);}
void vm_write32(uint64_t a,uint32_t v) {vm_write16(a,v>>16);vm_write16(a+2,v);}
void vm_write64(uint64_t a,uint64_t v) {vm_write32(a,v>>32);vm_write32(a+4,v);}
}
namespace tb::rpcn {
bool guest_range(uint64_t a,uint64_t size) {return a>=0x1000 && a<=memory.size() && size<=memory.size()-a;}
uint64_t read_le(std::span<const unsigned char> bytes) {
    uint64_t value=0;for(size_t i=0;i<bytes.size();++i)value|=uint64_t(bytes[i])<<(8*i);return value;
}
}
template<class F> void rejects(F f) {bool denied=false;try{f();}catch(const std::runtime_error&){denied=true;}assert(denied);}
static void varint(Bytes& b,uint64_t n) {while(n>=128){b.push_back((n&127)|128);n>>=7;}b.push_back(n);}
static void number(Bytes& b,unsigned f,uint64_t n) {varint(b,f*8);varint(b,n);}
static void data(Bytes& b,unsigned f,const Bytes& v) {varint(b,f*8+2);varint(b,v.size());b.insert(b.end(),v.begin(),v.end());}
static void wrapped(Bytes& b,unsigned f,uint64_t n) {Bytes v;number(v,1,n);data(b,f,v);}
static uint64_t integer(std::span<const unsigned char>& b) {
    uint64_t n=0;for(unsigned shift=0;;shift+=7){assert(!b.empty() && shift<64);auto x=b.front();b=b.subspan(1);n|=uint64_t(x&127)<<shift;if(!(x&128))return n;}
}
struct Fields {std::map<unsigned,uint64_t> values;std::map<unsigned,std::vector<Bytes>> blobs;};
static Fields fields(std::span<const unsigned char> b) {
    Fields out;while(!b.empty()){auto key=integer(b);if((key&7)==0)out.values[key>>3]=integer(b);else{assert((key&7)==2);auto n=integer(b);assert(n<=b.size());out.blobs[key>>3].emplace_back(b.begin(),b.begin()+n);b=b.subspan(n);}}return out;
}
static Bytes attr(uint16_t id,const Bytes& bytes) {Bytes a;wrapped(a,1,id);data(a,2,bytes);return a;}
static Bytes member(uint16_t id,const char* name,const std::optional<campaign::Mission>& mission) {
    Bytes row,user,internal;data(user,1,Bytes(name,name+std::strlen(name)));data(row,1,user);number(row,3,id);
    if(mission){number(internal,1,1);data(internal,2,attr(0x59,campaign::wrap_member(*mission,Bytes{1,2,3})));data(row,8,internal);}return row;
}
static Reply room_reply_fixture(const campaign::Mission& selected,unsigned slots,bool guest_supported=true,bool third=false) {
    Bytes room,payload,internal;number(room,4,90);number(room,6,slots);wrapped(room,8,16);
    data(room,7,member(16,"Host",selected));data(room,7,member(17,"Guest",guest_supported?std::optional(selected):std::nullopt));
    if(third)data(room,7,member(18,"Third",selected));
    number(internal,1,1);wrapped(internal,2,16);data(internal,3,attr(0x58,campaign::encode(selected)));data(room,11,internal);
    data(payload,1,room);auto packet=frame_protobuf({},payload);packet.insert(packet.begin(),0);return {packet};
}

int main() {
    campaign::ControlWait wait;
    const auto now=std::chrono::steady_clock::now();
    assert(!wait.expired(now));assert(!wait.expired(now+std::chrono::seconds(29)));
    assert(wait.expired(now+std::chrono::seconds(30))); // Polling did not postpone it.
    wait.reset();assert(!wait.expired(now+std::chrono::seconds(31)));
    campaign::Recovery recovery;
    campaign::Selection session;session.epoch=1;session.room=8;session.host=true;
    recovery.observe(session);assert(!recovery.pending()); // Empty host room is ordinary solo waiting.
    session.peer_present=true;recovery.observe(session);assert(!recovery.pending());
    recovery.observe(session);assert(!recovery.pending()); // Packet delay does not imply departure.
    auto departed=session;departed.peer_present=false;
    recovery.observe(departed);assert(recovery.pending() && recovery.session()->host);
    recovery.dismiss();recovery.observe(departed);recovery.observe(session);
    assert(!recovery.pending()); // Duplicate callback cannot reopen a retired prompt.
    session.epoch=2;session.host=false;recovery.observe(session);
    recovery.observe(std::nullopt);assert(recovery.pending() && !recovery.session()->host);
    recovery.dismiss();session.epoch=3;recovery.observe(session);
    recovery.observe(session,true);assert(recovery.pending()); // Bounded control failure is terminal too.
    recovery.dismiss();recovery.observe(std::nullopt);assert(!recovery.pending());
    campaign::PauseVotes host_pause,guest_pause;
    host_pause.reset(99,2);guest_pause.reset(99,2);
    guest_pause.local_menu(true);auto pause=guest_pause.packet(false);
    assert(campaign::decode_pause(campaign::encode_pause(pause))==pause);
    assert(host_pause.accept(pause,true) && host_pause.desired());
    assert(!host_pause.accept(pause,true));
    auto pause_state=host_pause.packet(true);
    assert(!guest_pause.accept(pause,false));
    assert(guest_pause.accept(pause_state,false) && guest_pause.paused());
    host_pause.acknowledged(pause_state);assert(host_pause.paused());
    host_pause.local_menu(true);guest_pause.local_menu(false);
    assert(host_pause.accept(guest_pause.packet(false),true) && host_pause.desired());
    host_pause.local_menu(false);assert(!host_pause.desired());
    auto resume=host_pause.packet(true);assert(guest_pause.accept(resume,false) && !guest_pause.paused());
    host_pause.acknowledged(resume);assert(!host_pause.paused());
    guest_pause.reset(99,3);assert(!guest_pause.accept(resume,false));
    const auto pause_bytes=campaign::encode_pause(resume);
    for (size_t n=0;n<pause_bytes.size();++n)
        rejects([&]{campaign::decode_pause(std::span(pause_bytes).first(n));});
    for (const auto at:{4,5,6,7}) {
        auto bad=pause_bytes;bad[at]=255;rejects([&]{campaign::decode_pause(bad);});
    }
    using Phase=campaign::MissionPhase;
    using ChangeAction=campaign::MissionAction;
    campaign::MissionGate host_gate,guest_gate;
    host_gate.reset(99);guest_gate.reset(99);
    auto choice=host_gate.propose(1,2);
    const auto choice_bytes=campaign::encode_mission_change(choice);
    assert(campaign::decode_mission_change(choice_bytes)==choice);
    for (size_t n=0;n<choice_bytes.size();++n)
        rejects([&]{campaign::decode_mission_change(std::span(choice_bytes).first(n));});
    for (const auto at:{4,5,6,7,24,25,26,27}) {
        auto bad=choice_bytes;bad[at]=255;
        rejects([&]{campaign::decode_mission_change(bad);});
    }
    auto commit=choice;commit.action=ChangeAction::commit;
    assert(!guest_gate.accept(commit) && !host_gate.can_commit());
    assert(guest_gate.accept(choice) && guest_gate.accept(choice));
    assert(!guest_gate.accept(commit)); // UI has not applied this choice.
    assert(!guest_gate.apply(choice.sequence+1) && guest_gate.apply(choice.sequence));
    auto ready_choice=choice;ready_choice.action=ChangeAction::ready;
    assert(host_gate.accept(ready_choice) && host_gate.can_commit());
    assert(guest_gate.accept(commit) && guest_gate.committed());
    host_gate.commit();assert(host_gate.committed());
    const auto changed=host_gate.propose(1,3);
    assert(changed.sequence>choice.sequence && !host_gate.committed() && !host_gate.can_commit());
    assert(!host_gate.accept(ready_choice));
    assert(guest_gate.accept(changed) && !guest_gate.accept(commit) && !guest_gate.committed());
    auto conflict=changed;conflict.mission=4;assert(!guest_gate.accept(conflict));
    conflict=changed;conflict.session=98;assert(!guest_gate.accept(conflict));
    host_gate.reset(99,2,Phase::progression);guest_gate.reset(99,2,Phase::progression);
    assert(!guest_gate.accept(changed)); // Selection cannot release progression.
    choice=host_gate.propose(2,0);assert(guest_gate.accept(choice));
    auto advance=choice;advance.action=ChangeAction::advance;
    assert(campaign::decode_mission_change(campaign::encode_mission_change(advance))==advance);
    auto stale_advance=advance;stale_advance.mission=1;assert(!host_gate.accept(stale_advance));
    assert(host_gate.accept(advance) && host_gate.peer_requested_continue() && host_gate.can_commit());
    host_gate.commit();assert(host_gate.committed());
    host_gate.reset(99,3,Phase::progression);
    assert(!host_gate.peer_requested_continue() && !host_gate.accept(advance));
    advance.phase=Phase::selection;advance.round=0;
    rejects([&]{campaign::encode_mission_change(advance);});
    guest_gate.reset(99,3,Phase::progression);
    assert(!guest_gate.accept(choice)); // Previous attempt cannot advance a retry.
    campaign::Outcome result{99,1,0x422c0000,1,2}; // 43 seconds.
    const auto result_bytes=campaign::encode_outcome(result);
    assert(campaign::decode_outcome(result_bytes)==result);
    for (size_t n=0;n<result_bytes.size();++n)
        rejects([&]{campaign::decode_outcome(std::span(result_bytes).first(n));});
    for (unsigned offset:{4u,5u,6u,7u}) {
        auto bytes=result_bytes;bytes[offset]=255;
        rejects([&]{campaign::decode_outcome(bytes);});
    }
    campaign::Outcomes outcomes;
    assert(!outcomes.accept(result));
    outcomes.begin({99,1,0,1,2});
    auto wrong=result;wrong.session=98;assert(!outcomes.accept(wrong));
    wrong=result;wrong.round=2;assert(!outcomes.accept(wrong));
    wrong=result;wrong.mission=3;assert(!outcomes.accept(wrong));
    wrong=result;wrong.remaining=0x7fc00000;assert(!outcomes.accept(wrong));
    wrong.remaining=0xbf800000;assert(!outcomes.accept(wrong));
    assert(outcomes.accept(result) && outcomes.accept(result)); // Idempotent duplicate.
    wrong=result;wrong.remaining=0x42300000;assert(!outcomes.accept(wrong));
    assert(outcomes.result()==result);
    outcomes.begin({99,2,0,1,2});assert(!outcomes.accept(result) && !outcomes.result());
    outcomes.clear();assert(!outcomes.accept(result));
    using Action=campaign::BriefingAction;
    campaign::Briefing ready{99,1,1,2,Action::ready};
    const auto briefing_bytes=campaign::encode_briefing(ready);
    assert(campaign::decode_briefing(briefing_bytes)==ready);
    for (size_t n=0;n<briefing_bytes.size();++n)
        rejects([&]{campaign::decode_briefing(std::span(briefing_bytes).first(n));});
    for (const auto at:{4,7,20,23}) {
        auto bad=briefing_bytes;bad[at]=255;
        rejects([&]{campaign::decode_briefing(bad);});
    }
    campaign::Briefings briefings;briefings.reset(99);
    auto dismiss=ready;dismiss.action=Action::dismiss;
    assert(briefings.accept(dismiss)); // A ready peer may arrive before local RoundEnter.
    assert(briefings.accept(ready)); // A duplicate ready cannot downgrade dismissal.
    briefings.begin(ready);assert(briefings.can_start() && !briefings.started());
    briefings.release();assert(briefings.started());
    ready.round=2;briefings.begin(ready);
    assert(!briefings.can_start() && !briefings.started() && !briefings.accept(dismiss));
    briefings.confirm();assert(!briefings.can_start());
    assert(briefings.accept(ready) && briefings.can_start());
    auto wrong_briefing=ready;wrong_briefing.session=98;assert(!briefings.accept(wrong_briefing));
    wrong_briefing=ready;wrong_briefing.mission=3;assert(!briefings.accept(wrong_briefing));
    wrong_briefing=ready;wrong_briefing.round=4;assert(!briefings.accept(wrong_briefing));
    ready.action=Action::start;assert(briefings.accept(ready) && briefings.started());
    briefings.reset();assert(!briefings.started() && !briefings.accept(ready));
    const auto outcome_packet=fields(campaign_outcome_request(90,result_bytes));
    assert(outcome_packet.values.at(1)==90 && outcome_packet.blobs.at(4).front()==result_bytes);
    assert(fields(outcome_packet.blobs.at(2).front()).values.at(1)==1);
    const campaign::Mission selected{1,2,0x1020304050607080};
    auto metadata=campaign::encode(selected);assert(campaign::decode(metadata)==selected);
    auto old_metadata=metadata;old_metadata[15]=1;
    rejects([&]{campaign::decode(old_metadata);}); // Pre-extension Campaign cannot join.
    for(unsigned i: {4u,5u,6u,7u,8u,9u,10u,11u,12u}){auto bad=metadata;bad[i]=255;rejects([&]{campaign::decode(bad);});}
    for(size_t n=0;n<metadata.size();++n)rejects([&]{campaign::decode(std::span(metadata).first(n));});
    rejects([&]{campaign::encode({0,0,0});});
    Bytes original{4,0,0,0,0,0,0,0,11,22};
    auto envelope=campaign::wrap_invitation({selected,90,220,original});
    assert(campaign::unwrap_invitation(envelope,100)->original==original);
    assert(campaign::unwrap_invitation(envelope,100)->room==90);
    assert(!campaign::unwrap_invitation(original,100));
    rejects([&]{campaign::unwrap_invitation(envelope,220);});
    rejects([&]{campaign::unwrap_invitation(envelope,99);});
    auto bad=envelope;bad.push_back(0);rejects([&]{campaign::unwrap_invitation(bad,100);});
    bad=envelope;bad[8]=2;rejects([&]{campaign::unwrap_invitation(bad,100);});
    assert(campaign::unwrap_member(campaign::wrap_member(selected,original))->original==original);
    rejects([&]{campaign::wrap_member(selected,Bytes(99));});

    campaign::Sessions sessions;
    assert(sessions.begin(selected,"server","Host",1,0,true));
    auto host=sessions.snapshot("server","Host",1);assert(host && host->host);
    assert(!sessions.bind(host->epoch+1,90,selected));
    assert(sessions.bind(host->epoch,90,selected));
    assert(!sessions.snapshot("another-server","Host",1));
    assert(!sessions.bind(host->epoch,90,selected));
    assert(sessions.begin(selected,"server","Guest",1,90,false));
    auto guest=sessions.snapshot("server","Guest",1);assert(guest && !guest->host);
    assert(!sessions.bind(guest->epoch,91,selected));
    sessions.clear();assert(!sessions.bind(guest->epoch,90,selected));
    assert(sessions.begin(selected,"server","Guest",1,90,false,std::chrono::steady_clock::now()-std::chrono::seconds(121)));
    assert(!sessions.snapshot("server","Guest",1));

    constexpr uint32_t request=0x1000,attribute=0x2000,content=0x2100;
    vm_write32(request,1);vm_write32(request+16,4);
    auto battle=room_request(Request::create_room,request);
    assert(fields(battle).values[3]==4);
    auto campaign_room=fields(room_request(Request::create_room,request,&selected));
    assert(campaign_room.values[3]==2);
    assert(campaign_room.values[4]&0x10000000u);
    assert(campaign::decode(fields(campaign_room.blobs[5].back()).blobs[2].front())==selected);
    assert(campaign::decode(fields(campaign_room.blobs[8].back()).blobs[2].front())==selected);
    assert(campaign::unwrap_member(fields(campaign_room.blobs[15].front()).blobs[2].front())->selected==selected);
    assert(room_request(Request::create_room,request)==battle); // No guest request mutation.
    vm_write16(attribute,0x58);vm_write32(attribute+4,content);vm_write32(attribute+8,1);
    vm_write32(request+24,attribute);vm_write32(request+28,1);
    rejects([&]{room_request(Request::create_room,request,&selected);});
    std::fill(memory.begin(),memory.end(),0);
    vm_write64(request,90);vm_write16(attribute,0x59);vm_write32(attribute+4,content);vm_write32(attribute+8,original.size());
    std::copy(original.begin(),original.end(),memory.begin()+content);vm_write32(request+16,attribute);vm_write32(request+20,1);
    auto join=fields(room_request(Request::join_room,request,&selected));
    assert(campaign::unwrap_member(fields(join.blobs[4].front()).blobs[2].front())->original==original);

    auto room=room_reply(Request::join_room,room_reply_fixture(selected,2),"Guest");
    assert(room.campaign==selected && room.campaign_valid && room.count==2);
    const auto at=room.image.read(0,4),local=room.image.read(at+44,4);
    const auto attributes=room.image.read(local+72,4);
    assert(room.image.read(attributes+16,4)==3); // Original member fixture is three bytes.
    assert(!room_reply(Request::join_room,room_reply_fixture(selected,4),"Guest").campaign_valid);
    assert(!room_reply(Request::join_room,room_reply_fixture(selected,2,false),"Guest").campaign_valid);
    assert(!room_reply(Request::join_room,room_reply_fixture(selected,2,true,true),"Guest").campaign_valid);
}
