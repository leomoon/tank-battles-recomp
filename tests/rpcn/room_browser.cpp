#include "ppu_recomp.h"
#include "ps3emu/nid.h"
#include "stubs.h"
#include "fps_overlay.h"
#include "rpcn/matching.h"
#include "rpcn/matching_data.h"
#include "rpcn/campaign_outcome.h"
#include "rpcn/campaign_pause.h"
#include "rpcn/campaign_recovery.h"
#include <array>
#include <cassert>
#include <cstring>
#include <map>
#include <thread>
#include <utility>

using namespace tb::rpcn;
using Callback=std::array<uint64_t,8>;
static std::array<uint8_t,1<<20> memory;
static std::map<uint32_t,tank_battles_override_fn> handlers;
static std::vector<Callback> callbacks;
static std::promise<Reply> response;
static Bytes last_packet;
static std::vector<Request> submitted;
static unsigned searches=0;
static uint32_t buttons=0;
static bool panel=false, online=true;
static InvitePicker panel_kind;
static std::vector<std::string> labels;
static std::string toast;
static std::vector<Notification> notifications;

extern "C" {
uint32_t ppu_vm_size=memory.size();
int np_is_initialized(){return 1;}
int32_t cellSysutilQueueGuestCallbackArgs(uint32_t,const uint64_t* args){
    Callback value;std::copy_n(args,value.size(),value.begin());callbacks.push_back(value);return 0;
}
uint8_t vm_read8(uint64_t a){return memory.at(a);}
uint16_t vm_read16(uint64_t a){return uint16_t(vm_read8(a))<<8|vm_read8(a+1);}
uint32_t vm_read32(uint64_t a){return uint32_t(vm_read16(a))<<16|vm_read16(a+2);}
uint64_t vm_read64(uint64_t a){return uint64_t(vm_read32(a))<<32|vm_read32(a+4);}
void vm_write8(uint64_t a,uint8_t v){memory.at(a)=v;}
void vm_write16(uint64_t a,uint16_t v){vm_write8(a,v>>8);vm_write8(a+1,v);}
void vm_write32(uint64_t a,uint32_t v){vm_write16(a,v>>16);vm_write16(a+2,v);}
void vm_write64(uint64_t a,uint64_t v){vm_write32(a,v>>32);vm_write32(a+4,v);}
}
void tank_battles_register_override(uint32_t nid,tank_battles_override_fn handler){handlers[nid]=handler;}
void tb_panel_show(InvitePicker kind,std::span<const std::string> choices,size_t){
    panel=true;panel_kind=kind;labels.assign(choices.begin(),choices.end());
}
void tb_panel_close(){panel=false;}
uint32_t tb_panel_take_input(){auto value=buttons;buttons=0;return value;}
void tb_show_network_toast(const char* heading,const char*){toast=heading;}
namespace tb::rpcn {
bool enabled(){return true;}
Status status(){return {online?State::online:State::offline,"BrowserPlayer",1,"fixture"};}
Relationships relationships(){Relationships r;if(online){r.endpoint="fixture";r.npid="BrowserPlayer";r.generation=1;}return r;}
void register_signaling(){}
void reset_signaling(){}
void pump_signaling(){}
std::vector<Notification> take_notifications(){return std::exchange(notifications,{});}
std::future<Reply> submit(Request command,Bytes packet){
    submitted.push_back(command);
    response=std::promise<Reply>();
    auto future=response.get_future();
    if(command==Request::server_list) response.set_value({{0,1,0,1,0}});
    else {if(command==Request::search_room) ++searches;last_packet=std::move(packet);}
    return future;
}
std::future<Reply> submit(Request command,Bytes packet,uint64_t generation,std::chrono::steady_clock::time_point deadline){
    assert(generation==1 && deadline>std::chrono::steady_clock::now());
    return submit(command,std::move(packet));
}
}

static void number(Bytes& output,unsigned field,uint64_t value){
    output.push_back(field*8);
    do {output.push_back((value&127)|(value>=128?128:0));value>>=7;} while(value);
}
static void data(Bytes& output,unsigned field,const Bytes& value){
    output.push_back(field*8+2);
    auto n=value.size();do{output.push_back((n&127)|(n>=128?128:0));n>>=7;}while(n);
    output.insert(output.end(),value.begin(),value.end());
}
static Bytes room(uint64_t id,const char* host,unsigned players=1,unsigned slots=4,unsigned open_public=~0u){
    Bytes row,wrapped,user;
    number(row,6,id);
    number(wrapped,1,open_public==~0u?slots-players:open_public);data(row,7,wrapped);
    wrapped.clear();number(wrapped,1,slots);data(row,8,wrapped);
    wrapped.clear();number(wrapped,1,players);data(row,10,wrapped);
    data(user,1,Bytes(host,host+std::strlen(host)));data(row,12,user);
    return row;
}
static Reply campaign_reply(const campaign::Mission& mission,uint64_t room_id,bool host,bool compatible=true){
    Bytes internal,attribute,wrapper,payload,reply;
    number(internal,4,room_id);number(internal,6,2);
    number(wrapper,1,16);data(internal,8,wrapper);
    for(unsigned i=0;i<(host?1u:2u);++i){
        Bytes row,user,member_attribute,attribute_record,id;
        const char* name=i==0?(host?"BrowserPlayer":"Host"):"BrowserPlayer";
        data(user,1,Bytes(name,name+std::strlen(name)));data(row,1,user);number(row,3,16+i);
        if(compatible){
            number(id,1,0x59);data(member_attribute,1,id);
            data(member_attribute,2,campaign::wrap_member(mission,{}));
            data(attribute_record,2,member_attribute);data(row,8,attribute_record);
        }
        data(internal,7,row);
    }
    wrapper.clear();number(wrapper,1,0x58);data(attribute,1,wrapper);
    data(attribute,2,campaign::encode(mission));data(payload,3,attribute);data(internal,11,payload);
    payload.clear();data(payload,1,internal);reply=frame_protobuf({},payload);reply.insert(reply.begin(),0);return {reply};
}
static void notify_campaign(uint64_t room_id,uint16_t sender,const Bytes& payload) {
    Bytes message;number(message,1,1);Bytes cast;number(cast,1,1);data(message,2,cast);
    data(message,5,payload);
    auto wire=frame_protobuf({},message);
    for (unsigned i=0;i<2;++i) wire.insert(wire.begin(),static_cast<unsigned char>(sender>>(8*(1-i))));
    for (unsigned i=0;i<8;++i) wire.insert(wire.begin()+i,static_cast<unsigned char>(room_id>>(8*i)));
    notifications.push_back({9,std::move(wire)});pump_matching();
}
static void notify_campaign_join(uint64_t room_id,const campaign::Mission& mission) {
    Bytes row,user,attribute,id,record,update,joined;
    data(user,1,Bytes{'G','u','e','s','t'});data(row,1,user);number(row,3,17);
    number(id,1,0x59);data(attribute,1,id);data(attribute,2,campaign::wrap_member(mission,{}));
    data(record,2,attribute);data(row,8,record);
    data(update,1,row);number(joined,1,room_id);data(joined,2,update);
    notifications.push_back({0,frame_protobuf({},joined)});pump_matching();
}
static Reply search_result(std::initializer_list<Bytes> rooms){
    Bytes body;
    number(body,1,1);number(body,2,rooms.size());
    for(const auto& value:rooms)data(body,3,value);
    auto packet=frame_protobuf({},body);packet.insert(packet.begin(),0);return {packet};
}
static uint32_t call(const char* name,std::initializer_list<uint64_t> args={},uint32_t lr=0){
    ppu_context c{};c.lr=lr;std::copy(args.begin(),args.end(),c.gpr+3);
    handlers.at(ps3_compute_nid(name))(&c);return c.gpr[3];
}
constexpr uint32_t ids=0x11000,request=0x12000,options=0x13000,out=0x14000,result=0x15000;
static uint16_t context;
static void search(){
    callbacks.clear();
    assert(!call("sceNpMatching2SearchRoom",{context,request,options,out},0x001cc8f0));
    assert(panel && panel_kind==InvitePicker::searching_rooms);
}
static void press(uint32_t mask){buttons=mask;pump_matching();}

int main(){
    register_matching();
    assert(!call("sceNpMatching2Init"));
    std::memcpy(memory.data()+ids,"NPWR00718",9);
    assert(!call("sceNpMatching2CreateContext",{ids+64,ids,ids+128,out,3}));context=vm_read16(out);
    assert(!call("sceNpMatching2ContextStartAsync",{context,0}));pump_matching();
    vm_write32(options,ids+512);vm_write32(request+4,1);vm_write32(request+16,1);vm_write32(request+20,20);

    search();const auto original_packet=last_packet;
    response.set_value(search_result({room(101,"HostA"),room(202,"HostB")}));pump_matching();
    assert(callbacks.empty() && labels==std::vector<std::string>({"HostA  1/4","HostB  1/4"}));
    for(unsigned i=0;i<20;++i)pump_matching();assert(callbacks.empty());
    press(0x0040);press(0x4000);
    assert(!panel && callbacks.size()==1 && callbacks.back()[2]==0x0106);
    const auto answer=callbacks.back();
    assert(call("sceNpMatching2GetEventData",{context,answer[3],result,answer[5]})==answer[5]);
    assert(vm_read32(result+8)==1);
    const auto selected=vm_read32(result+12);
    assert(vm_read64(selected+24)==202 && vm_read32(selected)==0);

    // Open slots are not total capacity: 2/4 and 3/4 must remain joinable.
    for(unsigned players:{2u,3u}) {
        search();response.set_value(search_result({room(606,"FourPlayerHost",players)}));pump_matching();
        assert(labels==std::vector<std::string>{"FourPlayerHost  "+std::to_string(players)+"/4"});
        press(0x4000);assert(!panel && callbacks.size()==1 && !callbacks.back()[4]);
    }
    // A room can have reserved private capacity without a public opening.
    search();response.set_value(search_result({room(707,"ReservedHost",1,4,0)}));pump_matching();
    assert(labels==std::vector<std::string>{"ReservedHost  1/4"});
    press(0x4000);assert(panel && callbacks.empty() && toast=="ROOM IS FULL");
    press(0x2000);

    search();response.set_value(search_result({}));pump_matching();
    assert(labels.empty() && panel && callbacks.empty());
    const auto before_refresh=searches;
    press(0x8000);assert(last_packet==original_packet && searches==before_refresh+1);
    response.set_value(search_result({room(303,"FullHost",4)}));pump_matching();
    press(0x4000);assert(panel && callbacks.empty() && toast=="ROOM IS FULL");
    press(0x8000);response.set_value(search_result({room(404,"OnlyHost")}));pump_matching();
    assert(panel && callbacks.empty()); // A single room also requires explicit confirmation.
    press(0x8000);response.set_value({{1}});pump_matching();
    assert(panel && labels==std::vector<std::string>{"OnlyHost  1/4"} && toast=="ROOM SEARCH FAILED");
    press(0x2000);assert(!panel && callbacks.empty());

    search();press(0x2000);response.set_value(search_result({room(505,"LateHost")}));pump_matching();
    assert(!panel && callbacks.empty()); // A late response cannot reopen a cancelled browser.
    // A room can disappear or fill after selection and before the server joins it.
    for(const auto code:{14,16}) {
        callbacks.clear();
        std::memset(memory.data()+request,0,48);vm_write64(request,404);
        assert(!call("sceNpMatching2JoinRoom",{context,request,options,out}));
        response.set_value({{static_cast<unsigned char>(code)}});pump_matching();
        assert(!panel && callbacks.size()==1 && callbacks.back()[2]==0x0102 && callbacks.back()[4]);
        assert(toast==(code==16?"ROOM IS FULL":"ROOM IS UNAVAILABLE"));
    }
    // Campaign creation uses the normal callback path and identity deadline.
    callbacks.clear();std::memset(memory.data()+request,0,108);vm_write32(request+16,4);
    assert(select_campaign(1,0));auto campaign_host=campaign::sessions.snapshot("fixture","BrowserPlayer",1);assert(campaign_host);
    assert(!call("sceNpMatching2CreateJoinRoom",{context,request,options,out}));
    response.set_value(campaign_reply(campaign_host->selected,900,true));pump_matching();
    assert(callbacks.size()==1 && !callbacks.back()[4]);
    assert(campaign::sessions.snapshot("fixture","BrowserPlayer",1)->room==900);
    notify_campaign_join(900,campaign_host->selected);
    using Phase=campaign::MissionPhase;
    using MissionAction=campaign::MissionAction;
    assert(!campaign_offer_mission(Phase::selection,1,2,true));
    const auto choice=*campaign_mission_choice(Phase::selection);
    const auto selection_requests=submitted.size();
    assert(!campaign_offer_mission(Phase::selection,1,2,true) && submitted.size()==selection_requests);
    response.set_value({{0}});pump_matching();
    auto ack=choice;ack.action=MissionAction::commit;
    notify_campaign(900,17,campaign::encode_mission_change(ack));
    assert(!campaign_committed_mission(Phase::selection)); // Guest cannot commit.
    ack.action=MissionAction::ready;
    notify_campaign(900,18,campaign::encode_mission_change(ack));
    assert(!campaign_offer_mission(Phase::selection,1,2,true) && submitted.size()==selection_requests);
    notify_campaign(900,17,campaign::encode_mission_change(ack));
    assert(!campaign_offer_mission(Phase::selection,1,2,true) && submitted.size()==selection_requests+1);
    assert(!campaign_committed_mission(Phase::selection)); // Host also waits for send acknowledgement.
    response.set_value({{0}});pump_matching();
    assert(campaign_committed_mission(Phase::selection)->mission==2);
    // The guest's dismiss request can precede host RoundEnter, but not skip
    // another mission, come from a stranger or grant itself start authority.
    using Action=campaign::BriefingAction;
    campaign::Briefing guest_ready{campaign_host->selected.session,1,1,0,Action::dismiss};
    notify_campaign(900,17,campaign::encode_briefing(guest_ready));
    campaign_begin_round(1,1,0);
    const auto before_start=submitted.size();
    assert(!campaign_briefing_ready(false) && submitted.size()==before_start+1);
    assert(!campaign_briefing_ready(false) && submitted.size()==before_start+1);
    response.set_value({{0}});pump_matching();assert(campaign_briefing_ready(false));
    // A fresh round cannot inherit a previous dismiss; host confirm waits for
    // the exact negotiated peer to reach briefing before releasing either.
    campaign_begin_round(2,1,0);
    assert(!campaign_pause(true));response.set_value({{0}});pump_matching();assert(campaign_pause(true));
    campaign::Pause pause_vote{campaign_host->selected.session,2,1,campaign::PauseAction::request,true};
    notify_campaign(900,18,campaign::encode_pause(pause_vote)); // Stranger cannot keep host paused.
    assert(campaign_pause(false));response.set_value({{0}});pump_matching();assert(!campaign_pause(false));
    notify_campaign(900,17,campaign::encode_pause(pause_vote));
    assert(!campaign_pause(false));response.set_value({{0}});pump_matching();assert(campaign_pause(false));
    pause_vote.sequence=2;pause_vote.paused=false;
    notify_campaign(900,17,campaign::encode_pause(pause_vote));
    assert(campaign_pause(false));response.set_value({{0}});pump_matching();assert(!campaign_pause(false));
    const auto before_second_start=submitted.size();
    assert(!campaign_briefing_ready(true));
    guest_ready.round=2;guest_ready.action=Action::start;
    notify_campaign(900,17,campaign::encode_briefing(guest_ready));
    assert(!campaign_briefing_ready(false) && submitted.size()==before_second_start);
    guest_ready.action=Action::ready;
    notify_campaign(900,18,campaign::encode_briefing(guest_ready));
    assert(!campaign_briefing_ready(false) && submitted.size()==before_second_start);
    notify_campaign(900,17,campaign::encode_briefing(guest_ready));
    assert(!campaign_briefing_ready(false) && submitted.size()==before_second_start+1);
    response.set_value({{0}});pump_matching();assert(campaign_briefing_ready(false));
    // Either human can request debrief Continue, but only the host commits.
    assert(!campaign_offer_mission(Phase::progression,1,1));
    auto advance=*campaign_mission_choice(Phase::progression);
    response.set_value({{0}});pump_matching();
    advance.action=MissionAction::advance;
    const auto before_advance=submitted.size();
    notify_campaign(900,18,campaign::encode_mission_change(advance));
    assert(!campaign_offer_mission(Phase::progression,1,1) && submitted.size()==before_advance);
    auto wrong_advance=advance;wrong_advance.mission=2;
    notify_campaign(900,17,campaign::encode_mission_change(wrong_advance));
    assert(!campaign_offer_mission(Phase::progression,1,1) && submitted.size()==before_advance);
    notify_campaign(900,17,campaign::encode_mission_change(advance));
    assert(!campaign_offer_mission(Phase::progression,1,1) && submitted.size()==before_advance+1);
    response.set_value({{0}});pump_matching();
    assert(campaign_committed_mission(Phase::progression));
    uint32_t timer=0x422c0000;
    assert(!campaign_final_time(timer) && submitted.back()==Request::send_room_message);
    const auto outcome_request_count=submitted.size();
    assert(!campaign_final_time(timer) && submitted.size()==outcome_request_count);
    response.set_value({{0}});pump_matching();
    timer=0;assert(campaign_final_time(timer) && timer==0x422c0000);
    campaign_begin_round(2,1,0);
    assert(!campaign_final_time(timer));response.set_value({{0}});pump_matching();
    campaign::sessions.clear();
    // The invitation deadline limits establishment, not an already bound room.
    // Place it close to expiry without making the fixture wait two minutes.
    const campaign::Mission established{1,0,55};
    assert(campaign::sessions.begin(established,"fixture","BrowserPlayer",1,0,true,
        std::chrono::steady_clock::now()-std::chrono::milliseconds(119500)));
    auto established_host=campaign::sessions.snapshot("fixture","BrowserPlayer",1);
    assert(campaign::sessions.bind(established_host->epoch,900,established));
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    callbacks.clear();std::memset(memory.data()+request,0,48);vm_write64(request,900);
    assert(!call("sceNpMatching2SetRoomDataInternal",{context,request,options,out}));
    response.set_value({{0}});pump_matching();
    assert(callbacks.size()==1 && !callbacks.back()[4]);
    assert(campaign::sessions.snapshot("fixture","BrowserPlayer",1)->room==900);
    callbacks.clear();
    assert(!call("sceNpMatching2SetRoomDataInternal",{context,request,options,out}));
    response.set_value({{1}});pump_matching();
    assert(callbacks.size()==1 && callbacks.back()[4]);
    assert(campaign::sessions.snapshot("fixture","BrowserPlayer",1)->room==900);
    campaign::sessions.clear();
    // An exact-room invite is required; a different room cannot even submit.
    assert(campaign::sessions.begin({1,0,42},"fixture","BrowserPlayer",1,901,false));
    std::memset(memory.data()+request,0,48);vm_write64(request,902);
    const auto before_wrong=submitted.size();
    assert(call("sceNpMatching2JoinRoom",{context,request,options,out})==0x8002230a);
    assert(submitted.size()==before_wrong);
    vm_write64(request,901);callbacks.clear();
    assert(!call("sceNpMatching2JoinRoom",{context,request,options,out}));
    response.set_value(campaign_reply({1,0,42},901,false,false));pump_matching();
    assert(callbacks.size()==1 && callbacks.back()[4] && submitted.back()==Request::leave_room);
    assert(!campaign::sessions.snapshot("fixture","BrowserPlayer",1));
    // A completed old join leaves its room without binding a replacement session.
    assert(campaign::sessions.begin({1,0,43},"fixture","BrowserPlayer",1,903,false));
    vm_write64(request,903);callbacks.clear();
    assert(!call("sceNpMatching2JoinRoom",{context,request,options,out}));
    campaign::sessions.clear();assert(campaign::sessions.begin({2,0,44},"fixture","BrowserPlayer",1,904,false));
    response.set_value(campaign_reply({1,0,43},903,false));pump_matching();
    assert(callbacks.empty() && submitted.back()==Request::leave_room);
    assert(campaign::sessions.snapshot("fixture","BrowserPlayer",1)->expected_room==904);
    campaign::sessions.clear();
    // Only the room owner may supply an outcome, bound to session and round.
    assert(campaign::sessions.begin({1,0,45},"fixture","BrowserPlayer",1,905,false));
    vm_write64(request,905);callbacks.clear();
    assert(!call("sceNpMatching2JoinRoom",{context,request,options,out}));
    response.set_value(campaign_reply({1,0,45},905,false));pump_matching();
    campaign_begin_round(1,1,0);
    assert(!campaign_pause(true));response.set_value({{0}});pump_matching();
    campaign::Pause pause_notice{45,1,1,campaign::PauseAction::state,true};
    notify_campaign(905,17,campaign::encode_pause(pause_notice));assert(!campaign_pause(true));
    notify_campaign(905,16,campaign::encode_pause(pause_notice));assert(campaign_pause(true));
    assert(campaign_pause(false));response.set_value({{0}});pump_matching();
    pause_notice.sequence=2;pause_notice.paused=false;
    notify_campaign(905,16,campaign::encode_pause(pause_notice));assert(!campaign_pause(false));
    campaign::MissionChange selected_mission{45,1,0,1,2,Phase::selection,MissionAction::offer};
    notify_campaign(905,17,campaign::encode_mission_change(selected_mission));
    assert(!campaign_mission_choice(Phase::selection)); // Local guest cannot offer a mission.
    notify_campaign(905,16,campaign::encode_mission_change(selected_mission));
    assert(campaign_mission_choice(Phase::selection)==selected_mission);
    auto selected_commit=selected_mission;selected_commit.action=MissionAction::commit;
    notify_campaign(905,16,campaign::encode_mission_change(selected_commit));
    assert(!campaign_committed_mission(Phase::selection)); // UI has not applied the proposal.
    assert(campaign_apply_mission(Phase::selection,1));response.set_value({{0}});pump_matching();
    notify_campaign(906,16,campaign::encode_mission_change(selected_commit));
    assert(!campaign_committed_mission(Phase::selection));
    notify_campaign(905,16,campaign::encode_mission_change(selected_commit));
    assert(campaign_committed_mission(Phase::selection)->mission==2);
    auto next=selected_mission;next.phase=Phase::progression;next.round=1;next.mission=3;
    notify_campaign(905,16,campaign::encode_mission_change(next));
    assert(campaign_mission_choice(Phase::progression)==next);
    auto next_commit=next;next_commit.action=MissionAction::commit;
    assert(campaign_apply_mission(Phase::progression,1,true));
    const auto requested_advance=submitted.size();
    assert(campaign_apply_mission(Phase::progression,1,true) && submitted.size()==requested_advance);
    response.set_value({{0}});pump_matching();
    assert(campaign_apply_mission(Phase::progression,1,true) && submitted.size()==requested_advance);
    assert(!campaign_committed_mission(Phase::progression)); // Request alone never releases the guest.
    notify_campaign(905,16,campaign::encode_mission_change(next_commit));
    assert(campaign_committed_mission(Phase::progression));
    assert(!campaign_briefing_ready(false));response.set_value({{0}});pump_matching();
    // Only host start closes the guest's briefing, even after local confirm.
    assert(!campaign_briefing_ready(true));response.set_value({{0}});pump_matching();
    campaign::Briefing start_briefing{45,1,1,0,Action::start};
    notify_campaign(905,17,campaign::encode_briefing(start_briefing));assert(!campaign_briefing_ready(false));
    auto bad_briefing=start_briefing;bad_briefing.session=44;
    notify_campaign(905,16,campaign::encode_briefing(bad_briefing));assert(!campaign_briefing_ready(false));
    bad_briefing=start_briefing;bad_briefing.mission=1;
    notify_campaign(905,16,campaign::encode_briefing(bad_briefing));assert(!campaign_briefing_ready(false));
    bad_briefing=start_briefing;bad_briefing.action=Action::dismiss;
    notify_campaign(905,16,campaign::encode_briefing(bad_briefing));assert(!campaign_briefing_ready(false));
    notify_campaign(905,16,campaign::encode_briefing(start_briefing));assert(campaign_briefing_ready(false));
    const auto notify_outcome=[&](uint64_t room_id,uint16_t sender,campaign::Outcome value) {
        Bytes message;number(message,1,1);Bytes cast;number(cast,1,1);data(message,2,cast);
        data(message,5,campaign::encode_outcome(value));
        auto wire=frame_protobuf({},message);
        for (unsigned i=0;i<2;++i) wire.insert(wire.begin(),static_cast<unsigned char>(sender>>(8*(1-i))));
        for (unsigned i=0;i<8;++i) wire.insert(wire.begin()+i,static_cast<unsigned char>(room_id>>(8*i)));
        notifications.push_back({9,std::move(wire)});pump_matching();
    };
    const campaign::Outcome final{45,1,0x422c0000,1,0};
    notify_outcome(905,17,final);timer=0;assert(!campaign_final_time(timer));
    auto stale=final;stale.round=2;notify_outcome(905,16,stale);assert(!campaign_final_time(timer));
    stale=final;stale.session=44;notify_outcome(905,16,stale);assert(!campaign_final_time(timer));
    notify_outcome(906,16,final);assert(!campaign_final_time(timer));
    notify_outcome(905,16,final);assert(campaign_final_time(timer) && timer==final.remaining);
    campaign_begin_round(2,1,0);notify_outcome(905,16,final);assert(!campaign_final_time(timer));
    notify_campaign(905,16,campaign::encode_mission_change(next_commit));
    assert(!campaign_mission_choice(Phase::progression));
    const auto active_campaign=campaign::sessions.snapshot("fixture","BrowserPlayer",1);
    assert(active_campaign && !campaign_control_failed());
    campaign::transport_failed(active_campaign->epoch-1);assert(!campaign_control_failed());
    campaign::transport_failed(active_campaign->epoch);assert(campaign_control_failed());
    campaign::transport_failed(active_campaign->epoch-1);assert(campaign_control_failed()); // Late old failure cannot erase it.
    campaign::sessions.clear();assert(!campaign_control_failed());
    search();assert(!call("sceNpMatching2DestroyContext",{context}));pump_matching();
    assert(!panel && callbacks.empty());
    puts("PASS: public room selection, empty and single results, refresh, full rooms, cancellation and context cleanup");
}
