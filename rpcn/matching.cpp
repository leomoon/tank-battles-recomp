#include "matching.h"
#include "signaling.h"
#include "client.h"
#include "matching_data.h"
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
    uint16_t local=0;
    std::vector<uint16_t> members;
    std::vector<std::pair<uint16_t,std::string>> member_names;
    std::vector<std::pair<uint16_t,uint64_t>> pause_capabilities;
    std::chrono::steady_clock::time_point joined;
    std::optional<campaign::Descriptor> campaign;
    std::future<Reply> campaign_advertisement;
    std::chrono::steady_clock::time_point campaign_deadline;
    bool campaign_advertised=false;
    bool started=false;
    std::vector<CampaignPauseRequest> pause_requests;
    std::vector<CampaignReadyMessage> campaign_ready;
    std::vector<CampaignControlMessage> campaign_control;
    std::future<Reply> campaign_ready_reply;
    std::future<Reply> campaign_control_reply;
    std::optional<campaign::Commit> campaign_control_sending;
    online_pause::Mailbox battle_pause;
    bool battle_pause_exit=false;
    std::future<Reply> battle_pause_reply;
};

void clear_battle_pause(Context& room) {
    room.battle_pause.close();room.battle_pause_reply={};room.battle_pause_exit=false;
}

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
    std::optional<campaign::Descriptor> campaign_intent{};
    std::string campaign_sender{};
    uint64_t campaign_generation=0;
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
struct CampaignIntent {
    campaign::Descriptor descriptor;
    std::string sender,endpoint,npid;
    uint64_t generation=0;
};
std::optional<CampaignIntent> campaign_creation,campaign_join;
uint32_t next_context=1, next_request=1, next_event=1;
std::map<uint16_t,Context> contexts;
std::map<uint32_t,Event> events;
std::vector<Completion> completions;
std::vector<GuestCall> calls;
std::optional<RoomBrowser> browser;
bool discovery_event_pending=false;
uint32_t discovery_event_node=0;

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
    campaign_creation.reset();campaign_join.reset();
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
        clear_battle_pause(ctx);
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
        auto intent=operation==Op::create_room?&campaign_creation:operation==Op::join_room?&campaign_join:nullptr;
        if(intent && *intent) {
            const auto who=relationships();
            if((*intent)->generation!=who.generation || (*intent)->endpoint!=who.endpoint || (*intent)->npid!=who.npid) {
                intent->reset();return closed;
            }
            if(operation==Op::join_room && vm_read64(req)!=(*intent)->descriptor.room) {
                intent->reset();return invalid_argument;
            }
        }
        Bytes data;
        try {
            data=room_request(command,req,(operation==Op::create_room && campaign_creation.has_value()) ||
                              (operation==Op::join_room && campaign_join.has_value()));
        } catch (const std::runtime_error& error) {
            if (trace_enabled()) fprintf(stderr,"[rpcn-matching] command=%u %s\n",static_cast<unsigned>(command),error.what());
            return invalid_argument;
        }
        Bytes packet=ctx.communication_id;
        if (command==Request::ping_room_owner) packet.insert(packet.end(),data.begin(),data.end());
        else packet=frame_protobuf(std::move(packet),data);
        auto reply=submit(command,browse?packet:std::move(packet));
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
        auto& completion=completions.back();
        if(intent && *intent) {
            completion.campaign_intent=(*intent)->descriptor;completion.campaign_sender=(*intent)->sender;
            completion.campaign_generation=(*intent)->generation;
            intent->reset();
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
    const auto failures=take_signaling_failures();
    std::lock_guard guard(lock);
    // Native UI can suspend the gameplay connection handler. Campaign and
    // negotiated Battle failures use the same native closure as partner Quit.
    // Match only an authenticated current room member and a connection that
    // began after this membership, never a stale failure from an earlier room.
    for(auto& [id,room]:contexts)if(room.room && (room.campaign || room.battle_pause.opened() || room.battle_pause_exit)) {
        const bool lost=std::any_of(failures.begin(),failures.end(),[&](const auto& failure){
            return failure.began>=room.joined && std::any_of(room.member_names.begin(),room.member_names.end(),[&](const auto& member){
                return member.first!=room.local && member.second==failure.peer &&
                    std::find(room.members.begin(),room.members.end(),member.first)!=room.members.end();
            });
        });
        if(!lost && !room.battle_pause_exit)continue;
        const auto room_id=room.room;const auto cb=room.room_event;
        leave(room.communication_id,room_id);
        Image closure{Bytes(28),{}};closure.write(0,7,1); // SCE_NP_MATCHING2_EVENT_CAUSE_CONNECTION_ERROR.
        const auto key=store_image(id,std::move(closure));
        if(cb.opd)calls.push_back({id,cb.opd,{id,room_id,0x1104,key,0,28,cb.arg}});
        room_exited=true;room.room=0;room.owner=room.local=0;room.room_flags=0;
        room.members.clear();room.member_names.clear();room.pause_capabilities.clear();room.campaign.reset();
        room.campaign_advertisement={};room.campaign_advertised=false;
        room.pause_requests.clear();room.campaign_ready.clear();room.campaign_control.clear();
        room.campaign_ready_reply={};room.campaign_control_reply={};room.campaign_control_sending.reset();
        clear_battle_pause(room);
    }
    for (auto& [id,ctx]:contexts)
        if (ctx.discovery.valid() && ctx.discovery.wait_for(0ms)==std::future_status::ready)
            finish_discovery(id,ctx);
    const auto identity=status();
    for(auto& [id,context]:contexts)if(context.campaign_advertisement.valid()) {
        if(context.campaign_advertisement.wait_for(0ms)==std::future_status::ready) {
            const auto reply=context.campaign_advertisement.get();
            context.campaign_advertised=!reply.body.empty() && !reply.body[0];
            if(!context.campaign_advertised){leave(context.communication_id,context.room);context.campaign.reset();}
        } else if(std::chrono::steady_clock::now()>=context.campaign_deadline) {
            context.campaign_advertisement={};leave(context.communication_id,context.room);context.campaign.reset();
        }
    }
    std::erase_if(completions,[&](auto& item) {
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
                if(item.campaign_intent && item.campaign_generation!=relationships().generation) {
                    leave(item.communication_id,result.room);
                    throw std::runtime_error("Campaign operation belongs to a previous login");
                }
                if(item.command==Request::join_room && result.campaign && !item.campaign_intent) {
                    leave(item.communication_id,result.room);
                    throw std::runtime_error("Campaign room requires a validated invitation");
                }
                if(item.command==Request::join_room && item.campaign_intent) {
                    const auto& expected=*item.campaign_intent;
                    if(!result.campaign || *result.campaign!=expected || result.room!=expected.room ||
                       result.owner!=expected.host || result.owner_npid!=item.campaign_sender || result.count!=2) {
                        leave(item.communication_id,result.room);
                        throw std::runtime_error("Campaign invitation does not match the authenticated room");
                    }
                }
                auto ctx=contexts.find(item.context);
                const bool joined=item.command==Request::join_room || item.command==Request::create_room;
                if (joined && (item.cancelled || ctx==contexts.end()))
                    leave(item.communication_id,result.room);
                else if (ctx!=contexts.end() && !item.cancelled) {
                    if (joined) {
                        clear_battle_pause(ctx->second);
                        ctx->second.room=result.room;
                        ctx->second.owner=result.owner;
                        ctx->second.room_flags=result.flags;
                        ctx->second.local=result.member;
                        ctx->second.members=result.members;
                        ctx->second.member_names=result.member_names;
                        ctx->second.pause_capabilities=result.pause_capabilities;
                        ctx->second.joined=std::chrono::steady_clock::now();
                        ctx->second.campaign=result.campaign;
                        ctx->second.campaign_advertised=result.campaign.has_value();
                        if(item.command==Request::create_room && item.campaign_intent) {
                            if(!result.campaign_attribute_available || result.count!=1 || result.owner!=result.member) {
                                leave(item.communication_id,result.room);
                                throw std::runtime_error("Campaign room metadata slot is occupied or ownership is invalid");
                            }
                            auto descriptor=*item.campaign_intent;descriptor.room=result.room;descriptor.host=result.owner;
                            ctx->second.campaign=descriptor;ctx->second.campaign_advertised=false;
                            ctx->second.campaign_deadline=std::chrono::steady_clock::now()+8s;
                            ctx->second.campaign_advertisement=submit(Request::set_room_data,
                                frame_protobuf(ctx->second.communication_id,campaign_room_update(descriptor)));
                            if(!ctx->second.campaign_advertisement.valid()) {
                                leave(item.communication_id,result.room);ctx->second.campaign.reset();
                                throw std::runtime_error("Campaign room metadata could not be published");
                            }
                        }
                    }
                    if (item.command==Request::leave_room && ctx->second.room==result.room) {
                        clear_battle_pause(ctx->second);
                        ctx->second.room=0;
                        ctx->second.owner=0;
                        ctx->second.room_flags=0;
                        ctx->second.local=0;
                        ctx->second.members.clear();
                        ctx->second.campaign.reset();ctx->second.campaign_advertisement={};ctx->second.campaign_advertised=false;
                    }
                    if (item.command==Request::get_room_data && ctx->second.room==result.room) {
                        if(ctx->second.owner!=result.owner || ctx->second.local!=result.member ||
                           ctx->second.campaign.has_value()!=result.campaign.has_value() ||
                           !std::is_permutation(ctx->second.members.begin(),ctx->second.members.end(),result.members.begin(),result.members.end()))
                            clear_battle_pause(ctx->second);
                        ctx->second.owner=result.owner;
                        ctx->second.local=result.member;
                        ctx->second.members=result.members;
                        ctx->second.member_names=result.member_names;
                        ctx->second.pause_capabilities=result.pause_capabilities;
                        ctx->second.campaign=result.campaign;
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
            if(message) {
                const auto& image=notice.result.image;
                const auto at=image.read(12,4),size=image.read(16,4);
                if(size>=4 && at<=image.bytes.size() && size<=image.bytes.size()-at && image.read(at,4)==online_pause::magic) {
                    // Never pass private pause bytes into the native room-message
                    // parser, including malformed or unsupported wire versions.
                    if(!room.campaign && room.battle_pause.opened() &&
                       std::find(room.members.begin(),room.members.end(),notice.result.member)!=room.members.end())
                        room.battle_pause.receive(notice.result.member,std::span(image.bytes).subspan(at,size));
                    continue;
                }
            }
            if(message && room.campaign) {
                const auto& image=notice.result.image;
                const auto at=image.read(12,4),size=image.read(16,4);
                if(size==52 && at<=image.bytes.size() && size<=image.bytes.size()-at && image.read(at,4)==0x54424345) {
                    const auto control=campaign::decode_commit(std::span(image.bytes).subspan(at,size));
                    const auto sender=notice.result.member;
                    if(control && control->session==room.campaign->session && control->room==room.room &&
                       sender==room.owner && sender!=room.local && room.campaign_control.size()<8)
                        room.campaign_control.push_back({sender,*control});
                    continue;
                }
                if(size==32 && at<=image.bytes.size() && size<=image.bytes.size()-at && image.read(at,4)==0x54424352) {
                    const auto report=campaign::decode_ready(std::span(image.bytes).subspan(at,size));
                    const auto sender=notice.result.member;
                    if(report && report->session==room.campaign->session && sender!=room.local &&
                       std::find(room.members.begin(),room.members.end(),sender)!=room.members.end()) {
                        const auto old=std::find_if(room.campaign_ready.begin(),room.campaign_ready.end(),[&](const auto& m){
                            return m.sender==sender && m.report.attempt==report->attempt && m.report.transition==report->transition && m.report.phase==report->phase;});
                        if(old!=room.campaign_ready.end()){old->report.ready|=report->ready;old->report.confirmed|=report->confirmed;old->report.retry|=report->retry;}
                        else if(room.campaign_ready.size()<8)room.campaign_ready.push_back({sender,*report});
                    }
                    continue;
                }
                if(size==24 && at<=image.bytes.size() && size<=image.bytes.size()-at &&
                   image.read(at,4)==0x54425031) { // TBP1, private client request over stock room messages.
                    const auto sender=notice.result.member;
                    if(image.read(at+4,8)==room.campaign->session &&
                       image.read(at+20,1)<=1 && !image.read(at+21,3) &&
                       sender!=room.local && std::find(room.members.begin(),room.members.end(),sender)!=room.members.end()) {
                        CampaignPauseRequest request{image.read(at+4,8),uint32_t(image.read(at+12,4)),
                            uint32_t(image.read(at+16,4)),sender,bool(image.read(at+20,1))};
                        // At most one outstanding request per member and base serial.
                        const auto existing=std::find_if(room.pause_requests.begin(),room.pause_requests.end(),
                            [&](const auto& r){return r.sender==sender && r.serial==request.serial;});
                        if(existing==room.pause_requests.end() && room.pause_requests.size()<8)room.pause_requests.push_back(request);
                    }
                    continue;
                }
            }
            const bool known_member=std::find(room.members.begin(),room.members.end(),notice.result.member)!=room.members.end();
            const bool shared_roster_change=room.battle_pause.opened() &&
                ((notice.event==0x1101 && notice.result.member && !known_member) ||
                 (notice.event==0x1102 && known_member));
            if((notice.event==0x1101 && notice.result.member && !known_member) ||
               (notice.event==0x1102 && known_member) || notice.event==0x1104)
                clear_battle_pause(room);
            if(notice.event==0x1101 && notice.result.member &&
               std::find(room.members.begin(),room.members.end(),notice.result.member)==room.members.end())
                room.members.push_back(notice.result.member);
            if(notice.event==0x1101)for(const auto& member:notice.result.member_names)
                if(std::none_of(room.member_names.begin(),room.member_names.end(),[&](const auto& old){return old.first==member.first;}))room.member_names.push_back(member);
            if(notice.event==0x1101)for(const auto& capability:notice.result.pause_capabilities)
                room.pause_capabilities.push_back(capability);
            if(notice.event==0x1102) {
                std::erase_if(room.pause_capabilities,[&](const auto& member){return member.first==notice.result.member;});
                std::erase(room.members,notice.result.member);
                std::erase_if(room.member_names,[&](const auto& member){return member.first==notice.result.member;});
            }
            const bool owner_left=notice.event==0x1102 && notice.result.member==room.owner;
            const bool campaign_partner_left=notice.event==0x1102 && room.campaign && notice.result.member!=room.local;
            if ((owner_left && !(room.room_flags & room_owner_auto_grant)) || campaign_partner_left || shared_roster_change) {
                // Stock RPCN elects a successor even when automatic transfer is disabled.
                // Leave its migrated room and deliver the original departure cause to the game.
                // Campaign also requires its partner: use the same native closure
                // when the guest leaves, including while the title is paused. A negotiated
                // Battle round also requires its fixed acknowledged roster.
                leave(room.communication_id,notice.room);
                const auto& member_update=notice.result.image;
                Image closure{Bytes(28),{}};
                if(shared_roster_change)closure.write(0,7,1);
                else {closure.write(0,member_update.read(4,1),1);
                    closure.copy(8,std::span(member_update.bytes).subspan(8,20));}
                notice.event=0x1104;
                notice.result.image=std::move(closure);
            }
            if (notice.event==0x1104) {
                room_exited=true;
                room.room=0;
                room.owner=0;
                room.room_flags=0;
                room.local=0;
                room.members.clear();
                room.member_names.clear();room.pause_capabilities.clear();
                room.campaign.reset();room.campaign_advertisement={};room.campaign_advertised=false;
                room.pause_requests.clear();room.campaign_ready.clear();room.campaign_control.clear();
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
    for(auto& [id,room]:contexts)if(room.started && room.room && !room.campaign && room.battle_pause.opened()) {
        if(room.battle_pause_reply.valid() && room.battle_pause_reply.wait_for(0ms)==std::future_status::ready) {
            bool success=false;
            try {const auto reply=room.battle_pause_reply.get();success=!reply.body.empty() && reply.body.front()==0;}
            catch(const std::exception&) {} // Report failure to the title thread; never release a barrier here.
            room.battle_pause.complete(success);
        }
        if(!room.battle_pause_reply.valid())if(const auto record=room.battle_pause.next_send()) {
            const auto bytes=online_pause::encode(*record);
            room.battle_pause_reply=submit(Request::send_room_message,
                frame_protobuf(room.communication_id,campaign_room_message(room.room,*bytes)),0,
                std::chrono::steady_clock::now()+2s);
            if(!room.battle_pause_reply.valid())room.battle_pause.complete(false);
        }
    }
    std::erase_if(calls,[](const auto& call) {
        return !cellSysutilQueueGuestCallbackArgs(call.opd,call.args.data());
    });
    return std::exchange(room_exited,false);
}

std::optional<RoomMembership> active_room_membership() {
    std::lock_guard guard(lock);
    std::optional<RoomMembership> result;
    for(const auto& [id,context]:contexts)if(context.started && context.room) {
        if(result)return {};
        result=RoomMembership{context.room,context.owner,context.local,context.members,context.campaign,context.pause_capabilities};
    }
    return result;
}
namespace {
Context* online_pause_context(uint64_t room_id) {
    Context* found=nullptr;
    if(!room_id)return nullptr;
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && !room.campaign) {
        if(found)return nullptr;
        found=&room;
    }
    return found;
}
}
bool fail_online_pause_channel(uint64_t room_id) {
    std::lock_guard guard(lock);
    auto* room=online_pause_context(room_id);
    if(!room || !room->battle_pause.opened())return false;
    room->battle_pause_exit=true;return true;
}
bool open_online_pause_channel(const online_pause::Binding& binding) {
    std::lock_guard guard(lock);
    auto* room=online_pause_context(binding.room);
    if(!room || room->owner!=binding.owner)return false;
    if(room->battle_pause.opened())return room->battle_pause.binding()==binding;
    return room->battle_pause.open(binding,room->local,room->members);
}
void close_online_pause_channel(uint64_t room_id) {
    std::lock_guard guard(lock);
    if(auto* room=online_pause_context(room_id))clear_battle_pause(*room);
}
online_pause::Queued queue_online_pause_record(uint64_t room_id,const online_pause::Record& record,bool retry) {
    std::lock_guard guard(lock);
    if(auto* room=online_pause_context(room_id))return room->battle_pause.queue(record,retry);
    return online_pause::Queued::rejected;
}
std::vector<online_pause::Received> take_online_pause_records(uint64_t room_id) {
    std::lock_guard guard(lock);
    if(auto* room=online_pause_context(room_id))return room->battle_pause.take_received();
    return {};
}
std::vector<online_pause::SendResult> take_online_pause_results(uint64_t room_id) {
    std::lock_guard guard(lock);
    if(auto* room=online_pause_context(room_id))return room->battle_pause.take_results();
    return {};
}
bool send_campaign_pause_request(uint64_t room_id,const CampaignPauseRequest& request) {
    std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.campaign &&
        room.campaign->session==request.session && room.local && room.members.size()==2) {
        Image payload{Bytes(24),{}};payload.write(0,0x54425031,4);payload.write(4,request.session,8);
        payload.write(12,request.attempt,4);payload.write(16,request.serial,4);payload.write(20,request.paused,1);
        return submit(Request::send_room_message,frame_protobuf(room.communication_id,
            campaign_room_message(room_id,payload.bytes))).valid();
    }
    return false;
}
std::vector<CampaignPauseRequest> take_campaign_pause_requests(uint64_t room_id) {
    std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.campaign)
        return std::exchange(room.pause_requests,{});
    return {};
}
bool send_campaign_ready(uint64_t room_id,const campaign::ReadyReport& report) {
    const auto payload=campaign::encode_ready(report);std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.campaign && room.campaign->session==report.session && room.members.size()==2) {
        // The RPCN connection serializes requests. Never let periodic menu
        // readiness reports queue behind one another across an entire mission.
        if(room.campaign_ready_reply.valid()) {
            if(room.campaign_ready_reply.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
            room.campaign_ready_reply.get();
        }
        room.campaign_ready_reply=submit(Request::send_room_message,
            frame_protobuf(room.communication_id,campaign_room_message(room_id,payload)),0,std::chrono::steady_clock::now()+std::chrono::seconds(2));
        return room.campaign_ready_reply.valid();
    }
    return false;
}
bool send_campaign_control(uint64_t room_id,const campaign::Commit& control) {
    const auto payload=campaign::encode_commit(control);std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.local==room.owner && room.campaign &&
        room.campaign->session==control.session && control.room==room_id && room.members.size()==2) {
        if(room.campaign_control_reply.valid()) {
            if(room.campaign_control_sending!=control || room.campaign_control_reply.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
            const auto reply=room.campaign_control_reply.get();room.campaign_control_sending.reset();
            if(!reply.body.empty() && reply.body.front()==0)return true;
        }
        room.campaign_control_reply=submit(Request::send_room_message,
            frame_protobuf(room.communication_id,campaign_room_message(room_id,payload)),0,std::chrono::steady_clock::now()+std::chrono::seconds(2));
        if(room.campaign_control_reply.valid())room.campaign_control_sending=control;
        return false;
    }
    return false;
}
std::vector<CampaignControlMessage> take_campaign_control(uint64_t room_id) {
    std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.campaign)return std::exchange(room.campaign_control,{});
    return {};
}
std::vector<CampaignReadyMessage> take_campaign_ready(uint64_t room_id) {
    std::lock_guard guard(lock);
    for(auto& [id,room]:contexts)if(room.started && room.room==room_id && room.campaign)return std::exchange(room.campaign_ready,{});
    return {};
}
bool prepare_campaign_offer(const campaign::Descriptor& intent) {
    if(intent.room || intent.host || intent.guest)return false;
    auto checked=intent;checked.room=1;checked.host=1;
    if(!campaign::valid(checked))return false;
    const auto who=relationships();
    if(!who.generation || who.npid.empty())return false;
    std::lock_guard guard(lock);
    if(campaign_creation || campaign_join)return false;
    for(const auto& [id,context]:contexts)if(context.room)return false;
    campaign_creation=CampaignIntent{intent,{},who.endpoint,who.npid,who.generation};return true;
}
std::optional<campaign::Descriptor> current_campaign_offer() {
    std::lock_guard guard(lock);
    for(const auto& [id,context]:contexts)
        if(context.room && context.local==context.owner && context.campaign && context.campaign_advertised)
            return context.campaign;
    return {};
}
void cancel_campaign_offer() {std::lock_guard guard(lock);campaign_creation.reset();campaign_join.reset();}
bool expect_campaign_invitation(const campaign::Descriptor& descriptor,std::string_view sender) {
    if(!campaign::valid(descriptor) || sender.empty() || sender.size()>16)return false;
    const auto who=relationships();if(!who.generation || who.npid.empty() || who.npid==sender)return false;
    std::lock_guard guard(lock);
    if(campaign_creation || campaign_join)return false;
    for(const auto& [id,context]:contexts)if(context.room)return false;
    campaign_join=CampaignIntent{descriptor,std::string(sender),who.endpoint,who.npid,who.generation};return true;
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
