#include "matching.h"
#include "signaling.h"
#include "client.h"
#include "matching_data.h"
#include "campaign_outcome.h"
#include "campaign_pause.h"
#include "campaign_recovery.h"
#include "fps_overlay.h"
#include "stubs.h"
#include "ppu_recomp.h"
#include "ps3emu/nid.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <utility>

extern "C" int np_is_initialized();
extern "C" int32_t cellSysutilQueueGuestCallbackArgs(uint32_t, const uint64_t*);

namespace tb::rpcn {
bool guest_range(uint64_t addr, uint64_t size) {
    return addr>=0x10000 && addr<0xe0000000 && size<=0xe0000000-addr &&
           (!ppu_vm_size || (addr<=ppu_vm_size && size<=ppu_vm_size-addr));
}

uint64_t read_le(std::span<const unsigned char> bytes) {
    uint64_t result=0;
    for (size_t i=0;i<bytes.size();++i) result|=uint64_t(bytes[i]) << (i*8);
    return result;
}

namespace {

using namespace std::chrono_literals;
constexpr uint32_t not_initialized=0x80022303, context_max=0x80022304, no_context=0x80022306;
constexpr uint32_t already_started=0x80022307, not_started=0x80022308, invalid_argument=0x8002230a;
constexpr uint32_t invalid_server=0x8002230c, timeout=0x8002231d, closed=0x80022322;
constexpr uint32_t server_unavailable=0x8002232d, event_not_found=0x80022339;
constexpr uint16_t server_info_event=0x0001, world_list_event=0x0002;
constexpr uint16_t context_started=0x6f02, context_failed=0x6f01, context_stopped=0x6f03;

struct Callback { uint32_t opd=0, arg=0; };

struct Context {
    Bytes communication_id;
    Callback life, room_event, room_message;
    std::future<Reply> discovery;
    std::vector<uint16_t> servers;
    uint64_t room=0;
    uint32_t room_flags=0;
    uint16_t owner=0;
    uint16_t campaign_local=0,campaign_peer=0;
    bool started=false;
};

struct Event { uint16_t context; Image image; };

struct Completion {
    uint16_t context, event;
    uint32_t id;
    Callback callback;
    Request command;
    std::future<Reply> reply;
    Bytes communication_id;
    bool cancelled=false;
    uint16_t previous_owner=0;
    uint64_t campaign_epoch=0;
    uint64_t campaign_identity_generation=0;
    std::chrono::steady_clock::time_point campaign_deadline=std::chrono::steady_clock::time_point::max();
};

struct GuestCall {
    uint16_t context;
    uint32_t opd;
    std::array<uint64_t,8> args;
};

struct PublicRoom {
    uint32_t offset;
    uint64_t id;
    uint16_t players, slots, open_public;
    std::string label;
};

struct RoomBrowser {
    uint16_t context;
    uint32_t request;
    Callback callback;
    Bytes packet;
    std::future<Reply> reply;
    Image image;
    std::vector<PublicRoom> rooms;
    size_t selected=0;
    std::chrono::steady_clock::time_point deadline;
};

std::mutex lock;
bool initialized;
bool room_exited=false;
uint32_t next_context=1, next_request=1, next_event=1;
std::map<uint16_t,Context> contexts;
std::map<uint32_t,Event> events;
std::vector<Completion> completions;
std::vector<GuestCall> calls;
std::optional<RoomBrowser> browser;
bool discovery_event_pending=false;
uint32_t discovery_event_node=0;
campaign::Outcomes campaign_outcomes;
uint64_t outcome_epoch=0;
struct PendingOutcome {
    campaign::Outcome value;
    std::future<Reply> reply;
    std::chrono::steady_clock::time_point deadline;
};
std::optional<PendingOutcome> pending_outcome;
campaign::Briefings campaign_briefings;
uint64_t briefing_epoch=0;
bool briefing_ready_sent=false,briefing_dismiss_sent=false,briefing_start_sent=false,briefing_failed=false;
campaign::ControlWait briefing_wait,outcome_wait;
struct PendingBriefing {
    campaign::BriefingAction action;
    std::future<Reply> reply;
    std::chrono::steady_clock::time_point deadline;
};
std::vector<PendingBriefing> pending_briefings; // At most ready + dismiss, or one host start.

struct MissionChannel {
    campaign::MissionGate gate;
    uint64_t epoch=0;
    uint32_t offered=0,ready=0,committed=0,requested=0;
    bool failed=false;
    campaign::ControlWait commit_wait;
    struct Pending {
        campaign::MissionChange value;
        std::future<Reply> reply;
        std::chrono::steady_clock::time_point deadline;
    };
    std::optional<Pending> pending;
    void reset(uint64_t generation,uint64_t nonce,uint32_t round,campaign::MissionPhase phase) {
        epoch=generation;gate.reset(nonce,round,phase);pending.reset();
        offered=ready=committed=requested=0;failed=false;commit_wait.reset();
    }
};
MissionChannel selection_channel,progression_channel;
campaign::PauseVotes pause_votes;
uint64_t pause_epoch=0;
bool pause_published=false,pause_failed=false;
struct PendingPause {
    campaign::Pause value;
    std::future<Reply> reply;
    std::chrono::steady_clock::time_point deadline;
};
std::optional<PendingPause> pending_pause;
void reset_pause(uint64_t epoch=0,uint64_t nonce=0,uint32_t round=0) {
    pause_epoch=epoch;pause_votes.reset(nonce,round);pending_pause.reset();
    pause_published=pause_failed=false;
}
MissionChannel& mission_channel(campaign::MissionPhase phase) {
    return phase==campaign::MissionPhase::selection?selection_channel:progression_channel;
}
void reset_mission_channels(uint64_t epoch=0,uint64_t nonce=0) {
    selection_channel.reset(epoch,nonce,0,campaign::MissionPhase::selection);
    progression_channel.reset(epoch,nonce,0,campaign::MissionPhase::progression);
    reset_pause();
}
void send_mission(MissionChannel& channel,campaign::MissionChange value,
                  const campaign::Selection& selected,const Relationships& who) {
    if (channel.pending || channel.failed) return;
    const auto ctx=std::find_if(contexts.begin(),contexts.end(),[&](const auto& entry) {
        return entry.second.room==selected.room && entry.second.started;
    });
    if (ctx==contexts.end()) return;
    const auto packet=frame_protobuf(ctx->second.communication_id,
        campaign_outcome_request(selected.room,campaign::encode_mission_change(value)));
    const auto deadline=std::chrono::steady_clock::now()+5s;
    channel.pending.emplace(value,submit(Request::send_room_message,packet,who.generation,deadline),deadline);
}
void pump_mission_channel(MissionChannel& channel) {
    if (!channel.pending) return;
    auto& pending=*channel.pending;
    const bool ready=pending.reply.wait_for(0ms)==std::future_status::ready;
    if (!ready && std::chrono::steady_clock::now()<pending.deadline) return;
    const auto reply=ready?pending.reply.get().body:Bytes{};
    if (!reply.empty() && !reply[0]) {
        if (pending.value.action==campaign::MissionAction::commit) channel.gate.commit();
    } else if (!channel.failed) {
        channel.failed=true;
        tb_show_network_toast("CAMPAIGN MISSION CONNECTION FAILED","LEAVE AND INVITE YOUR FRIEND AGAIN");
    }
    channel.pending.reset();
}

void reset_briefing(uint64_t epoch=0,uint64_t nonce=0) {
    campaign_briefings.reset(nonce);briefing_epoch=epoch;pending_briefings.clear();briefing_wait.reset();
    briefing_ready_sent=briefing_dismiss_sent=briefing_start_sent=briefing_failed=false;
}

bool trace_enabled() {
    static const bool enabled = [] {
        const char* value=getenv("TB_OFFLINE_TRACE");
        return value && value[0]=='1';
    }();
    return enabled;
}

void drop_context_work(uint16_t id) {
    if (browser && browser->context==id) { browser.reset();tb_panel_close(); }
    // Keep pending room joins long enough to clean up a successful late reply.
    for (auto& completion:completions)
        if (completion.context==id) completion.cancelled=true;
    std::erase_if(calls,[=](const auto& item){return item.context==id;});
    std::erase_if(events,[=](const auto& item){return item.second.context==id;});
}

void leave(const Bytes& communication_id,uint64_t room) {
    if (!room) return;
    Bytes body{8}; // LeaveRoomRequest.roomId, wire type varint.
    while (room>=128) {
        body.push_back(static_cast<unsigned char>((room&127)|128));
        room>>=7;
    }
    body.push_back(static_cast<unsigned char>(room));
    submit(Request::leave_room,frame_protobuf(communication_id,body));
}

void clear_matching() {
    campaign_outcomes.clear();pending_outcome.reset();outcome_epoch=0;outcome_wait.reset();
    reset_briefing();
    reset_mission_channels();
    campaign::sessions.clear();
    reset_signaling();
    initialized=false;
    discovery_event_pending=false;
    discovery_event_node=0;
    for (const auto& [id,context]:contexts) {
        if (context.room) room_exited=true;
        leave(context.communication_id,context.room);
        drop_context_work(id);
    }
    contexts.clear();
    events.clear();
    calls.clear();
}

void context_event(uint16_t id, const Context& ctx, uint16_t event, uint32_t error) {
    if (ctx.life.opd)
        calls.push_back({id,ctx.life.opd,{id,event,error?10u:11u,error,ctx.life.arg}});
    if (trace_enabled()) fprintf(stderr,"[rpcn-matching] context=%u event=0x%04x error=0x%08x\n",id,event,error);
}

void finish_discovery(uint16_t id, Context& ctx) {
    const auto body=ctx.discovery.get().body;
    const auto count=body.size()>=3 && !body[0] ? read_le(std::span(body).subspan(1,2)) : 0;
    if (!count || count>64 || body.size()!=3+2*count) {
        context_event(id,ctx,context_failed,server_unavailable);
        return;
    }
    for (uint32_t i=0;i<count;++i)
        ctx.servers.push_back(static_cast<uint16_t>(read_le(std::span(body).subspan(3+i*2,2))));
    ctx.started=true;
    context_event(id,ctx,context_started,0);
    if (trace_enabled()) fprintf(stderr,"[rpcn-matching] server list size=%zu first=%u\n",ctx.servers.size(),ctx.servers.front());
}

Image world_image(const Reply& reply) {
    const auto body=std::span(reply.body);
    if (body.size()<5 || body[0]) return {};
    const auto count=static_cast<uint32_t>(read_le(body.subspan(1,4)));
    if (count>64 || body.size()!=5+4*count) return {};
    Image result{Bytes(8+60*count),{}};
    if (count) result.pointer(0,8);
    result.write(4,count,4);
    for (uint32_t i=0;i<count;++i) result.write(8+60*i,read_le(body.subspan(5+4*i,4)),4);
    if (trace_enabled()) fprintf(stderr,"[rpcn-matching] world list size=%u first=%u\n",
                                 count,count?static_cast<uint32_t>(read_le(body.subspan(5,4))):0u);
    return result;
}

uint32_t store_image(uint16_t ctx,Image image) {
    if (image.bytes.empty()) return 0;
    if (events.size()>=128) events.erase(events.begin());
    const auto key=next_event++;
    events.emplace(key,Event{ctx,std::move(image)});
    return key;
}

uint32_t request_id(uint32_t options) {
    return (options?uint32_t(vm_read16(options+12))<<16:0) | (next_request++ & 0xffff);
}

void answer(uint16_t ctx, uint16_t event, uint32_t id, Callback cb, uint32_t error, Image image={}) {
    if (!cb.opd) return;
    const size_t size=image.bytes.size();
    const auto key=store_image(ctx,std::move(image));
    calls.push_back({ctx,cb.opd,{ctx,id,event,key,error,size,cb.arg}});
    if (trace_enabled())
        fprintf(stderr,"[rpcn-matching] ctx=%u req=%u event=0x%04x key=%u error=0x%08x bytes=%zu\n",
                ctx,id,event,key,error,size);
}

void show_browser() {
    std::vector<std::string> labels;
    if (!browser->reply.valid())
        for (const auto& room:browser->rooms) labels.push_back(room.label);
    tb_panel_show(browser->reply.valid()?InvitePicker::searching_rooms:InvitePicker::rooms,labels,browser->selected);
}

void finish_browser(Image image,uint32_t error=0) {
    answer(browser->context,0x0106,browser->request,browser->callback,error,std::move(image));
    browser.reset();
    tb_panel_close();
}

void pump_browser() {
    if (!browser) return;
    if (!contexts.contains(browser->context) || status().state!=State::online) {
        finish_browser({},closed);
        return;
    }
    auto& view=*browser;
    const auto buttons=tb_panel_take_input();
    if (buttons&0x2000) {
        // cellPadGetData forwards this press to the title's search cancellation
        // handler. Returning an empty search result would start another search.
        browser.reset();
        tb_panel_close();
        return;
    }
    if (view.reply.valid()) {
        if (view.reply.wait_for(0ms)!=std::future_status::ready) {
            if (std::chrono::steady_clock::now()<view.deadline) return;
            view.reply={};
            tb_show_network_toast("ROOM SEARCH TIMED OUT","PRESS SQUARE OR A TO RETRY");
        } else {
            const auto reply=view.reply.get();
            try {
                if (reply.body.empty() || reply.body.front()) throw std::runtime_error("Room search failed");
                auto result=room_reply(Request::search_room,reply,status().npid);
                const auto selected_id=view.rooms.empty()?0:view.rooms[view.selected].id;
                std::vector<PublicRoom> rooms;
                auto offset=static_cast<uint32_t>(result.image.read(12,4));
                for (unsigned i=0;i<result.count;++i) {
                    if (!offset || offset+88>result.image.bytes.size()) throw std::runtime_error("Invalid public room entry");
                    const auto owner=static_cast<uint32_t>(result.image.read(offset+48,4));
                    std::string name;
                    if (owner && owner+16<=result.image.bytes.size())
                        for (unsigned j=0;j<16 && result.image.bytes[owner+j];++j)
                            name.push_back(result.image.bytes[owner+j]);
                    const auto id=result.image.read(offset+24,8);
                    const auto players=static_cast<uint16_t>(result.image.read(offset+38,2));
                    const auto slots=static_cast<uint16_t>(result.image.read(offset+34,2));
                    const auto open_public=static_cast<uint16_t>(result.image.read(offset+32,2));
                    if (name.empty()) name="ROOM "+std::to_string(id);
                    rooms.push_back({offset,id,players,slots,open_public,name+"  "+std::to_string(players)+"/"+std::to_string(slots)});
                    offset=static_cast<uint32_t>(result.image.read(offset,4));
                }
                view.image=std::move(result.image);
                view.rooms=std::move(rooms);
                const auto selected=std::find_if(view.rooms.begin(),view.rooms.end(),[=](const auto& room){return room.id==selected_id;});
                view.selected=selected==view.rooms.end()?0:static_cast<size_t>(selected-view.rooms.begin());
                if (trace_enabled()) fprintf(stderr,"[rpcn-browser] rooms=%zu selected=%zu\n",view.rooms.size(),view.selected);
            } catch (const std::runtime_error& error) {
                fprintf(stderr,"[rpcn-browser] %s\n",error.what());
                tb_show_network_toast("ROOM SEARCH FAILED","PRESS SQUARE OR A TO RETRY");
            }
        }
        show_browser();
        return;
    }
    if (buttons&0x8000) {
        view.reply=submit(Request::search_room,view.packet);
        view.deadline=std::chrono::steady_clock::now()+8s;
        if (!view.reply.valid()) tb_show_network_toast("ROOM SEARCH FAILED","CHECK CONNECTION AND RETRY");
        show_browser();
    } else if ((buttons&0x50) && !view.rooms.empty()) {
        view.selected=(view.selected+(buttons&0x40?1:view.rooms.size()-1))%view.rooms.size();
        show_browser();
    } else if ((buttons&0x4000) && !view.rooms.empty()) {
        const auto& selected=view.rooms[view.selected];
        if (!selected.open_public) {
            tb_show_network_toast("ROOM IS FULL","REFRESH OR CHOOSE ANOTHER ROOM");
            return;
        }
        if (trace_enabled()) fprintf(stderr,"[rpcn-browser] selected room=%llu\n",static_cast<unsigned long long>(selected.id));
        auto image=std::move(view.image);
        image.write(0,1,4);image.write(4,1,4);image.write(8,1,4);
        image.write(12,selected.offset,4);image.write(selected.offset,0,4);
        std::erase(image.pointers,selected.offset);
        finish_browser(std::move(image));
    }
}

enum class Op {
    init, term, create, destroy, context_callback, start, stop, abort,
    server_list, server_info, world_list, event_data, room_callback, message_callback, signaling_callback,
    create_room, search_room, join_room, leave_room, set_room_data, send_message, ping_room, kick
};

uint32_t perform(Op operation, const ppu_context& c) {
    const uint32_t id=c.gpr[3], req=c.gpr[4], opt=c.gpr[5], out=c.gpr[6];
    if (operation==Op::init) {
        if (!np_is_initialized()) return not_initialized;
        if (initialized) return 0x80022302;
        initialized=true;
        return 0;
    }
    if (!initialized) return not_initialized;
    if (operation==Op::term) { clear_matching(); return 0; }
    if (operation==Op::create) {
        if (!guest_range(c.gpr[3],36) || !guest_range(c.gpr[4],12) ||
            !guest_range(c.gpr[5],128) || !guest_range(c.gpr[6],2)) return invalid_argument;
        if (contexts.size()>=16 || next_context>0xffff) return context_max;
        Context ctx;
        for (unsigned i=0;i<9;++i) {
            const auto ch=vm_read8(req+i);
            if (!((ch>='A' && ch<='Z') || (ch>='0' && ch<='9'))) return invalid_argument;
            ctx.communication_id.push_back(ch);
        }
        const auto suffix=vm_read8(req+10);
        if (vm_read8(req+9)!=0 || suffix>99) return invalid_argument;
        ctx.communication_id.insert(ctx.communication_id.end(),{'_',static_cast<unsigned char>('0'+suffix/10),
                                                                  static_cast<unsigned char>('0'+suffix%10)});
        const auto context_id=static_cast<uint16_t>(next_context++);
        contexts.emplace(context_id,std::move(ctx));
        vm_write16(out,context_id);
        return 0;
    }
    const auto it=id<=0xffff?contexts.find(static_cast<uint16_t>(id)):contexts.end();
    if (it==contexts.end()) return no_context;
    const auto ctx_id=it->first;
    auto& ctx=it->second;
    switch (operation) {
    case Op::destroy:
        discovery_event_pending=false;
        if (ctx.room) room_exited=true;
        leave(ctx.communication_id,ctx.room);
        drop_context_work(ctx_id);
        contexts.erase(it);
        return 0;
    case Op::context_callback:
        if (req && !guest_range(c.gpr[4],8)) return invalid_argument;
        ctx.life={req,opt};
        return 0;
    case Op::start:
        if (ctx.started || ctx.discovery.valid()) return already_started;
        ctx.discovery=submit(Request::server_list,ctx.communication_id);
        return ctx.discovery.valid()?0:server_unavailable;
    case Op::stop:
    case Op::abort:
        discovery_event_pending=false;
        if (!ctx.started && !ctx.discovery.valid()) return not_started;
        ctx.discovery={};
        ctx.started=false;
        if (ctx.room) room_exited=true;
        leave(ctx.communication_id,ctx.room);
        ctx.room=0;
        ctx.servers.clear();
        drop_context_work(ctx_id);
        if (operation==Op::stop) context_event(ctx_id,ctx,context_stopped,0);
        return 0;
    case Op::server_list: {
        if (ctx.discovery.valid()) {
            // This API returns IDs synchronously, including when called just after ContextStartAsync.
            if (ctx.discovery.wait_for(500ms)!=std::future_status::ready) return timeout;
            finish_discovery(ctx_id,ctx);
        }
        if (!ctx.started || status().state!=State::online) return server_unavailable;
        const auto count=std::min<size_t>(opt,ctx.servers.size());
        if (req && count && !guest_range(c.gpr[4],count*2)) return invalid_argument;
        for (size_t i=0;req && i<count;++i) vm_write16(req+2*i,ctx.servers[i]);
        return static_cast<uint32_t>(ctx.servers.size());
    }
    case Op::server_info:
    case Op::world_list: {
        if (!ctx.started) return not_started;
        if (status().state!=State::online) return server_unavailable;
        if (!guest_range(c.gpr[4],2) || (opt && !guest_range(c.gpr[5],16)) ||
            (out && !guest_range(c.gpr[6],4))) return invalid_argument;
        const auto server=vm_read16(req);
        if (std::find(ctx.servers.begin(),ctx.servers.end(),server)==ctx.servers.end()) return invalid_server;
        const Callback cb=opt?Callback{vm_read32(opt),vm_read32(opt+4)}:Callback{};
        if (cb.opd && !guest_range(cb.opd,8)) return invalid_argument;
        if (completions.size()>=128 || calls.size()>=128) return 0x8002231f;
        const auto request=request_id(opt);
        if (operation==Op::server_info) {
            Image result{Bytes(4),{}};
            result.write(0,server,2);
            result.write(2,1,1); // Available, as confirmed by the server-list reply.
            answer(ctx_id,server_info_event,request,cb,0,std::move(result));
        } else {
            auto data=ctx.communication_id;
            data.push_back(static_cast<unsigned char>(server));
            data.push_back(static_cast<unsigned char>(server>>8));
            auto reply=submit(Request::world_list,std::move(data));
            if (!reply.valid()) return server_unavailable;
            completions.push_back({ctx_id,world_list_event,request,cb,Request::world_list,std::move(reply),{}});
        }
        if (out) vm_write32(out,request);
        return 0;
    }
    case Op::event_data: {
        const auto event=events.find(req);
        if (event==events.end() || event->second.context!=ctx_id) return event_not_found;
        const auto& image=event->second.image;
        const auto count=std::min<size_t>(out,image.bytes.size());
        if (!guest_range(c.gpr[5],count)) return invalid_argument;
        for (size_t i=0;i<count;++i) vm_write8(opt+i,image.bytes[i]);
        for (const auto ptr:image.pointers)
            if (ptr+4<=count) vm_write32(opt+ptr,opt+vm_read32(opt+ptr));
        return static_cast<uint32_t>(count);
    }
    case Op::room_callback:
    case Op::message_callback:
    case Op::signaling_callback:
        if (req && !guest_range(c.gpr[4],8)) return invalid_argument;
        if (operation==Op::room_callback) ctx.room_event={req,opt};
        if (operation==Op::message_callback) ctx.room_message={req,opt};
        return 0;
    case Op::kick:
        // Stock RPCN protocol 34 has no kick command. Do not report a fabricated success.
        return ctx.started?0x8002232e:not_started;
    case Op::create_room:
    case Op::search_room:
    case Op::join_room:
    case Op::leave_room:
    case Op::set_room_data:
    case Op::send_message:
    case Op::ping_room: {
        if (operation!=Op::ping_room) discovery_event_pending=false;
        if (!ctx.started) return not_started;
        if (status().state!=State::online) return server_unavailable;
        if (completions.size()>=128 || calls.size()>=128) return 0x8002231f;
        if ((opt && !guest_range(c.gpr[5],16)) || (out && !guest_range(c.gpr[6],4))) return invalid_argument;
        const Callback cb=opt?Callback{vm_read32(opt),vm_read32(opt+4)}:Callback{};
        if (cb.opd && !guest_range(cb.opd,8)) return invalid_argument;
        static constexpr std::array commands{Request::create_room,Request::search_room,Request::join_room,
                                             Request::leave_room,Request::set_room_data,Request::send_room_message,
                                             Request::ping_room_owner};
        static constexpr uint16_t codes[]={0x0101,0x0106,0x0102,0x0103,0x0109,0x0108,0x0e01};
        const auto index=static_cast<size_t>(operation)-static_cast<size_t>(Op::create_room);
        const auto command=commands[index];
        const bool browse=operation==Op::search_room && c.lr==0x001cc8f0 && cb.opd;
        if (browse && browser) return 0x8002231f;
        Bytes data;
        const auto account=relationships();
        const auto selected=campaign::sessions.snapshot(account.endpoint,account.npid,account.generation);
        try {
            if (selected && command==Request::create_room && (!selected->host || selected->room))
                return invalid_argument;
            if (selected && command==Request::join_room &&
                (!guest_range(req,48) || selected->host || selected->expected_room!=vm_read64(req)))
                return invalid_argument;
            data=room_request(command,req,selected?&selected->selected:nullptr);
        } catch (const std::runtime_error& error) {
            if (trace_enabled()) fprintf(stderr,"[rpcn-matching] command=%u %s\n",static_cast<unsigned>(command),error.what());
            return invalid_argument;
        }
        Bytes packet=ctx.communication_id;
        if (command==Request::ping_room_owner) packet.insert(packet.end(),data.begin(),data.end());
        else packet=frame_protobuf(std::move(packet),data);
        auto reply=selected && (command==Request::create_room || command==Request::join_room)
            ?submit(command,std::move(packet),account.generation,selected->deadline)
            :submit(command,browse?packet:std::move(packet));
        if (!reply.valid()) return server_unavailable;
        if (operation==Op::leave_room && ctx.room && vm_read64(req)==ctx.room) room_exited=true;
        const auto request=request_id(opt);
        if (browse) {
            browser.emplace(ctx_id,request,cb,std::move(packet),std::move(reply),Image{},std::vector<PublicRoom>{},0,
                            std::chrono::steady_clock::now()+8s);
            show_browser();
            if (out) vm_write32(out,request);
            return 0;
        }
        completions.push_back({ctx_id,codes[index],request,cb,command,std::move(reply),ctx.communication_id});
        completions.back().campaign_epoch=selected?selected->epoch:0;
        if (selected) {
            completions.back().campaign_identity_generation=account.generation;
            completions.back().campaign_deadline=
                (command==Request::create_room || command==Request::join_room)
                    ?selected->deadline:std::chrono::steady_clock::now()+8s;
        }
        if (out) vm_write32(out,request);
        return 0;
    }
    default:
        return server_unavailable;
    }
}

template<Op operation>
void handler(ppu_context* c) {
    std::lock_guard guard(lock);
    c->gpr[3]=perform(operation,*c);
    static unsigned trace_count=0;
    if (trace_enabled() && trace_count++<1024)
        fprintf(stderr,"[rpcn-matching] guest lr=0x%08x result=0x%08x\n",
                static_cast<uint32_t>(c->lr),static_cast<uint32_t>(c->gpr[3]));
}

}

void reset_matching() {
    std::lock_guard guard(lock);
    clear_matching();
}

bool pump_matching() {
    pump_signaling();
    std::lock_guard guard(lock);
    for (auto& [id,ctx]:contexts)
        if (ctx.discovery.valid() && ctx.discovery.wait_for(0ms)==std::future_status::ready)
            finish_discovery(id,ctx);
    const auto identity=status();
    const auto account=relationships();
    const auto selected=campaign::sessions.snapshot(account.endpoint,account.npid,account.generation);
    if (!selected || selected->epoch!=selection_channel.epoch)
        reset_mission_channels(selected?selected->epoch:0,selected?selected->selected.session:0);
    pump_mission_channel(selection_channel);pump_mission_channel(progression_channel);
    if (!selected || selected->epoch!=pause_epoch) reset_pause();
    else if (pending_pause) {
        const bool ready=pending_pause->reply.wait_for(0ms)==std::future_status::ready;
        if (ready || std::chrono::steady_clock::now()>=pending_pause->deadline) {
            const auto reply=ready?pending_pause->reply.get().body:Bytes{};
            if (!reply.empty() && !reply[0]) pause_votes.acknowledged(pending_pause->value);
            else if (!pause_failed) {
                pause_failed=true;
                tb_show_network_toast("CAMPAIGN PAUSE CONNECTION FAILED","LEAVE AND INVITE YOUR FRIEND AGAIN");
            }
            pending_pause.reset();
        }
    }
    if (!selected || selected->epoch!=briefing_epoch)
        reset_briefing(selected?selected->epoch:0,selected?selected->selected.session:0);
    std::erase_if(pending_briefings,[&](auto& item) {
        const bool ready=item.reply.wait_for(0ms)==std::future_status::ready;
        if (!ready && std::chrono::steady_clock::now()<item.deadline) return false;
        const auto reply=ready?item.reply.get().body:Bytes{};
        if (!reply.empty() && !reply[0]) {
            if (item.action==campaign::BriefingAction::start && !briefing_failed) campaign_briefings.release();
        } else if (!briefing_failed) {
            briefing_failed=true;
            tb_show_network_toast("CAMPAIGN START CONNECTION FAILED","LEAVE AND INVITE YOUR FRIEND AGAIN");
        }
        return true;
    });
    if (!selected || selected->epoch!=outcome_epoch) {
        campaign_outcomes.clear();pending_outcome.reset();outcome_epoch=0;outcome_wait.reset();
    } else if (pending_outcome) {
        const bool ready=pending_outcome->reply.wait_for(0ms)==std::future_status::ready;
        if (ready || std::chrono::steady_clock::now()>=pending_outcome->deadline) {
            const auto reply=ready?pending_outcome->reply.get().body:Bytes{};
            if (!reply.empty() && !reply[0]) campaign_outcomes.accept(pending_outcome->value);
            else {
                campaign::sessions.clear(outcome_epoch);
                tb_show_network_toast("CAMPAIGN RESULT CONNECTION FAILED","LEAVE AND INVITE YOUR FRIEND AGAIN");
            }
            pending_outcome.reset();
        }
    }
    std::erase_if(completions,[&](auto& item) {
        if (item.campaign_epoch && !item.cancelled &&
            std::chrono::steady_clock::now()>=item.campaign_deadline) {
            if (contexts.contains(item.context) && account.generation==item.campaign_identity_generation)
                answer(item.context,item.event,item.id,item.callback,timeout);
            item.cancelled=true;
            if (item.command==Request::create_room || item.command==Request::join_room)
                campaign::sessions.clear(item.campaign_epoch);
        }
        if (item.campaign_epoch && (!selected || selected->epoch!=item.campaign_epoch)) item.cancelled=true;
        if (item.reply.wait_for(0ms)!=std::future_status::ready) return false;
        const auto reply=item.reply.get();
        uint32_t error=0;
        Image image;
        if (reply.body.empty()) error=closed;
        else if (const auto code=reply.body.front()) {
            switch (code) {
            case 14: error=0x80022335; break; // Room has disappeared.
            case 15: error=0x80022328; break;
            case 16: error=0x80022b19; break;
            default: error=server_unavailable; break;
            }
        } else if (item.command==Request::world_list) {
            image=world_image(reply);
            if (image.bytes.empty()) error=server_unavailable;
            else if (!item.cancelled) {
                discovery_event_pending=true;
                discovery_event_node=0;
            }
        } else {
            try {
                auto result=room_reply(item.command,reply,identity.npid);
                auto ctx=contexts.find(item.context);
                const bool joined=item.command==Request::join_room || item.command==Request::create_room;
                const bool campaign_mismatch=joined && !item.cancelled &&
                    (!result.campaign_valid || result.campaign.has_value()!=bool(item.campaign_epoch) ||
                     (selected && selected->epoch!=item.campaign_epoch) ||
                     (item.campaign_epoch && (!selected || selected->epoch!=item.campaign_epoch ||
                       result.campaign!=std::optional(selected->selected) ||
                       (selected->host?(result.member!=result.owner || result.count!=1):
                                        (result.member==result.owner || result.count!=2)) ||
                       !campaign::sessions.bind(item.campaign_epoch,result.room,*result.campaign))));
                if (campaign_mismatch) {
                    leave(item.communication_id,result.room);
                    if (item.campaign_epoch) campaign::sessions.clear(item.campaign_epoch);
                    error=invalid_argument;
                    tb_show_network_toast("CAMPAIGN SESSION IS UNAVAILABLE","CHECK CLIENT VERSION AND INVITATION");
                    result.image={};
                }
                if (campaign_mismatch) { /* Never deliver an incompatible room to the title. */ }
                else if (joined && (item.cancelled || ctx==contexts.end()))
                    { leave(item.communication_id,result.room);if(item.campaign_epoch)campaign::sessions.clear(item.campaign_epoch); }
                else if (ctx!=contexts.end() && !item.cancelled) {
                    if (joined) {
                        ctx->second.room=result.room;
                        ctx->second.owner=result.owner;
                        ctx->second.room_flags=result.flags;
                        ctx->second.campaign_local=result.member;
                        ctx->second.campaign_peer=0;
                        if (item.campaign_epoch)
                            for (const auto& [member,capability]:result.campaign_members)
                                if (member!=result.member && capability==result.campaign) ctx->second.campaign_peer=member;
                    }
                    if (item.command==Request::leave_room && ctx->second.room==result.room) {
                        ctx->second.room=0;
                        ctx->second.owner=0;
                        ctx->second.room_flags=0;
                    }
                    if (item.command==Request::get_room_data && ctx->second.room==result.room) {
                        ctx->second.owner=result.owner;
                        const auto cb=ctx->second.room_event;
                        if (cb.opd && item.previous_owner && result.owner!=item.previous_owner) {
                            Image owner{Bytes(32),{}};
                            owner.write(0,item.previous_owner,2);
                            owner.write(2,result.owner,2);
                            owner.write(4,1,1); // SCE_NP_MATCHING2_EVENT_CAUSE_LEAVE_ACTION.
                            const auto key=store_image(item.context,std::move(owner));
                            calls.push_back({item.context,cb.opd,
                                {item.context,result.room,0x1105,key,0,32,cb.arg}});
                        }
                    }
                    if (trace_enabled())
                        fprintf(stderr,"[rpcn-matching] room=%llu members=%u local=%u owner=%u\n",
                                static_cast<unsigned long long>(result.room),result.count,result.member,result.owner);
                }
                image=std::move(result.image);
            } catch (const std::runtime_error& problem) {
                if (trace_enabled()) fprintf(stderr,"[rpcn-matching] %s\n",problem.what());
                error=server_unavailable;
            }
        }
        if (error && item.campaign_epoch &&
            (item.command==Request::create_room || item.command==Request::join_room))
            campaign::sessions.clear(item.campaign_epoch);
        if (error && !item.cancelled && item.command==Request::join_room)
            tb_show_network_toast(error==0x80022b19?"ROOM IS FULL":"ROOM IS UNAVAILABLE","REFRESH THE PUBLIC ROOM LIST");
        if (!item.cancelled) answer(item.context,item.event,item.id,item.callback,error,std::move(image));
        return true;
    });
    pump_browser();
    for (const auto& packet:take_notifications()) {
        try {
            auto notice=room_notice(packet,identity.npid);
            auto ctx=std::find_if(contexts.begin(),contexts.end(),
                                  [&](const auto& entry){return notice.room && entry.second.room==notice.room;});
            if (ctx==contexts.end()) continue;
            const auto id=ctx->first;
            const bool message=notice.event==0x2102;
            const auto cb=message?ctx->second.room_message:ctx->second.room_event;
            auto& room=ctx->second;
            if (message && selected && selected->room==notice.room) {
                const auto at=notice.result.image.read(12,4),size=notice.result.image.read(16,4);
                const auto& bytes=notice.result.image.bytes;
                if (at<=bytes.size() && size<=bytes.size()-at) {
                    const auto payload=std::span(bytes).subspan(at,size);
                    if (campaign::prefix(payload,{'T','B','C','O'})) {
                        // RPCN authenticates the sender member. Only this room's
                        // owner can publish a result for the negotiated mission.
                        if (!selected->host && notice.result.member==room.owner && outcome_epoch==selected->epoch)
                            campaign_outcomes.accept(campaign::decode_outcome(payload));
                        continue; // Never expose internal envelopes to the title.
                    }
                    if (campaign::prefix(payload,{'T','B','C','B'})) {
                        const auto member=notice.result.member;
                        const bool sender_peer=member && member==room.campaign_peer;
                        const auto value=campaign::decode_briefing(payload);
                        // The negotiated guest can request dismissal, but only
                        // the authenticated room owner releases the start gate.
                        const bool owner=member==room.owner;
                        if (briefing_epoch==selected->epoch && sender_peer && member!=room.campaign_local &&
                            ((selected->host && !owner && value.action!=campaign::BriefingAction::start) ||
                             (!selected->host && owner && value.action==campaign::BriefingAction::start)))
                            campaign_briefings.accept(value);
                        continue;
                    }
                    if (campaign::prefix(payload,{'T','B','C','G'})) {
                        const auto value=campaign::decode_mission_change(payload);
                        auto& channel=mission_channel(value.phase);
                        const auto member=notice.result.member;
                        const bool peer=member && member==room.campaign_peer && member!=room.campaign_local;
                        const bool owner=member==room.owner;
                        if (channel.epoch==selected->epoch && peer && !channel.failed &&
                            ((selected->host && !owner && (value.action==campaign::MissionAction::ready || value.action==campaign::MissionAction::advance)) ||
                             (!selected->host && owner && (value.action==campaign::MissionAction::offer || value.action==campaign::MissionAction::commit))))
                            channel.gate.accept(value);
                        continue;
                    }
                    if (campaign::prefix(payload,{'T','B','C','U'})) {
                        const auto member=notice.result.member;
                        const bool peer=member && member==room.campaign_peer && member!=room.campaign_local;
                        if (pause_epoch==selected->epoch && peer && !pause_failed &&
                            (selected->host?member!=room.owner:member==room.owner))
                            pause_votes.accept(campaign::decode_pause(payload),selected->host);
                        continue;
                    }
                }
            }
            if (selected && selected->room==notice.room && notice.event==0x1101 &&
                (!notice.result.campaign_valid || notice.result.campaign_members.size()!=1 ||
                 notice.result.campaign_members.front().second!=std::optional(selected->selected))) {
                // A legacy/unnegotiated member cannot enter Campaign gameplay.
                // Stock RPCN has no kick command, so close this owned session
                // using the normal leave path instead of fabricating a kick.
                leave(room.communication_id,notice.room);
                campaign::sessions.clear(selected->epoch);
                notice.event=0x1104;
                notice.result.image=Image{Bytes(28),{}};
                notice.result.image.write(0,1,1);
                tb_show_network_toast("CAMPAIGN CLIENT IS INCOMPATIBLE","ASK BOTH PLAYERS TO UPDATE");
            }
            if (selected && selected->room==notice.room && notice.result.member!=room.owner) {
                if (notice.event==0x1101) {
                    room.campaign_peer=notice.result.member;
                    campaign::sessions.peer(selected->epoch,true);
                } else if (notice.event==0x1102) {
                    room.campaign_peer=0;
                    campaign::sessions.peer(selected->epoch,false);
                }
            }
            const bool owner_left=notice.event==0x1102 && notice.result.member==room.owner;
            if (owner_left && !(room.room_flags & room_owner_auto_grant)) {
                // Stock RPCN elects a successor even when automatic transfer is disabled.
                // Leave its migrated room and deliver the original departure cause to the game.
                leave(room.communication_id,notice.room);
                const auto& member_update=notice.result.image;
                Image closure{Bytes(28),{}};
                closure.write(0,member_update.read(4,1),1);
                closure.copy(8,std::span(member_update.bytes).subspan(8,20));
                notice.event=0x1104;
                notice.result.image=std::move(closure);
            }
            if (notice.event==0x1104) {
                if (selected && selected->room==notice.room) campaign::sessions.clear(selected->epoch);
                room_exited=true;
                room.room=0;
                room.owner=0;
                room.room_flags=0;
            }
            if (notice.event==0x1106) room.room_flags=notice.result.flags;
            if (owner_left && notice.event==0x1102) {
                // RPCN elects the successor. Fetch that result instead of guessing from member IDs.
                Bytes room_id{8};
                auto value=notice.room;
                while (value>=128) { room_id.push_back((value&127)|128); value>>=7; }
                room_id.push_back(static_cast<unsigned char>(value));
                auto reply=submit(Request::get_room_data,frame_protobuf(ctx->second.communication_id,room_id));
                if (reply.valid()) completions.push_back({id,0,0,{},Request::get_room_data,std::move(reply),
                                                          {},false,ctx->second.owner});
            }
            if (!cb.opd) continue;
            const size_t size=notice.result.image.bytes.size();
            const auto key=store_image(id,std::move(notice.result.image));
            if (message)
                calls.push_back({id,cb.opd,{id,notice.room,notice.result.member,notice.event,key,0,size,cb.arg}});
            else
                calls.push_back({id,cb.opd,{id,notice.room,notice.event,key,0,size,cb.arg}});
            if (trace_enabled())
                fprintf(stderr,"[rpcn-matching] notification ctx=%u room=%llu event=0x%04x member=%u key=%u\n",
                        id,static_cast<unsigned long long>(notice.room),notice.event,notice.result.member,key);
        } catch (const std::runtime_error& problem) {
            if (trace_enabled()) fprintf(stderr,"[rpcn-matching] %s\n",problem.what());
        }
    }
    std::erase_if(calls,[](const auto& call) {
        return !cellSysutilQueueGuestCallbackArgs(call.opd,call.args.data());
    });
    return std::exchange(room_exited,false);
}

void campaign_begin_round(uint32_t round,uint8_t chapter,uint8_t mission) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    campaign_outcomes.clear();pending_outcome.reset();outcome_epoch=0;outcome_wait.reset();
    if (!selected || !selected->room || !selected->peer_present || !round || chapter>=10 || mission>=5) return;
    if (selected->epoch!=selection_channel.epoch)
        reset_mission_channels(selected->epoch,selected->selected.session);
    campaign_outcomes.begin({selected->selected.session,round,0,chapter,mission});
    outcome_epoch=selected->epoch;
    progression_channel.reset(selected->epoch,selected->selected.session,round,campaign::MissionPhase::progression);
    reset_pause(selected->epoch,selected->selected.session,round);
    if (briefing_epoch!=selected->epoch) reset_briefing(selected->epoch,selected->selected.session);
    campaign_briefings.begin({selected->selected.session,round,chapter,mission,campaign::BriefingAction::ready});
    briefing_wait.reset();
    pending_briefings.clear();briefing_ready_sent=briefing_dismiss_sent=briefing_start_sent=briefing_failed=false;
}

bool campaign_offer_mission(campaign::MissionPhase phase,uint8_t chapter,uint8_t mission,bool commit,bool terminal) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->host || !selected->room || !selected->peer_present ||
        (phase!=campaign::MissionPhase::selection && phase!=campaign::MissionPhase::progression)) return false;
    if (selected->epoch!=selection_channel.epoch)
        reset_mission_channels(selected->epoch,selected->selected.session);
    auto& channel=mission_channel(phase);
    commit=commit || channel.gate.peer_requested_continue();
    if (commit && !channel.gate.committed() && channel.commit_wait.expired()) channel.failed=true;
    if (channel.failed || channel.epoch!=selected->epoch) return false;
    auto value=channel.gate.current();
    if (!value || value->chapter!=chapter || value->mission!=mission || value->terminal!=terminal) {
        if (channel.pending) return false; // Coalesce rapid highlight changes.
        try {value=channel.gate.propose(chapter,mission,terminal);}
        catch (const std::runtime_error&) {return false;}
        channel.offered=channel.committed=0;
    }
    if (!channel.pending && channel.offered!=value->sequence) {
        send_mission(channel,*value,*selected,who);
        if (channel.pending) channel.offered=value->sequence;
    } else if (commit && !channel.pending && channel.gate.can_commit() && channel.committed!=value->sequence) {
        value->action=campaign::MissionAction::commit;
        send_mission(channel,*value,*selected,who);
        if (channel.pending) channel.committed=value->sequence;
    }
    return channel.gate.committed();
}

std::optional<campaign::MissionChange> campaign_mission_choice(campaign::MissionPhase phase) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    const auto& channel=mission_channel(phase);
    return selected && selected->room && selected->peer_present && channel.epoch==selected->epoch && !channel.failed
        ?channel.gate.current():std::nullopt;
}

bool campaign_apply_mission(campaign::MissionPhase phase,uint32_t sequence,bool confirm) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    auto& channel=mission_channel(phase);
    if (!selected || selected->host || !selected->room || !selected->peer_present ||
        channel.failed || channel.epoch!=selected->epoch || !channel.gate.apply(sequence)) return false;
    const bool request=confirm && phase==campaign::MissionPhase::progression;
    if (!channel.pending && (channel.ready!=sequence || (request && channel.requested!=sequence))) {
        auto value=*channel.gate.current();
        value.action=request?campaign::MissionAction::advance:campaign::MissionAction::ready;
        send_mission(channel,value,*selected,who);
        if (channel.pending) {
            channel.ready=sequence;
            if (request) channel.requested=sequence;
        }
    }
    return channel.ready==sequence;
}

std::optional<campaign::MissionChange> campaign_committed_mission(campaign::MissionPhase phase) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    const auto& channel=mission_channel(phase);
    return selected && selected->room && selected->peer_present && channel.epoch==selected->epoch &&
        !channel.failed && channel.gate.committed()?channel.gate.current():std::nullopt;
}

bool campaign_control_failed() {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    return selected && (campaign::transport_failure_epoch.load(std::memory_order_acquire)==selected->epoch ||
        (selection_channel.epoch==selected->epoch && selection_channel.failed) ||
        (progression_channel.epoch==selected->epoch && progression_channel.failed) ||
        (pause_epoch==selected->epoch && pause_failed) ||
        (briefing_epoch==selected->epoch && briefing_failed));
}

bool campaign_pause(bool local_menu) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || !selected->room || !selected->peer_present || pause_epoch!=selected->epoch || pause_failed)
        return false;
    pause_votes.local_menu(local_menu);
    const bool desired=selected->host?pause_votes.desired():local_menu;
    if (!pending_pause && desired!=pause_published) {
        const auto ctx=std::find_if(contexts.begin(),contexts.end(),[&](const auto& entry) {
            return entry.second.room==selected->room && entry.second.started;
        });
        if (ctx!=contexts.end()) {
            try {
                const auto value=pause_votes.packet(selected->host);
                const auto packet=frame_protobuf(ctx->second.communication_id,
                    campaign_outcome_request(selected->room,campaign::encode_pause(value)));
                const auto deadline=std::chrono::steady_clock::now()+5s;
                pending_pause.emplace(value,submit(Request::send_room_message,packet,who.generation,deadline),deadline);
                pause_published=desired;
            } catch (const std::runtime_error&) {pause_failed=true;}
        }
    }
    return pause_votes.paused();
}

bool campaign_briefing_ready(bool confirmed) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || selected->epoch!=briefing_epoch || !selected->room || !selected->peer_present || briefing_failed) return false;
    if (campaign_briefings.started()) return true;
    if (confirmed) campaign_briefings.confirm();
    if ((confirmed || briefing_dismiss_sent) && briefing_wait.expired()) {briefing_failed=true;return false;}
    auto value=campaign_briefings.current();
    if (!value) return false;
    const auto ctx=std::find_if(contexts.begin(),contexts.end(),[&](const auto& entry) {
        return entry.second.room==selected->room && entry.second.started;
    });
    if (ctx==contexts.end()) return false;
    const auto send=[&](campaign::BriefingAction action) {
        value->action=action;
        const auto packet=frame_protobuf(ctx->second.communication_id,
            campaign_outcome_request(selected->room,campaign::encode_briefing(*value)));
        const auto deadline=std::chrono::steady_clock::now()+5s;
        pending_briefings.push_back({action,submit(Request::send_room_message,packet,who.generation,deadline),deadline});
    };
    if (selected->host) {
        if (!briefing_start_sent && campaign_briefings.can_start()) {
            send(campaign::BriefingAction::start);briefing_start_sent=true;
        }
    } else if (confirmed && !briefing_dismiss_sent) {
        send(campaign::BriefingAction::dismiss);briefing_dismiss_sent=briefing_ready_sent=true;
    } else if (!briefing_ready_sent) {
        send(campaign::BriefingAction::ready);briefing_ready_sent=true;
    }
    return false;
}

bool campaign_final_time(uint32_t& remaining_bits) {
    std::lock_guard guard(lock);
    const auto who=relationships();
    const auto selected=campaign::sessions.snapshot(who.endpoint,who.npid,who.generation);
    if (!selected || selected->epoch!=outcome_epoch || !selected->room || !selected->peer_present) return false;
    if (const auto result=campaign_outcomes.result()) {remaining_bits=result->remaining;return true;}
    if (outcome_wait.expired()) {campaign::sessions.clear(selected->epoch);return false;}
    if (!selected->host || pending_outcome || !campaign::valid_time(remaining_bits)) return false;
    const auto current=campaign_outcomes.current();
    if (!current) return false;
    const auto ctx=std::find_if(contexts.begin(),contexts.end(),[&](const auto& entry) {
        return entry.second.room==selected->room && entry.second.started;
    });
    if (ctx==contexts.end()) return false;
    auto value=*current;value.remaining=remaining_bits;
    const auto packet=frame_protobuf(ctx->second.communication_id,
        campaign_outcome_request(selected->room,campaign::encode_outcome(value)));
    const auto deadline=std::chrono::steady_clock::now()+5s;
    pending_outcome.emplace(value,submit(Request::send_room_message,packet,who.generation,deadline),deadline);
    return false;
}

bool select_campaign(uint8_t chapter,uint8_t mission) {
    const auto account=relationships();
    if (account.npid.empty()) return false;
    try {
        std::random_device random;
        uint64_t nonce=(uint64_t(random())<<32)|random();
        if (!nonce) return false;
        return campaign::sessions.begin({chapter,mission,nonce},account.endpoint,account.npid,
                                        account.generation,0,true);
    } catch (const std::exception&) { return false; }
}

void register_matching() {
    register_signaling();
    struct Binding {const char* name; tank_battles_override_fn handler;};
    static constexpr Binding bindings[]={
        {"sceNpMatching2Init",handler<Op::init>},
        {"sceNpMatching2Term",handler<Op::term>},
        {"sceNpMatching2CreateContext",handler<Op::create>},
        {"sceNpMatching2DestroyContext",handler<Op::destroy>},
        {"sceNpMatching2RegisterContextCallback",handler<Op::context_callback>},
        {"sceNpMatching2ContextStartAsync",handler<Op::start>},
        {"sceNpMatching2ContextStop",handler<Op::stop>},
        {"sceNpMatching2AbortContextStart",handler<Op::abort>},
        {"sceNpMatching2GetServerIdListLocal",handler<Op::server_list>},
        {"sceNpMatching2GetServerInfo",handler<Op::server_info>},
        {"sceNpMatching2GetWorldInfoList",handler<Op::world_list>},
        {"sceNpMatching2GetEventData",handler<Op::event_data>},
        {"sceNpMatching2RegisterRoomEventCallback",handler<Op::room_callback>},
        {"sceNpMatching2RegisterRoomMessageCallback",handler<Op::message_callback>},
        {"sceNpMatching2RegisterSignalingCallback",handler<Op::signaling_callback>},
        {"sceNpMatching2CreateJoinRoom",handler<Op::create_room>},
        {"sceNpMatching2SearchRoom",handler<Op::search_room>},
        {"sceNpMatching2JoinRoom",handler<Op::join_room>},
        {"sceNpMatching2LeaveRoom",handler<Op::leave_room>},
        {"sceNpMatching2SetRoomDataInternal",handler<Op::set_room_data>},
        {"sceNpMatching2SendRoomMessage",handler<Op::send_message>},
        {"sceNpMatching2SignalingGetPingInfo",handler<Op::ping_room>},
        {"sceNpMatching2KickoutRoomMember",handler<Op::kick>},
    };
    for (const auto& binding:bindings)
        tank_battles_register_override(ps3_compute_nid(binding.name),binding.handler);
}

}

extern "C" void tb_rpcn_retain_discovery_event(ppu_context* context) {
    if (!tb::rpcn::enabled()) return;
    using namespace tb::rpcn;
    std::lock_guard guard(lock);
    if (!discovery_event_pending) return;
    // The title expires untouched network events after two update passes. A LAN world
    // reply can arrive before the Create/Join menu finishes animating. Retain exactly
    // its first success node until the guest consumes it. Duplicate status events and
    // all other events retain their original lifetime. No network result is fabricated.
    const auto queue=context->gpr[3];
    if (!guest_range(queue,0x5c)) return;
    const auto head=vm_read32(queue+0x54), count=vm_read32(queue+0x58);
    if (!guest_range(head,8) || count>128) return;
    auto node=vm_read32(head);
    for (uint32_t i=0;i<count && node!=head;++i) {
        if (!guest_range(node,16)) return;
        if (!discovery_event_node && vm_read32(node+8)==1) discovery_event_node=node;
        if (node==discovery_event_node) {
            vm_write8(node+12,0); // The original expiration function will mark it once more.
            return;
        }
        node=vm_read32(node);
    }
    if (discovery_event_node) discovery_event_pending=false;
}
